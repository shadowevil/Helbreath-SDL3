# db_migrate_verify.ps1 - auto-test for the versioned .sql migration system, ALL THREE DATABASES.
#
# WHAT THIS SCRIPT USED TO DO, AND WHY IT WAS REWRITTEN (2026-09-08 project review).
#
# It booted the LOGIN server only. The login server's config declares `databases = { player = ... }`,
# so it opened exactly one of the three databases: it exercised 12 player migrations while the 106
# world and 7 gamedata migrations were staged into the test dir and NEVER OPENED. It then printed
# PASS. For most of this project's life the only automated check on `world.db`'s migration system
# proved nothing about it.
#
# Three more gaps found in the same review, all now covered:
#
#   * The header lint was WEAKER THAN THE RUNNER. It matched `-- release:` anywhere in the file;
#     `parse_release_declaration` only accepts it in the LEADING comment block, stopping at the first
#     non-comment line. A file with its header below the first statement passed the lint and was
#     recorded `unspecified`. The lint is now anchored the same way the parser is.
#   * DRIFT DETECTION WAS ITSELF UNTESTED. `reconcile_history`'s "changed since it was applied"
#     warning is the ONLY enforcement the append-only rule has, and nothing ever checked it fires.
#     Phase 6 corrupts an applied migration and asserts it does.
#   * THE DUPLICATE-VERSION ABORT WAS UNTESTED. The runner refuses two files at the same NNNN
#     (`database.cpp:493`); nothing checked that it does. Phase 7 checks it.
#
# Phase 1 is static and needs no build: numbering gaps, duplicates, and a leading-block release
# header, across all three migration directories. Those catch the cheapest mistakes in a second.
#
#   db_migrate_verify.ps1 [-Configuration Debug]
#
# Requires a debug/testing build: `--run-seconds` is wrapped in DEF_CLAUDE_TESTING.
#
# PORTS ARE DELIBERATELY NOT THE DEV SERVERS' PORTS. This script used to configure 18100 (login) and
# 18201 (world), which the dev pair holds - so it could not run beside them, exactly the defect filed
# as bug 0011 against handoff_verify.ps1. Worse, in the world server's case the collision produced a
# FALSE PASS, because every line the old assertions looked for is logged during CONSTRUCTION, before
# run() binds anything. Phase 5 now asserts on a line that only appears AFTER both listeners are up,
# and on the absence of any ERROR line.

param(
	[ValidateSet('Debug')][string]$Configuration = 'Debug',
	[string]$MSBuild = 'C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe'
)

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$platform = 'x64'
$loginExe = Join-Path $repoRoot ("build\bin\{0}\{1}\loginserver.exe" -f $platform, $Configuration.ToLower())
$worldExe = Join-Path $repoRoot ("build\bin\{0}\{1}\worldserver.exe" -f $platform, $Configuration.ToLower())
$assets = Join-Path $repoRoot 'stage'
$testDir = Join-Path $repoRoot 'build\dbtest'

# Ports chosen to miss the dev pair (18100 login, 18201 game, 18301 inter-server) - see the header.
$loginPort = 18190
$worldGamePort = 18291
$worldInterserverPort = 18391

function Fail([string]$message) {
	Write-Output "FAIL: $message"
	exit 1
}

function Get-LeadingCommentBlock([string]$text) {
	# Mirror parse_release_declaration: only the run of blank / `--` lines at the very top counts.
	$block = New-Object System.Collections.Generic.List[string]
	foreach ($line in ($text -split "`r?`n")) {
		$trimmed = $line.Trim()
		if ($trimmed -eq '') { continue }
		if ($trimmed.StartsWith('--')) { $block.Add($trimmed); continue }
		break
	}
	return ($block -join "`n")
}

function Invoke-Server([string]$exe, [string]$runSeconds) {
	Push-Location $testDir
	try {
		# The servers log to stderr as well as stdout; under PowerShell those surface as
		# NativeCommandError. Relax error handling and discard console output - every assertion
		# reads the log file instead.
		$saved = $ErrorActionPreference
		$ErrorActionPreference = 'Continue'
		& $exe --run-seconds $runSeconds 2>&1 | Out-Null
		$ErrorActionPreference = $saved
	}
	finally {
		Pop-Location
	}
}

