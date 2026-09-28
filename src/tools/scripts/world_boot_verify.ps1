# world_boot_verify.ps1 - auto-test for the map registry, spawn validation and the world /
# gamedata migration history.
#
# Boots the world server against a fresh, isolated set of databases under build/, with an
# explicit config whose assets_dir points at a staged server run dir. Confirms the world.db
# map registry seeds, the active map ('default') loads from its compiled .map, the starting
# map's initial spawn point resolves to a valid (walkable, in-bounds) tile, and that world.db
# and gamedata.db both record every migration they applied
# (.claude/docs/versioning/database_versioning.md). Reads the server's log file rather than
# stdout. Exits non-zero on failure.
#
# The server MUST be given --run-seconds: world_runtime::run(0) never returns, so a bare launch
# hangs this script forever instead of failing.
#
# THIS SCRIPT REPORTED PASS ON A SERVER THAT NEVER SERVED, from whenever it was written until
# 2026-09-08. Two defects combined:
#
#   * It configured port 18201 and let interserver_port default to 18301 - the two ports the dev pair
#     holds. Beside the running dev servers the test server could not bind. That is exactly the defect
#     filed as bug 0011 against handoff_verify.ps1, which this script's own "what is NOT known" section
#     had wondered about.
#   * EVERY LINE IT ASSERTED ON IS LOGGED DURING CONSTRUCTION, before run() binds anything. So the
#     bind failed, run() returned 1, and the map registry, the spawn validation and all three
#     databases' migration history had already been logged and written. Every assertion passed.
#
# It therefore reported PASS precisely when a developer was most likely to run it: with the dev
# servers up. Both halves are fixed below - ports that miss the dev pair, and an assertion on a line
# that only exists AFTER both listeners bind, plus a blanket check for any ERROR line.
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

# Ports chosen to miss the dev pair (18201 game, 18301 inter-server) - see the header. Both are
# config keys the server already reads (`app.cpp` takes `interserver_port` with a default), so this
# needed no server change; the old script simply never set the second one.
$gamePort = 18292
$interserverPort = 18392

$config = [ordered]@{
	bind_address     = '127.0.0.1'
	port             = $gamePort
	interserver_port = $interserverPort
	max_players      = 50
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

# THE ASSERTION WHOSE ABSENCE PRODUCED THE FALSE PASS. This line is printed inside run(), after both
# listeners bind; everything below it is logged during construction and cannot distinguish a serving
# server from one that constructed and returned 1.
if ($log -notmatch "world: game port listening on port $gamePort") {
	Fail "world server never reached a SERVING state (no 'game port listening' line) - it constructed and returned, so every check below would have passed regardless"
}
if ($log -match '\[ERROR\]') {
	$firstError = ([regex]'(?m)^.*\[ERROR\].*$').Match($log).Value
	Fail "world server logged an ERROR: $firstError"
}

if ($log -notmatch "active map 'default' loaded") { Fail "active map 'default' not loaded from registry" }
if ($log -notmatch 'initial spawn \(134,37\) dir 4 is valid') { Fail 'starting spawn did not validate at (134,37)' }
if (-not (Test-Path (Join-Path $testDir 'data\world.db'))) { Fail 'world.db was not created' }

Write-Output '[4/4] checking world + gamedata + player schema baseline and data migrations'
# Schema is code-first (Schemata): a fresh database is built from the C++ model, records ONE backfilled
# legacy-history row at the baseline (the last legacy .sql number), and then runs its data migrations from
# the newest `-- baseline` file onward. Expected values are derived from the files, never hardcoded.
$checkScript = Join-Path $testDir 'check_history.py'
Set-Content -Path $checkScript -Encoding utf8 -Value @'
import sqlite3, sys

db_path, expected_version = sys.argv[1], int(sys.argv[2])
connection = sqlite3.connect(db_path)

version = connection.execute("PRAGMA user_version").fetchone()[0]
if version != expected_version:
    sys.exit("schema version {}, expected {}".format(version, expected_version))

rows = connection.execute(
    "SELECT version, release_version, description, checksum, applied_at, applied_by_build,"
    " backfilled FROM schema_migrations ORDER BY version").fetchall()
if len(rows) != 1:
    sys.exit("expected 1 baseline history row on a fresh database, found {}".format(len(rows)))
number, release, description, checksum, applied_at, build, backfilled = rows[0]
if number != expected_version:
    sys.exit("baseline row has version {}, expected {}".format(number, expected_version))
if not release or release == "unspecified":
    sys.exit("baseline recorded release '{}'".format(release))
if not description or len(checksum) != 16 or not applied_at or not build:
    sys.exit("baseline row is incomplete")
if backfilled != 1:
    sys.exit("baseline row is not marked backfilled")
print("ok")
'@

# The leading comment block of a migration file, exactly as parse_release_declaration anchors it.
function Get-LeadingComments([string]$path)
{
	$leading = @()
	foreach ($line in ((Get-Content $path -Raw) -split "`r?`n"))
	{
		$trimmed = $line.Trim()
		if ($trimmed -eq '') { continue }
		if ($trimmed.StartsWith('--')) { $leading += $trimmed; continue }
		break
	}
	return ($leading -join "`n")
}

foreach ($name in @('world', 'gamedata', 'player'))
{
	$legacy = Get-ChildItem (Join-Path $repoRoot "stage\server\db\$name") -Filter '*.sql' | Sort-Object Name
	if ($legacy.Count -eq 0) { Fail "no $name legacy migrations found under stage/server/db/$name" }
	$expectedVersion = [int]($legacy[-1].Name.Substring(0, 4))

	$dataDir = Join-Path $repoRoot "stage\server\db\$name\data"
	$data = @()
	if (Test-Path $dataDir) { $data = @(Get-ChildItem $dataDir -Filter '*.sql' | Sort-Object Name) }

	foreach ($step in @($legacy) + @($data))
	{
		if ((Get-LeadingComments $step.FullName) -notmatch '(?m)^\s*--\s*release:\s*\S')
		{
			Fail "$name/$($step.Name) has no '-- release:' header in its LEADING comment block"
		}
	}

	# A baseline supersedes every data migration before it (collect_data_migrations).
	$firstRun = 0
	for ($index = 0; $index -lt $data.Count; $index++)
	{
		if ((Get-LeadingComments $data[$index].FullName) -match '(?m)^\s*--\s*baseline\s*$') { $firstRun = $index }
	}
	$expectedData = $data.Count - $firstRun

	if ($log -notmatch [regex]::Escape("$name.db: built from the model - recorded legacy schema baseline $expectedVersion"))
	{
		Fail "$name.db was not built from the model at legacy baseline $expectedVersion"
	}
	if ($log -notmatch [regex]::Escape("$name.db: open (model schema, legacy history 1 row(s), $expectedData data migration(s) recorded)"))
	{
		Fail "$name.db did not open with 1 baseline row and $expectedData data migration(s) recorded"
	}
	$result = & python $checkScript (Join-Path $testDir "data\$name.db") $expectedVersion
	if ($LASTEXITCODE -ne 0) { Fail "$name.db schema_migrations: $result" }
}
if ($log -match 'declares no') { Fail 'a migration was applied without a release declaration' }

Write-Output "PASS: world server REACHED A SERVING STATE with no errors, registry seeded, 'default' active and loaded, initial spawn (134,37) valid, world/gamedata/player built from the model at their baselines with their data migrations recorded"
exit 0
