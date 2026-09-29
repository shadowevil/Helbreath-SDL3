# db_migrate_verify.ps1 - auto-test for the database schema + data-migration system, ALL THREE DATABASES.
#
# THE SYSTEM THIS TESTS CHANGED (code-first, Schemata). The versioned-.sql-chain runner is retired.
# Today:
#
#   * A fresh database is BUILT FROM THE C++ MODEL (src/shared/db/models/), then records ONE backfilled
#     `schema_migrations` row at the legacy baseline (the last number of the frozen NNNN_*.sql chain in
#     stage/server/db/<db>/) and stamps `PRAGMA user_version` with it. Nothing replays the chain.
#   * Only the `data/` migrations under each database's directory still run, through schemata, from the
#     newest `-- baseline` file onward (database.h baseline_marker). Their history is schemata's own
#     `__schemata_migrations`, not `schema_migrations`.
#   * The per-migration "migrated to schema N" lines, the "backfilled migration history" line, the
#     "changed since it was applied" warning and the legacy duplicate-version abort no longer exist.
#     This script used to assert every one of them and failed at step 3 as soon as they went.
#
# WHAT EACH STEP NOW PROVES
#
#   1  static lints - the frozen legacy chain (numbering, headers, and a CHECKSUM of every file against
#      db_legacy_chain.sha256 beside this script) AND the live data migrations (unique prefix,
#      leading-block headers). The chain is no longer run, so the lint is the only thing that keeps it
#      honest: an edited, added or deleted chain file fails, each one named.
#   2  build both servers.
#   3  player.db built from the model by the LOGIN server: baseline log line, one baseline history row,
#      user_version at the baseline, data-migration count derived from the files.
#   4  a second boot changes nothing; then an OLD-shape player.db (built here by replaying the legacy
#      chain, text timestamps, 13 real history rows) is refused by name on an ordinary boot and upgraded
#      under the DEV destructive opt-in - backed up, timestamps converted, real history kept.
#   5  world.db + gamedata.db built by the WORLD server (which must reach a SERVING state, no ERROR):
#      the same baseline checks, and every data migration from the newest baseline onward applied.
#   6  drift detection - an EDITED, already-applied data migration must be refused (fatal now, by
#      design: schemata refuses a migration whose statements changed), and restoring the file must
#      let the database open again with its rows untouched.
#   7  duplicate-prefix abort - two data migrations at one NNNN must refuse the boot.
#
# Every expected value is derived from stage/server/db/, never hardcoded - the same model
# world_boot_verify.ps1 uses.
#
# Phase 1 is static and needs no build.
#
#   db_migrate_verify.ps1 [-Configuration Debug]
#   db_migrate_verify.ps1 -LintOnly                  step 1 alone: no build, nothing written
#   db_migrate_verify.ps1 -ChainManifest <path>      check the chain against another manifest
#   db_migrate_verify.ps1 -WriteChainManifest        write the manifest once; refuses if it exists
#
# THE CHAIN MANIFEST. A stored sha256 per file rather than `git diff` against a frozen commit: it works
# in any checkout (worktree, shallow clone, exported tree), it catches an ADDED or DELETED chain file as
# well as an edit, and it names each one. Each file is hashed in its committed form - CRLF folded to LF -
# because `* text=auto` checks .sql out with whatever endings the machine uses. The chain is frozen, so
# the manifest never changes either: a diff to it in review is the alarm.
#
# Requires a debug/testing build: `--run-seconds` is wrapped in DEF_CLAUDE_TESTING.
#
# PORTS ARE DELIBERATELY NOT THE DEV SERVERS' PORTS (bug 0011): the dev pair holds 18100 / 18201 /
# 18301. And every assertion that a world boot succeeded is on a line printed AFTER both listeners bind
# ("game port listening"), plus the absence of any ERROR line - the lines logged during construction
# cannot tell a serving server from one that constructed and returned 1.