# ---------------------------------------------------------------------------------------------------
Write-Output '[1/7] static lints across all three migration directories'

$dirs = [ordered]@{
	player   = Join-Path $repoRoot 'stage\server\db\player'
	world    = Join-Path $repoRoot 'stage\server\db\world'
	gamedata = Join-Path $repoRoot 'stage\server\db\gamedata'
}
$expectedFor = @{}
$countFor = @{}

foreach ($name in $dirs.Keys) {
	$dir = $dirs[$name]
	if (-not (Test-Path $dir)) { Fail "$name migration directory missing at $dir" }
	$files = Get-ChildItem $dir -Filter '*.sql' | Sort-Object Name
	if ($files.Count -eq 0) { Fail "no $name migrations found under $dir" }

	$seen = @{}
	$versions = New-Object System.Collections.Generic.List[int]
	foreach ($file in $files) {
		if ($file.Name -notmatch '^(\d{4})_') { Fail "$name/$($file.Name) does not start with a 4-digit NNNN_ prefix" }
		$version = [int]$Matches[1]
		if ($seen.ContainsKey($version)) { Fail "$name has two migrations at version ${version}: $($seen[$version]) and $($file.Name)" }
		$seen[$version] = $file.Name
		$versions.Add($version)

		# The header lint, anchored exactly as parse_release_declaration anchors it.
		$leading = Get-LeadingCommentBlock (Get-Content $file.FullName -Raw)
		if ($leading -notmatch '(?m)^\s*--\s*release:\s*\S') {
			Fail "$name/$($file.Name) has no '-- release:' header in its LEADING comment block (the runner would record it as 'unspecified')"
		}
	}

	$sorted = $versions | Sort-Object
	for ($i = 1; $i -lt $sorted.Count; $i++) {
		if ($sorted[$i] -ne $sorted[$i - 1] + 1) {
			Fail "$name has a numbering gap between $($sorted[$i - 1]) and $($sorted[$i])"
		}
	}
	if ($sorted[0] -ne 1) { Fail "$name does not start at 0001 (starts at $($sorted[0]))" }

	$expectedFor[$name] = $sorted[-1]
	$countFor[$name] = $files.Count
	Write-Output ("      {0,-9} {1,3} migration(s), 0001..{2:d4}, no gaps, no duplicates, all headers in the leading block" -f $name, $files.Count, $sorted[-1])
}

# ---------------------------------------------------------------------------------------------------
Write-Output "[2/7] building loginserver + worldserver ($Configuration)"

& $MSBuild (Join-Path $repoRoot 'src\loginserver\loginserver.vcxproj') `
	/p:Configuration=$Configuration /p:Platform=$platform "/p:SolutionDir=$repoRoot\" /m /v:minimal /nologo
if ($LASTEXITCODE -ne 0) { Fail 'loginserver build failed' }
& $MSBuild (Join-Path $repoRoot 'src\server\server.vcxproj') `
	/p:Configuration=$Configuration /p:Platform=$platform "/p:SolutionDir=$repoRoot\" /m /v:minimal /nologo
if ($LASTEXITCODE -ne 0) { Fail 'worldserver build failed' }
if (-not (Test-Path $loginExe)) { Fail "loginserver.exe not found at $loginExe" }
if (-not (Test-Path $worldExe)) { Fail "worldserver.exe not found at $worldExe" }

# ---------------------------------------------------------------------------------------------------
Write-Output '[3/7] player.db - booting the login server against a fresh database'

if (Test-Path $testDir) { Remove-Item $testDir -Recurse -Force }
New-Item -ItemType Directory -Force $testDir | Out-Null
& (Join-Path $PSScriptRoot 'deploy_assets.ps1') -Side server -Dest $testDir | Out-Null

