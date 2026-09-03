# db_migrate_verify.ps1 - auto-test for the versioned .sql migration system.
#
# Boots the login server briefly (--run-seconds, debug/testing only) against a fresh,
# isolated database under build/, with an explicit config whose assets_dir points at a
# staged server run dir. Confirms the server applies the versioned .sql player migrations
# (staged into the run dir as db/player), reaches the expected schema version, and records
# every one of them in schema_migrations - then drops that table and boots again to confirm
# the history is backfilled (claude_docs/versioning/database_versioning.md). Reads the
# server's log file (not stdout) so it never depends on console stream capture. Exits
# non-zero on failure.
#
# The expected version is derived from the migration files, never hardcoded: a hardcoded one
# goes stale the moment a migration is added, and the check then fails for the wrong reason.
#
#   db_migrate_verify.ps1 [-Configuration Debug|Release]
#
# Note: requires a debug/testing build (the --run-seconds flag is wrapped in
# DEF_CLAUDE_TESTING), so Release is rejected.

param(
	[ValidateSet('Debug')][string]$Configuration = 'Debug',
	[string]$MSBuild = 'C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe'
)

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$platform = 'x64'
$exe = Join-Path $repoRoot ("build\bin\{0}\{1}\loginserver.exe" -f $platform, $Configuration.ToLower())
$assets = Join-Path $repoRoot 'stage'
$testDir = Join-Path $repoRoot 'build\dbtest'

function Fail([string]$message) {
	Write-Output "FAIL: $message"
	exit 1
}

Write-Output "[1/5] building loginserver ($Configuration)"
& $MSBuild (Join-Path $repoRoot 'src\loginserver\loginserver.vcxproj') `
	/p:Configuration=$Configuration /p:Platform=$platform "/p:SolutionDir=$repoRoot\" /m /v:minimal /nologo
if ($LASTEXITCODE -ne 0) { Fail 'loginserver build failed' }
if (-not (Test-Path $exe)) { Fail "loginserver.exe not found at $exe" }

Write-Output '[2/5] booting against a fresh database'
if (Test-Path $testDir) { Remove-Item $testDir -Recurse -Force }
New-Item -ItemType Directory -Force $testDir | Out-Null
# stage the server's OWN assets (db migrations + its own .map copy) into the throwaway run dir,
# exactly as the real bin/server deploy does - the server reads its db migrations from here.
& (Join-Path $PSScriptRoot 'deploy_assets.ps1') -Side server -Dest $testDir | Out-Null

# Explicit config: assets_dir is absolute so the migrations resolve regardless of CWD,
# and the database is created inside the isolated test dir.
$config = [ordered]@{
	bind_address    = '127.0.0.1'
	port            = 18100
	max_connections = 10
	password_pepper = '00112233445566778899aabbccddeeff'
	databases       = [ordered]@{ player = 'data/player.db' }
	assets_dir      = $testDir
}
Set-Content -Path (Join-Path $testDir 'loginserver.json') `
	-Value ($config | ConvertTo-Json) -Encoding utf8

Push-Location $testDir
try {
	# Relax error handling around the native call: any stderr log line otherwise surfaces
	# as a NativeCommandError. Output is discarded; assertions read the log file.
	$saved = $ErrorActionPreference
	$ErrorActionPreference = 'Continue'
	& $exe --run-seconds 1 2>&1 | Out-Null
	$ErrorActionPreference = $saved
}
finally {
	Pop-Location
}

Write-Output '[3/5] checking migration results'
$logPath = Join-Path $testDir 'loginserver.log'
if (-not (Test-Path $logPath)) { Fail "no loginserver.log produced at $logPath" }
$log = Get-Content $logPath -Raw

# Expected version and count come from the files themselves.
$migrations = Get-ChildItem (Join-Path $repoRoot 'stage\server\db\player') -Filter '*.sql' | Sort-Object Name
if ($migrations.Count -eq 0) { Fail 'no player migrations found under stage/server/db/player' }
$expected = [int]($migrations[-1].Name.Substring(0, 4))

foreach ($step in $migrations) {
	$version = [int]$step.Name.Substring(0, 4)
	if ($log -notmatch "migrated to schema $version ") { Fail "schema $version migration not applied" }
	$text = Get-Content $step.FullName -Raw
	if ($text -notmatch '(?m)^\s*--\s*release:\s*\S') { Fail "$($step.Name) declares no '-- release:' header" }
}
if ($log -notmatch "open \(schema $expected, $($migrations.Count) migrations recorded\)") {
	Fail "database did not reach schema $expected with $($migrations.Count) recorded migrations"
}
if ($log -match 'declares no') { Fail 'a migration was applied without a release declaration' }
$dbPath = Join-Path $testDir 'data\player.db'
if (-not (Test-Path $dbPath)) { Fail 'player.db was not created' }

# The history table itself, read out of the database rather than inferred from the log.
$checkScript = Join-Path $testDir 'check_history.py'
Set-Content -Path $checkScript -Encoding utf8 -Value @'
import sqlite3, sys

db_path, expected_count, expect_backfilled = sys.argv[1], int(sys.argv[2]), sys.argv[3] == "1"
rows = sqlite3.connect(db_path).execute(
    "SELECT version, release_version, description, checksum, applied_at, applied_by_build,"
    " backfilled FROM schema_migrations ORDER BY version").fetchall()

if len(rows) != expected_count:
    sys.exit("expected {} history rows, found {}".format(expected_count, len(rows)))
for index, row in enumerate(rows, start=1):
    version, release, description, checksum, applied_at, build, backfilled = row
    if version != index:
        sys.exit("row {} has version {}".format(index, version))
    if not release or release == "unspecified":
        sys.exit("migration {} recorded release '{}'".format(version, release))
    if not description or len(checksum) != 16 or not applied_at or not build:
        sys.exit("migration {} has an incomplete row".format(version))
    if bool(backfilled) != expect_backfilled:
        sys.exit("migration {} backfilled={}, expected {}".format(version, backfilled, expect_backfilled))
print("ok")
'@

$result = & python $checkScript $dbPath $migrations.Count 0
if ($LASTEXITCODE -ne 0) { Fail "schema_migrations: $result" }

Write-Output '[4/5] checking history backfill for a pre-existing database'
# A database migrated before the history table existed: drop the table, boot again, and the
# runner must reconstruct a row per applied migration and mark them backfilled.
& python -c "import sqlite3,sys; c=sqlite3.connect(sys.argv[1]); c.execute('DROP TABLE schema_migrations'); c.commit()" $dbPath
if ($LASTEXITCODE -ne 0) { Fail 'could not drop schema_migrations for the backfill check' }
Remove-Item $logPath -Force

Push-Location $testDir
try {
	$saved = $ErrorActionPreference
	$ErrorActionPreference = 'Continue'
	& $exe --run-seconds 1 2>&1 | Out-Null
	$ErrorActionPreference = $saved
}
finally {
	Pop-Location
}

$log = Get-Content $logPath -Raw
if ($log -match 'migrated to schema') { Fail 'migrations re-ran on an already-migrated database' }
if ($log -notmatch "backfilled migration history through schema $expected") { Fail 'history was not backfilled' }

Write-Output '[5/5] checking backfilled history contents'
$result = & python $checkScript $dbPath $migrations.Count 1
if ($LASTEXITCODE -ne 0) { Fail "backfilled schema_migrations: $result" }

Write-Output "PASS: player.db migrated to schema $expected from versioned .sql files, all $($migrations.Count) recorded and backfillable"
exit 0
