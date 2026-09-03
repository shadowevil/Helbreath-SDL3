# world_boot_verify.ps1 - auto-test for the map registry, spawn validation and the world /
# gamedata migration history.
#
# Boots the world server against a fresh, isolated set of databases under build/, with an
# explicit config whose assets_dir points at a staged server run dir. Confirms the world.db
# map registry seeds, the active map ('default') loads from its compiled .map, the starting
# map's initial spawn point resolves to a valid (walkable, in-bounds) tile, and that world.db
# and gamedata.db both record every migration they applied
# (claude_docs/versioning/database_versioning.md). Reads the server's log file rather than
# stdout. Exits non-zero on failure.
#
# The server MUST be given --run-seconds: world_runtime::run(0) never returns, so a bare launch
# hangs this script forever instead of failing.
#
#   world_boot_verify.ps1 [-Configuration Debug|Release]

param(
	[ValidateSet('Debug', 'Release')][string]$Configuration = 'Debug',
	[string]$MSBuild = 'C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe'
)

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$platform = 'x64'
$exe = Join-Path $repoRoot ("build\bin\{0}\{1}\worldserver.exe" -f $platform, $Configuration.ToLower())
$assets = Join-Path $repoRoot 'stage'
$testDir = Join-Path $repoRoot 'build\worldtest'

function Fail([string]$message) {
	Write-Output "FAIL: $message"
	exit 1
}

# The world server reads the compiled map; make sure it exists (Phase A output).
if (-not (Test-Path (Join-Path $assets 'shared\maps\default.map'))) {
	Fail 'stage/shared/maps/default.map missing - run map_convert_verify.ps1 first'
}

Write-Output "[1/4] building worldserver ($Configuration)"
& $MSBuild (Join-Path $repoRoot 'src\server\server.vcxproj') `
	/p:Configuration=$Configuration /p:Platform=$platform "/p:SolutionDir=$repoRoot\" /m /v:minimal /nologo
if ($LASTEXITCODE -ne 0) { Fail 'worldserver build failed' }
if (-not (Test-Path $exe)) { Fail "worldserver.exe not found at $exe" }

Write-Output '[2/4] booting against fresh databases'
if (Test-Path $testDir) { Remove-Item $testDir -Recurse -Force }
New-Item -ItemType Directory -Force $testDir | Out-Null
# stage the server's OWN assets (db migrations + its own .map copy) into the throwaway run dir,
# exactly as the real bin/server deploy does - the server reads db + maps from here (assets_dir).
& (Join-Path $PSScriptRoot 'deploy_assets.ps1') -Side server -Dest $testDir | Out-Null

$config = [ordered]@{
	bind_address = '127.0.0.1'
	port         = 18201
	max_players  = 50
	databases    = [ordered]@{
		player   = 'data/player.db'
		gamedata = 'data/gamedata.db'
		world    = 'data/world.db'
	}
	assets_dir   = $testDir
}
Set-Content -Path (Join-Path $testDir 'worldserver.json') `
	-Value ($config | ConvertTo-Json) -Encoding utf8

Push-Location $testDir
try {
	# The server logs to stderr as well as stdout; under PowerShell those lines surface as
	# NativeCommandError, so relax error handling around the call and discard its console
	# output - assertions read the log file instead. --run-seconds bounds the tick loop: the
	# lines checked below are all emitted during startup, well before it elapses.
	$saved = $ErrorActionPreference
	$ErrorActionPreference = 'Continue'
	& $exe --run-seconds 2 2>&1 | Out-Null
	$ErrorActionPreference = $saved
}
finally {
	Pop-Location
}

Write-Output '[3/4] checking registry + spawn validation'
$logPath = Join-Path $testDir 'worldserver.log'
if (-not (Test-Path $logPath)) { Fail "no worldserver.log produced at $logPath" }
$log = Get-Content $logPath -Raw

if ($log -notmatch "active map 'default' loaded") { Fail "active map 'default' not loaded from registry" }
if ($log -notmatch 'initial spawn \(134,37\) dir 4 is valid') { Fail 'starting spawn did not validate at (134,37)' }
if (-not (Test-Path (Join-Path $testDir 'data\world.db'))) { Fail 'world.db was not created' }

Write-Output '[4/4] checking world + gamedata migration history'
# Both databases must reach the version their migration files describe and record every one of
# them. Expected values are derived from the files, never hardcoded.
$checkScript = Join-Path $testDir 'check_history.py'
Set-Content -Path $checkScript -Encoding utf8 -Value @'
import sqlite3, sys

db_path, expected_version, expected_count = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
connection = sqlite3.connect(db_path)

version = connection.execute("PRAGMA user_version").fetchone()[0]
if version != expected_version:
    sys.exit("schema version {}, expected {}".format(version, expected_version))

rows = connection.execute(
    "SELECT version, release_version, description, checksum, applied_at, applied_by_build,"
    " backfilled FROM schema_migrations ORDER BY version").fetchall()
if len(rows) != expected_count:
    sys.exit("expected {} history rows, found {}".format(expected_count, len(rows)))
for index, row in enumerate(rows, start=1):
    number, release, description, checksum, applied_at, build, backfilled = row
    if number != index:
        sys.exit("row {} has version {}".format(index, number))
    if not release or release == "unspecified":
        sys.exit("migration {} recorded release '{}'".format(number, release))
    if not description or len(checksum) != 16 or not applied_at or not build:
        sys.exit("migration {} has an incomplete row".format(number))
    if backfilled:
        sys.exit("migration {} is marked backfilled on a fresh database".format(number))
print("ok")
'@

foreach ($name in @('world', 'gamedata', 'player')) {
	$files = Get-ChildItem (Join-Path $repoRoot "stage\server\db\$name") -Filter '*.sql' | Sort-Object Name
	if ($files.Count -eq 0) { Fail "no $name migrations found under stage/server/db/$name" }
	$expectedVersion = [int]($files[-1].Name.Substring(0, 4))
	foreach ($step in $files) {
		if ((Get-Content $step.FullName -Raw) -notmatch '(?m)^\s*--\s*release:\s*\S') {
			Fail "$name/$($step.Name) declares no '-- release:' header"
		}
	}
	if ($log -notmatch "$name.db: open \(schema $expectedVersion, $($files.Count) migrations recorded\)") {
		Fail "$name.db did not reach schema $expectedVersion with $($files.Count) recorded migrations"
	}
	$result = & python $checkScript (Join-Path $testDir "data\$name.db") $expectedVersion $files.Count
	if ($LASTEXITCODE -ne 0) { Fail "$name.db schema_migrations: $result" }
}
if ($log -match 'declares no') { Fail 'a migration was applied without a release declaration' }

Write-Output "PASS: world registry seeded, 'default' active and loaded, initial spawn (134,37) valid, world/gamedata/player migration history recorded"
exit 0