$loginConfig = [ordered]@{
	bind_address    = '127.0.0.1'
	port            = $loginPort
	max_connections = 10
	password_pepper = '00112233445566778899aabbccddeeff'
	databases       = [ordered]@{ player = 'data/player.db' }
	assets_dir      = $testDir
}
Set-Content -Path (Join-Path $testDir 'loginserver.json') -Value ($loginConfig | ConvertTo-Json) -Encoding utf8

Invoke-Server $loginExe '1'

$loginLog = Join-Path $testDir 'loginserver.log'
if (-not (Test-Path $loginLog)) { Fail "no loginserver.log produced at $loginLog" }
$log = Get-Content $loginLog -Raw

foreach ($file in (Get-ChildItem $dirs['player'] -Filter '*.sql' | Sort-Object Name)) {
	$version = [int]$file.Name.Substring(0, 4)
	if ($log -notmatch "migrated to schema $version ") { Fail "player schema $version migration not applied" }
}
if ($log -notmatch "open \(schema $($expectedFor['player']), $($countFor['player']) migrations recorded\)") {
	Fail "player.db did not reach schema $($expectedFor['player']) with $($countFor['player']) recorded migrations"
}
$playerDb = Join-Path $testDir 'data\player.db'
if (-not (Test-Path $playerDb)) { Fail 'player.db was not created' }

$checkScript = Join-Path $testDir 'check_history.py'
Set-Content -Path $checkScript -Encoding utf8 -Value @'
import sqlite3, sys

db_path, expected_version, expected_count = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
expect_backfilled = len(sys.argv) > 4 and sys.argv[4] == "1"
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
    if bool(backfilled) != expect_backfilled:
        sys.exit("migration {} backfilled={}, expected {}".format(number, backfilled, expect_backfilled))
print("ok")
'@

$result = & python $checkScript $playerDb $expectedFor['player'] $countFor['player'] 0
if ($LASTEXITCODE -ne 0) { Fail "player schema_migrations: $result" }

# ---------------------------------------------------------------------------------------------------
Write-Output '[4/7] player.db - history backfill for a pre-existing database'

& python -c "import sqlite3,sys; c=sqlite3.connect(sys.argv[1]); c.execute('DROP TABLE schema_migrations'); c.commit()" $playerDb
if ($LASTEXITCODE -ne 0) { Fail 'could not drop schema_migrations for the backfill check' }
Remove-Item $loginLog -Force
Invoke-Server $loginExe '1'

$log = Get-Content $loginLog -Raw
if ($log -match 'migrated to schema') { Fail 'migrations re-ran on an already-migrated database' }
if ($log -notmatch "backfilled migration history through schema $($expectedFor['player'])") { Fail 'history was not backfilled' }
$result = & python $checkScript $playerDb $expectedFor['player'] $countFor['player'] 1
if ($LASTEXITCODE -ne 0) { Fail "backfilled player schema_migrations: $result" }

# ---------------------------------------------------------------------------------------------------
Write-Output '[5/7] world.db + gamedata.db - booting the WORLD server (the half this script used to skip)'

$worldConfig = [ordered]@{
	bind_address     = '127.0.0.1'
	port             = $worldGamePort
	interserver_port = $worldInterserverPort
	max_players      = 50
	databases        = [ordered]@{
		player   = 'data/player.db'
		gamedata = 'data/gamedata.db'
		world    = 'data/world.db'
	}
	assets_dir       = $testDir
}
Set-Content -Path (Join-Path $testDir 'worldserver.json') -Value ($worldConfig | ConvertTo-Json) -Encoding utf8

$worldLog = Join-Path $testDir 'worldserver.log'
if (Test-Path $worldLog) { Remove-Item $worldLog -Force }
Invoke-Server $worldExe '2'

if (-not (Test-Path $worldLog)) { Fail "no worldserver.log produced at $worldLog" }
$log = Get-Content $worldLog -Raw