param(
	[ValidateSet('Debug')][string]$Configuration = 'Debug',
	[string]$MSBuild = 'C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe',
	[switch]$LintOnly,
	[string]$ChainManifest = (Join-Path $PSScriptRoot 'db_legacy_chain.sha256'),
	[switch]$WriteChainManifest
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

# Latin-1 maps every byte to one char and back, so the CRLF fold below cannot alter any other byte.
$byteTransparentCodePage = 28591

function Fail([string]$message) {
	Write-Output "FAIL: $message"
	exit 1
}

# sha256 of a chain file in its committed form (CRLF -> LF), lowercase hex.
function Get-ChainFileHash([string]$path) {
	$latin1 = [System.Text.Encoding]::GetEncoding($byteTransparentCodePage)
	$text = $latin1.GetString([System.IO.File]::ReadAllBytes($path)).Replace("`r`n", "`n")
	$sha = [System.Security.Cryptography.SHA256]::Create()
	try
	{
		$digest = $sha.ComputeHash($latin1.GetBytes($text))
	}
	finally
	{
		$sha.Dispose()
	}
	return ([System.BitConverter]::ToString($digest) -replace '-', '').ToLowerInvariant()
}

# The manifest: '<sha256>  <db>/<file>' per line, '#' comments. Returns path -> hash.
function Read-ChainManifest([string]$path) {
	$entries = @{}
	foreach ($line in ((Get-Content -LiteralPath $path -Raw) -split "`r?`n")) {
		$trimmed = $line.Trim()
		if ($trimmed -eq '' -or $trimmed.StartsWith('#'))
		{
			continue
		}
		if ($trimmed -notmatch '^([0-9a-f]{64})  (\S+)$')
		{
			Fail "chain manifest $path has a malformed line: $trimmed"
		}
		$entries[$Matches[2]] = $Matches[1]
	}
	return $entries
}

function Get-LeadingCommentBlock([string]$text) {
	# Mirror parse_header: only the run of blank / `--` lines at the very top counts.
	$block = New-Object System.Collections.Generic.List[string]
	foreach ($line in ($text -split "`r?`n")) {
		$trimmed = $line.Trim()
		if ($trimmed -eq '') { continue }
		if ($trimmed.StartsWith('--')) { $block.Add($trimmed); continue }
		break
	}
	return ($block -join "`n")
}

function Invoke-Server([string]$exe, [string]$runSeconds, [string[]]$extraArgs = @()) {
	Push-Location $testDir
	try {
		# The servers log to stderr as well as stdout; under PowerShell those surface as
		# NativeCommandError. Relax error handling and discard console output - every assertion
		# reads the log file instead.
		$saved = $ErrorActionPreference
		$ErrorActionPreference = 'Continue'
		& $exe --run-seconds $runSeconds @extraArgs 2>&1 | Out-Null
		$ErrorActionPreference = $saved
	}
	finally {
		Pop-Location
	}
}

# The world server's config, with its three databases under $dataDir (relative to the run dir).
function Write-WorldConfig([string]$dataDir) {
	$config = [ordered]@{
		bind_address     = '127.0.0.1'
		port             = $worldGamePort
		interserver_port = $worldInterserverPort
		max_players      = 50
		databases        = [ordered]@{
			player   = "$dataDir/player.db"
			gamedata = "$dataDir/gamedata.db"
			world    = "$dataDir/world.db"
		}
		assets_dir       = $testDir
	}
	Set-Content -Path (Join-Path $testDir 'worldserver.json') -Value ($config | ConvertTo-Json) -Encoding utf8
}

# ---------------------------------------------------------------------------------------------------
Write-Output '[1/7] static lints - the frozen legacy chain and the live data migrations, all three databases'

$dbNames = @('player', 'world', 'gamedata')
$baselineFor = @{}      # legacy schema baseline = the last NNNN of the frozen chain
$legacyCountFor = @{}
$dataIdsFor = @{}       # data migration ids that a FRESH database runs (newest baseline onward)
$chainHashes = @{}      # '<db>/<file>' -> committed-form sha256, for the chain manifest check

foreach ($name in $dbNames) {
	$dir = Join-Path $repoRoot "stage\server\db\$name"
	if (-not (Test-Path $dir)) { Fail "$name migration directory missing at $dir" }
	$files = @(Get-ChildItem $dir -Filter '*.sql' | Sort-Object Name)
	if ($files.Count -eq 0) { Fail "no $name legacy migrations found under $dir" }

	$seen = @{}
	$versions = New-Object System.Collections.Generic.List[int]
	foreach ($file in $files) {
		if ($file.Name -notmatch '^(\d{4})_') { Fail "$name/$($file.Name) does not start with a 4-digit NNNN_ prefix" }
		$version = [int]$Matches[1]
		if ($seen.ContainsKey($version)) { Fail "$name has two migrations at version ${version}: $($seen[$version]) and $($file.Name)" }
		$seen[$version] = $file.Name
		$versions.Add($version)
		$chainHashes["$name/$($file.Name)"] = Get-ChainFileHash $file.FullName

		$leading = Get-LeadingCommentBlock (Get-Content $file.FullName -Raw)
		if ($leading -notmatch '(?m)^\s*--\s*release:\s*\S') {
			Fail "$name/$($file.Name) has no '-- release:' header in its LEADING comment block"
		}
	}

	$sorted = $versions | Sort-Object
	for ($i = 1; $i -lt $sorted.Count; $i++) {
		if ($sorted[$i] -ne $sorted[$i - 1] + 1) {
			Fail "$name has a numbering gap between $($sorted[$i - 1]) and $($sorted[$i])"
		}
	}
	if ($sorted[0] -ne 1) { Fail "$name does not start at 0001 (starts at $($sorted[0]))" }

	$baselineFor[$name] = $sorted[-1]
	$legacyCountFor[$name] = $files.Count

	# The live data migrations: a shared NNNN prefix is refused by collect_data_migrations, and a header
	# below the first statement is recorded 'unspecified' (a warning at boot).
	$dataDir = Join-Path $dir 'data'
	$data = @()
	if (Test-Path $dataDir) { $data = @(Get-ChildItem $dataDir -Filter '*.sql' | Sort-Object Name) }
	$prefixes = @{}
	$firstRun = 0
	for ($index = 0; $index -lt $data.Count; $index++) {
		$step = $data[$index]
		if ($step.Name -notmatch '^(\d{4})_') { Fail "$name/data/$($step.Name) does not start with a 4-digit NNNN_ prefix" }
		if ($prefixes.ContainsKey($Matches[1])) { Fail "$name/data has two migrations at prefix $($Matches[1]): $($prefixes[$Matches[1]]) and $($step.Name)" }
		$prefixes[$Matches[1]] = $step.Name
		$leading = Get-LeadingCommentBlock (Get-Content $step.FullName -Raw)
		if ($leading -notmatch '(?m)^\s*--\s*release:\s*\S') {
			Fail "$name/data/$($step.Name) has no '-- release:' header in its LEADING comment block"
		}
		# A baseline supersedes every data migration before it (collect_data_migrations).
		if ($leading -match '(?m)^\s*--\s*baseline\s*$') { $firstRun = $index }
	}
	$ids = @()
	for ($index = $firstRun; $index -lt $data.Count; $index++) { $ids += [System.IO.Path]::GetFileNameWithoutExtension($data[$index].Name) }
	$dataIdsFor[$name] = $ids

	Write-Output ("      {0,-9} legacy chain 0001..{1:d4} ({2} files, frozen), {3} data migration(s), {4} run on a fresh database" -f $name, $sorted[-1], $files.Count, $data.Count, $ids.Count)
}

# The frozen chain's bytes: every file must match the manifest, and the manifest must list every file.
$chainPaths = @($chainHashes.Keys | Sort-Object)
if ($WriteChainManifest)
{
	if (Test-Path -LiteralPath $ChainManifest)
	{
		Fail "$ChainManifest already exists - the chain is frozen, so its manifest is never rewritten"
	}
	$lines = @(
		'# db_legacy_chain.sha256 - the frozen legacy migration chain, stage/server/db/<db>/NNNN_*.sql.',
		'# Checked by db_migrate_verify.ps1 step 1. sha256 of each file with CRLF folded to LF (its',
		'# committed form). NEVER edit this file: the chain is frozen, a schema change goes in the model.'
	)
	foreach ($path in $chainPaths)
	{
		$lines += "$($chainHashes[$path])  $path"
	}
	[System.IO.File]::WriteAllText($ChainManifest, (($lines -join "`n") + "`n"), (New-Object System.Text.UTF8Encoding $false))
	Write-Output "      wrote $($chainPaths.Count) chain checksum(s) -> $ChainManifest"
	exit 0
}
if (-not (Test-Path -LiteralPath $ChainManifest))
{
	Fail "no chain manifest at $ChainManifest - the frozen chain cannot be checked"
}
$manifest = Read-ChainManifest $ChainManifest
$chainProblems = New-Object System.Collections.Generic.List[string]
foreach ($path in $chainPaths)
{
	if (-not $manifest.ContainsKey($path))
	{
		$chainProblems.Add("ADDED    stage/server/db/$path (not in the manifest)")
	}
	elseif ($manifest[$path] -ne $chainHashes[$path])
	{
		$chainProblems.Add("EDITED   stage/server/db/$path")
	}
}
foreach ($path in @($manifest.Keys | Sort-Object))
{
	if (-not $chainHashes.ContainsKey($path))
	{
		$chainProblems.Add("DELETED  stage/server/db/$path")
	}
}
if ($chainProblems.Count -gt 0)
{
	foreach ($problem in $chainProblems)
	{
		Write-Output "      $problem"
	}
	Fail ("the frozen legacy chain changed ({0} file(s) above) - restore each from git (git checkout -- <path>); the chain never changes, a schema change goes in the C++ model" -f $chainProblems.Count)
}
Write-Output ("      legacy chain checksums: {0} file(s) match {1}" -f $chainPaths.Count, (Split-Path -Leaf $ChainManifest))

if ($LintOnly)
{
	Write-Output 'PASS (lint only): step 1 passed; steps 2-7 not run'
	exit 0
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
Write-Output '[3/7] player.db - booting the login server against a fresh database (built from the model)'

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

# What a database built from the model records: ONE backfilled baseline row at the last legacy number,
# user_version at the same number, and the newest-baseline-onward data migrations in schemata's ledger.
function Assert-BuiltFromModel([string]$name, [string]$log) {
	$baseline = $baselineFor[$name]
	$dataCount = $dataIdsFor[$name].Count
	if ($log -notmatch [regex]::Escape("$name.db: built from the model - recorded legacy schema baseline $baseline")) {
		Fail "$name.db was not built from the model at legacy baseline $baseline"
	}
	if ($log -notmatch [regex]::Escape("$name.db: open (model schema, legacy history 1 row(s), $dataCount data migration(s) recorded)")) {
		Fail "$name.db did not open with 1 baseline row and $dataCount data migration(s) recorded"
	}
}

Invoke-Server $loginExe '1'

$loginLog = Join-Path $testDir 'loginserver.log'
if (-not (Test-Path $loginLog)) { Fail "no loginserver.log produced at $loginLog" }
$log = Get-Content $loginLog -Raw

Assert-BuiltFromModel 'player' $log
if ($log -match 'declares no') { Fail 'a migration was applied without a release declaration' }
$playerDb = Join-Path $testDir 'data\player.db'
if (-not (Test-Path $playerDb)) { Fail 'player.db was not created' }

# One baseline row, at the legacy baseline, marked backfilled; user_version matches. Same shape as the
# check in world_boot_verify.ps1.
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
    sys.exit("expected 1 baseline history row on a model-built database, found {}".format(len(rows)))
number, release, description, checksum, applied_at, build, backfilled = rows[0]
if number != expected_version:
    sys.exit("baseline row has version {}, expected {}".format(number, expected_version))
if description != "code_first_baseline":
    sys.exit("baseline row description is '{}'".format(description))
if not release or release == "unspecified":
    sys.exit("baseline recorded release '{}'".format(release))
if len(checksum) != 16 or not applied_at or not build:
    sys.exit("baseline row is incomplete")
if backfilled != 1:
    sys.exit("baseline row is not marked backfilled")
print("ok")
'@

$result = & python $checkScript $playerDb $baselineFor['player']
if ($LASTEXITCODE -ne 0) { Fail "player schema_migrations: $result" }
Write-Output ("      player    built from the model, baseline row at schema {0}, {1} data migration(s)" -f $baselineFor['player'], $dataIdsFor['player'].Count)

# ---------------------------------------------------------------------------------------------------
Write-Output '[4/7] player.db - an unchanged reboot is a no-op, and an OLD-shape database is upgraded with its history kept'

# The old "migrations re-ran on an already-migrated database" check, restated for code-first: a database
# already at the model must not be rebuilt, re-baselined or re-migrated.
Remove-Item $loginLog -Force
Invoke-Server $loginExe '1'
$log = Get-Content $loginLog -Raw
if ($log -match 'built from the model') { Fail 'an already-built database was re-baselined on the next boot' }
if ($log -match 'brought in line with the model') { Fail 'an already-built database was re-planned on the next boot - the schema pass is not idempotent' }
if ($log -match 'applied data migration') { Fail 'a data migration re-ran on an already-migrated database' }
$result = & python $checkScript $playerDb $baselineFor['player']
if ($LASTEXITCODE -ne 0) { Fail "player schema_migrations after an unchanged reboot: $result" }
Write-Output '      unchanged boot did nothing'

# The old "history backfill for a pre-existing database" tested a database that predates the history
# table. Under code-first the pre-existing case that still exists is a database the OLD runner built:
# the legacy .sql chain's schema, one real schema_migrations row per file, applied_at as text. It must
# be (1) refused by name on an ordinary boot, untouched, and (2) upgraded under the DEV destructive
# opt-in - backed up first, timestamps converted, its real history KEPT rather than replaced by a
# baseline row. (Dropping schema_migrations from a model-built database is NOT tested: the fingerprint
# fast path deliberately skips the schema pass, so it is not healed and the boot aborts.)
$upgradeDir = Join-Path $testDir 'data\upgrade'
New-Item -ItemType Directory -Force $upgradeDir | Out-Null
$oldShapeScript = Join-Path $testDir 'build_old_player.py'
Set-Content -Path $oldShapeScript -Encoding utf8 -Value @'
import glob, os, sqlite3, sys

out, legacy_dir = sys.argv[1], sys.argv[2]
connection = sqlite3.connect(out)
# The runner's own table as it was: applied_at is TEXT "YYYY-MM-DD HH:MM:SS".
connection.execute("CREATE TABLE schema_migrations (version INTEGER PRIMARY KEY, release_version TEXT NOT NULL,"
                   " description TEXT NOT NULL, checksum TEXT NOT NULL, applied_at TEXT NOT NULL,"
                   " applied_by_build TEXT NOT NULL, backfilled INTEGER NOT NULL DEFAULT 0)")
last = 0
for path in sorted(glob.glob(os.path.join(legacy_dir, "0*.sql"))):
    name = os.path.basename(path)
    last = int(name[:4])
    with open(path, encoding="utf-8") as handle:
        connection.executescript(handle.read())
    connection.execute("INSERT INTO schema_migrations VALUES (?, ?, ?, ?, ?, ?, 0)",
                       (last, "0.0.1-alpha", name[5:-4], "%016x" % last, "2026-01-01 00:00:00", "0.0.1-alpha:DEV.1+1"))
connection.execute("PRAGMA user_version = {}".format(last))
connection.commit()
connection.close()
print(last)
'@
$oldDb = Join-Path $upgradeDir 'player.db'
$built = & python $oldShapeScript $oldDb (Join-Path $repoRoot 'stage\server\db\player')
if ($LASTEXITCODE -ne 0) { Fail "could not build an old-shape player.db from the legacy chain: $built" }

$checkOld = Join-Path $testDir 'check_old_history.py'
Set-Content -Path $checkOld -Encoding utf8 -Value @'
import sqlite3, sys

db_path, expected_version, expect_upgraded = sys.argv[1], int(sys.argv[2]), sys.argv[3] == "1"
connection = sqlite3.connect(db_path)
version = connection.execute("PRAGMA user_version").fetchone()[0]
if version != expected_version:
    sys.exit("schema version {}, expected {}".format(version, expected_version))
rows = connection.execute("SELECT version, description, typeof(applied_at), backfilled FROM schema_migrations"
                          " ORDER BY version").fetchall()
if len(rows) != expected_version:
    sys.exit("expected the {} real history rows, found {}".format(expected_version, len(rows)))
for index, (number, description, applied_type, backfilled) in enumerate(rows, start=1):
    if number != index or description == "code_first_baseline" or backfilled != 0:
        sys.exit("history row {} was replaced or rewritten ({}, {}, backfilled={})".format(index, number, description, backfilled))
    wanted = "integer" if expect_upgraded else "text"
    if applied_type != wanted:
        sys.exit("row {} applied_at is {}, expected {}".format(number, applied_type, wanted))
print("ok")
'@

# (1) An ordinary boot refuses, by name, and leaves the file exactly as it was.
$loginConfig.databases = [ordered]@{ player = 'data/upgrade/player.db' }
Set-Content -Path (Join-Path $testDir 'loginserver.json') -Value ($loginConfig | ConvertTo-Json) -Encoding utf8
Remove-Item $loginLog -Force
Invoke-Server $loginExe '1'
$log = Get-Content $loginLog -Raw
if ($log -notmatch 'player\.db: schema refused: .*destructive') { Fail 'an old-shape player.db was not refused on an ordinary boot' }
if ($log -match 'login server listening') { Fail 'the login server served on an old-shape player.db it refused' }
$result = & python $checkOld $oldDb $baselineFor['player'] 0
if ($LASTEXITCODE -ne 0) { Fail "the refused old-shape player.db was modified: $result" }
Write-Output '      old-shape player.db refused by name on an ordinary boot, file untouched'

# (2) The world server with the DEV opt-in upgrades it (and builds fresh world + gamedata beside it).
Write-WorldConfig 'data/upgrade'
$worldLog = Join-Path $testDir 'worldserver.log'
if (Test-Path $worldLog) { Remove-Item $worldLog -Force }
Invoke-Server $worldExe '2' @('--allow-destructive-schema')
if (-not (Test-Path $worldLog)) { Fail "no worldserver.log produced at $worldLog" }
$log = Get-Content $worldLog -Raw
if ($log -notmatch "world: game port listening on port $worldGamePort") { Fail 'the world server did not serve after upgrading an old-shape player.db' }
if ($log -notmatch 'player\.db: backed up before the destructive change') { Fail 'the old-shape player.db was upgraded without a backup' }
if ($log -notmatch [regex]::Escape("player.db: schema_migrations timestamps converted to Unix seconds ($($baselineFor['player']) row(s))")) { Fail 'the text timestamps were not converted' }
if ($log -notmatch 'player\.db: schema brought in line with the model') { Fail 'the old-shape player.db was not brought in line with the model' }
if ($log -match 'player\.db: built from the model') { Fail 'the old-shape player.db was re-baselined - its real history must be kept' }
if ($log -notmatch [regex]::Escape("player.db: open (model schema, legacy history $($baselineFor['player']) row(s), 0 data migration(s) recorded)")) {
	Fail "the upgraded player.db did not open with its $($baselineFor['player']) real history rows"
}
if (@(Get-ChildItem $upgradeDir -Filter 'player.db.pre_destructive_*.bak').Count -ne 1) { Fail 'the pre-destructive backup file is missing' }
$result = & python $checkOld $oldDb $baselineFor['player'] 1
if ($LASTEXITCODE -ne 0) { Fail "upgraded player.db history: $result" }
Write-Output ("      DEV opt-in: backed up, timestamps converted, aligned to the model, {0} real history rows kept" -f $baselineFor['player'])

# The main run dir goes back to the login server's model-built player.db for the steps below.
Write-WorldConfig 'data'
Remove-Item $upgradeDir -Recurse -Force

# ---------------------------------------------------------------------------------------------------
Write-Output '[5/7] world.db + gamedata.db - booting the WORLD server (the half this script used to skip)'

Write-WorldConfig 'data'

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
if ($log -match 'declares no') { Fail 'a migration was applied without a release declaration' }
foreach ($name in @('world', 'gamedata')) {
	Assert-BuiltFromModel $name $log
	foreach ($id in $dataIdsFor[$name]) {
		if ($log -notmatch [regex]::Escape("$name.db: applied data migration $id")) {
			Fail "$name.db did not apply data migration $id on a fresh database"
		}
	}
	$dbPath = Join-Path $testDir "data\$name.db"
	if (-not (Test-Path $dbPath)) { Fail "$name.db was not created" }
	$result = & python $checkScript $dbPath $baselineFor[$name]
	if ($LASTEXITCODE -ne 0) { Fail "$name schema_migrations: $result" }
	Write-Output ("      {0,-9} built from the model, baseline row at schema {1}, {2} data migration(s) applied" -f $name, $baselineFor[$name], $dataIdsFor[$name].Count)
}

# ---------------------------------------------------------------------------------------------------
Write-Output '[6/7] drift detection - an EDITED applied data migration must be noticed'

# Schemata refuses a data migration whose statements changed after it ran; that refusal is the only
# enforcement append-only has left (the legacy chain is frozen and no longer read at run time). It is
# FATAL now - the runner used to warn and boot - and that is the current contract, so assert it: the
# open fails with a named error and the server does not serve.
#
# The edit is a real STATEMENT (a comment would leave the statements, and so schemata's hash, alone),
# made to the copy in the throwaway run dir, never in stage/.
$worldData = @(Get-ChildItem (Join-Path $testDir 'db\world\data') -Filter '*.sql' | Sort-Object Name)
$victimId = $dataIdsFor['world'][-1]
$victim = $worldData | Where-Object { [System.IO.Path]::GetFileNameWithoutExtension($_.Name) -eq $victimId } | Select-Object -First 1
if (-not $victim) { Fail "could not find world data migration $victimId in the staged run dir to corrupt" }
Add-Content -Path $victim.FullName -Value "`nSELECT 'drift probe appended by db_migrate_verify.ps1';" -Encoding utf8
Remove-Item $worldLog -Force
Invoke-Server $worldExe '2'

$log = Get-Content $worldLog -Raw
if ($log -notmatch 'world\.db: data migrations refused') {
	Fail 'an edited applied data migration was NOT refused - drift detection is broken, and it is the only enforcement append-only has'
}
if ($log -notmatch [regex]::Escape($victimId)) {
	Fail "the drift refusal did not name the edited migration $victimId"
}
if ($log -match "world: game port listening on port $worldGamePort") {
	Fail 'a drifted data migration did not stop the boot - it must be fatal'
}
Write-Output "      edit to $victimId refused by name and the boot aborted"

# Restoring the original bytes must let the database open again: the refusal changed nothing.
Copy-Item -Path (Join-Path $assets "server\db\world\data\$($victim.Name)") -Destination $victim.FullName -Force
Remove-Item $worldLog -Force
Invoke-Server $worldExe '2'
$log = Get-Content $worldLog -Raw
if ($log -notmatch "world: game port listening on port $worldGamePort") {
	Fail 'restoring the edited data migration did not let the world server boot again - the refusal left damage behind'
}
if ($log -match '\[ERROR\]') {
	$firstError = ([regex]'(?m)^.*\[ERROR\].*$').Match($log).Value
	Fail "world server logged an ERROR after the drifted file was restored: $firstError"
}
Write-Output '      restored file boots again, no ERROR (the refusal left the database untouched)'

# ---------------------------------------------------------------------------------------------------
Write-Output '[7/7] duplicate-prefix abort - two data migrations at one NNNN must refuse'

# collect_data_migrations logs "two data migrations share the version prefix NNNN" and returns false.
# (The legacy chain's own duplicate guard went with the runner; step 1 lints it statically.)
$dupPrefix = $victimId.Substring(0, 4)
$dupPath = Join-Path $testDir "db\world\data\${dupPrefix}_duplicate_probe.sql"
Set-Content -Path $dupPath -Encoding utf8 -Value "-- release: 0.0.1-alpha`n-- duplicate-prefix probe written by db_migrate_verify.ps1`nSELECT 1;"
Remove-Item $worldLog -Force
Invoke-Server $worldExe '2'

$log = Get-Content $worldLog -Raw
if ($log -notmatch "world\.db: two data migrations share the version prefix $dupPrefix") {
	Fail "two data migrations at prefix $dupPrefix were NOT refused - the duplicate-prefix guard is broken"
}
if ($log -match "world: game port listening on port $worldGamePort") {
	Fail 'a duplicate data-migration prefix did not stop the boot - it must be fatal'
}
Remove-Item $dupPath -Force
Write-Output '      duplicate refused and boot aborted, as it must be'

# ---------------------------------------------------------------------------------------------------
$total = $legacyCountFor['player'] + $legacyCountFor['world'] + $legacyCountFor['gamedata']
Write-Output ''
Write-Output ("PASS: all three databases built from the model at their legacy baselines - player {0}, world {1}, gamedata {2} ({3} frozen chain files linted), data migrations applied, an old-shape database upgraded with its history kept, drift refused, duplicate prefixes refused" -f $baselineFor['player'], $baselineFor['world'], $baselineFor['gamedata'], $total)
exit 0