# THE ASSERTION THAT MATTERS, and the one whose absence produced a false PASS for months: this line is
# printed inside run(), AFTER both listeners bind. Everything the old script checked was logged during
# construction, so a server that failed to bind and returned 1 still satisfied every assertion.
if ($log -notmatch "world: game port listening on port $worldGamePort") {
	Fail "world server never reached a SERVING state (no 'game port listening' line) - it constructed and returned"
}
if ($log -match '\[ERROR\]') {
	$firstError = ([regex]'(?m)^.*\[ERROR\].*$').Match($log).Value
	Fail "world server logged an ERROR: $firstError"
}
foreach ($name in @('world', 'gamedata')) {
	if ($log -notmatch "$name\.db: open \(schema $($expectedFor[$name]), $($countFor[$name]) migrations recorded\)") {
		Fail "$name.db did not reach schema $($expectedFor[$name]) with $($countFor[$name]) recorded migrations"
	}
	$dbPath = Join-Path $testDir "data\$name.db"
	if (-not (Test-Path $dbPath)) { Fail "$name.db was not created" }
	$result = & python $checkScript $dbPath $expectedFor[$name] $countFor[$name] 0
	if ($LASTEXITCODE -ne 0) { Fail "$name schema_migrations: $result" }
	Write-Output ("      {0,-9} schema {1}, {2} migrations recorded and complete" -f $name, $expectedFor[$name], $countFor[$name])
}

# ---------------------------------------------------------------------------------------------------
Write-Output '[6/7] drift detection - an EDITED migration must be noticed'

# reconcile_history's "changed since it was applied" warning is the only enforcement the append-only
# rule has. Corrupt an already-applied world migration in the throwaway run dir (never in stage/) and
# the next boot must say so.
$victim = Get-ChildItem (Join-Path $testDir 'db\world') -Filter '0001_*.sql' | Select-Object -First 1
if (-not $victim) { Fail 'could not find world 0001 in the staged run dir to corrupt' }
Add-Content -Path $victim.FullName -Value "`n-- drift probe appended by db_migrate_verify.ps1" -Encoding utf8
Remove-Item $worldLog -Force
Invoke-Server $worldExe '2'

$log = Get-Content $worldLog -Raw
if ($log -notmatch 'world\.db: migration 1 \(.*\) changed since it was applied') {
	Fail 'an edited applied migration was NOT reported - drift detection is broken, and it is the only enforcement append-only has'
}
if ($log -notmatch "world: game port listening on port $worldGamePort") {
	Fail 'drift was reported as fatal - it must be a warning, so a developer on an older branch can still boot'
}
Write-Output '      drift reported, and boot still succeeded (a warning, not a failure)'

# ---------------------------------------------------------------------------------------------------
Write-Output '[7/7] duplicate-version abort - two files at one NNNN must refuse'

# database.cpp:493 logs "duplicate migration version N (a and b)" and returns false. Nothing checked it.
$dupPath = Join-Path $testDir 'db\world\0001_duplicate_probe.sql'
Set-Content -Path $dupPath -Encoding utf8 -Value "-- release: 0.0.1-alpha`n-- duplicate-version probe written by db_migrate_verify.ps1`nSELECT 1;"
Remove-Item $worldLog -Force
Invoke-Server $worldExe '2'

$log = Get-Content $worldLog -Raw
if ($log -notmatch 'world\.db: duplicate migration version 1 \(') {
	Fail 'two migrations at version 1 were NOT refused - the duplicate-version guard is broken'
}
if ($log -match "world: game port listening on port $worldGamePort") {
	Fail 'a duplicate migration version did not stop the boot - it must be fatal'
}
Remove-Item $dupPath -Force
Write-Output '      duplicate refused and boot aborted, as it must be'

# ---------------------------------------------------------------------------------------------------
$total = $countFor['player'] + $countFor['world'] + $countFor['gamedata']
Write-Output ''
Write-Output ("PASS: all three databases migrated from versioned .sql files - player {0}, world {1}, gamedata {2} ({3} migrations total), history recorded and backfillable, drift detected, duplicate versions refused" -f $expectedFor['player'], $expectedFor['world'], $expectedFor['gamedata'], $total)
exit 0
