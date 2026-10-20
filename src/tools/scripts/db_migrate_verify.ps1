# db_migrate_verify.ps1 - auto-test for the database schema + data-migration system, ALL THREE SCHEMAS, on
# MySQL (plan .claude/design/plans/mysql_transition.md sect. 7; contract working/.claude-working/sql/
# c2_contract.md sect. 1-4).
#
# THE SYSTEM THIS TESTS. Schema is code-first (Schemata, hb_schema library). The login server ensures
# `player`; the world server ensures `world` and `gamedata`; each waits, bounded, for the other's. A fresh
# schema is created at utf8mb4_0900_bin, stamped with the build channel (database_environment), BUILT FROM
# THE C++ MODEL, with the retired SQLite-era `schema_migrations` table absent (HB-0227), and then runs its
# `data/` migrations from the newest
# `-- baseline` file onward - their history is Schemata's own `__schemata_migrations`. The cross-schema
# references are REAL foreign keys (X1-X11, X13). There is no `PRAGMA user_version` any more, and no
# SQLite chain can reach a MySQL schema, so the old "upgrade an OLD-shape hb_player" step is gone.
#
# WHAT EACH STEP PROVES
#
#   1  static lints - the frozen legacy chain (numbering, headers, and a CHECKSUM of every file against
#      db_legacy_chain.sha256 beside this script) AND the live data migrations (unique prefix,
#      leading-block headers, a phase line is `-- phase: before_schema` or `after_columns`). The chain is no longer
#      run, so the lint is the only thing that keeps it honest.
#   2  build both servers.
#   3  a cold pair boot on fresh hb_verify_ schemas: both SERVE with no ERROR, and all three are built from the
#      model - collation, stamp, the retired SQLite-era schema_migrations table absent (HB-0227), the data migrations derived from the files.
#   4  an unchanged reboot is a no-op: no DDL (table CREATE_TIMEs), no history row, no fingerprint change.
#   5  the cross-schema keys: X1-X11 + X13-X24 in information_schema.REFERENTIAL_CONSTRAINTS with the agreed
#      ON DELETE and nothing else crossing schemas; one refused orphan insert per schema pair; one cascade
#      (delete a character -> its buy-backs gone).
#   6  a destructive model drift in player is refused BY NAME on an ordinary boot (schema untouched, no
#      copy), and under the DEV opt-in (login --allow-destructive-schema) applied after a `__pd_` copy that
#      keeps the old shape and rows; the history is kept.
#   7  drift detection - an EDITED, already-applied data migration is refused (fatal, by design) naming
#      it, and restoring the file boots again with the schema untouched.
#      A DELETED applied data migration is refused by name the same way (HB-0143).
#   8  duplicate-prefix abort - two data migrations at one NNNN refuse the boot.
#   9  the name guard - a name outside the admitted set (the live hb_world / hb_player / hb_gamedata, or
#      hb_verify_*) is refused BEFORE connecting.
#  10  the LIVE upgrade (HB-0518): the live hb_world / hb_player / hb_gamedata are dumped (read only) into
#      hb_verify_upgrade_<stamp>_* copies, their cross-schema keys re-pointed at the copies, and the pair boots
#      on them. Steps 3-9 build fresh schemas, which never meet an old CHECK left beside a widened one (0061,
#      npc_offerings_chk_1); this boots what the next live boot will boot. An ordinary boot first: when the
#      model change is destructive it must be refused, and the DEV opt-in (--allow-destructive-schema, both
#      servers) must then serve. Every data migration a fresh schema runs must end recorded. The copies and
#      their __pd_ copies are dropped, on failure too. The live schemas are only ever read.
#
# Every expected value is derived from stage/server/db/, never hardcoded. Assertions read the schemas and
# the exit codes; a log line is asserted only where the point is that something is NAMED (an ERROR line
# holding the column, the migration id, the schema name), so wording changes in the facade do not break it.
#
# The run owns hb_verify_migrate_<UTC stamp>_{world,player,gamedata} (+ the `__pd_` copy step 6 makes) and
# hb_verify_upgrade_<UTC stamp>_* (step 10, + its `__pd_` copies). Every
# hb_verify_ schema older than 24 h is swept first, and this run's are dropped at the end, on failure too.
#
#   db_migrate_verify.ps1 [-Configuration Debug] [-NoBuild]
#   db_migrate_verify.ps1 -LintOnly                  step 1 alone: no build, no MySQL, nothing written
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
# PORTS ARE DELIBERATELY NOT THE DEV SERVERS' PORTS (bug 0011): the dev pair holds 12100 / 12201 /
# 12301. And every assertion that a boot succeeded is on a line printed AFTER the listeners bind, plus
# the absence of any ERROR line - the lines logged during construction cannot tell a serving server from
# one that constructed and returned 1.

param(
	[ValidateSet('Debug')][string]$Configuration = 'Debug',
	[string]$MSBuild = 'C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe',
	[switch]$LintOnly,
	[string]$ChainManifest = (Join-Path $PSScriptRoot 'db_legacy_chain.sha256'),
	[switch]$WriteChainManifest,
	# use the existing build output (a build of helbreath.slnx is a critical section - one at a time)
	[switch]$NoBuild
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'verify_servers.ps1')
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$platform = 'x64'
$loginExe = Join-Path $repoRoot ("build\bin\{0}\{1}\loginserver.exe" -f $platform, $Configuration.ToLower())
$worldExe = Join-Path $repoRoot ("build\bin\{0}\{1}\worldserver.exe" -f $platform, $Configuration.ToLower())
$assets = Join-Path $repoRoot 'stage'
$testDir = Join-Path $repoRoot 'build\dbtest'

# Ports chosen to miss the dev pair (12100 login, 12201 game, 12301 inter-server) - see the header.
$loginPort = 12190
$worldGamePort = 12291
$worldInterserverPort = 12391

# Latin-1 maps every byte to one char and back, so the CRLF fold below cannot alter any other byte.
$byteTransparentCodePage = 28591

# The model column step 6 adds behind the model's back: a real schema a newer model no longer has.
$driftTable = 'accounts'
$driftColumn = 'verify_drift_probe'
# A port nothing listens on: if the name guard ever let a refused name through, the connect fails
# instead of creating a stray schema on the DEV server.
$deadPort = 9
$guardPrefix = 'hb_prod_verifyguard'
# Step 10's source: the live schemas, the same names in every channel (only ever read).
$liveSchemas = [ordered]@{ world = 'hb_world'; player = 'hb_player'; gamedata = 'hb_gamedata' }
# Load order for the copies: parents first (player points into world, gamedata into both).
$upgradeOrder = @('world', 'player', 'gamedata')
# MySQL's "Cannot add or update a child row: a foreign key constraint fails".
$foreignKeyRefusal = 'ERROR 1452'
$probeName = 'vprobe'

# The agreed cross-schema keys (plan sect. 2.6, contract sect. 3.1; Q3 rulings). X12 does not exist.
$crossSchemaKeys = @(
	@('X1', 'player', 'player_items', 'item_id', 'world', 'items', 'id', 'NO ACTION'),
	@('X2', 'player', 'character_position', 'map_id', 'world', 'maps', 'id', 'NO ACTION'),
	@('X3', 'player', 'character_spells', 'spell_id', 'world', 'spells', 'id', 'CASCADE'),
	@('X4', 'gamedata', 'buyback_history', 'character_id,account_id', 'player', 'characters', 'id,account_id', 'CASCADE'),
	@('X5', 'gamedata', 'buyback_history', 'account_id', 'player', 'accounts', 'id', 'CASCADE'),
	@('X6', 'gamedata', 'buyback_history', 'item_id', 'world', 'items', 'id', 'CASCADE'),
	@('X15', 'gamedata', 'buyback_history', 'shop_id', 'world', 'shops', 'id', 'CASCADE'),
	@('X7', 'gamedata', 'ground_items', 'item_id', 'world', 'items', 'id', 'CASCADE'),
	@('X8', 'gamedata', 'ground_items', 'map_id', 'world', 'maps', 'id', 'CASCADE'),
	@('X9', 'gamedata', 'ground_items', 'owner_character_id', 'player', 'characters', 'id', 'NO ACTION'),
	@('X10', 'gamedata', 'spawned_creatures', 'spawn_id', 'world', 'creature_spawns', 'id', 'CASCADE'),
	@('X11', 'gamedata', 'spawned_creatures', 'creature_id', 'world', 'creatures', 'id', 'CASCADE'),
	@('X13', 'gamedata', 'sky_state', 'map_id', 'world', 'maps', 'id', 'CASCADE'),
	@('X14', 'player', 'character_masteries', 'mastery_id', 'world', 'masteries', 'id', 'CASCADE'),
	@('X16', 'player', 'characters', 'archetype_id', 'world', 'archetypes', 'id', 'NO ACTION'),
	@('X17', 'player', 'character_professions', 'profession_id', 'world', 'professions', 'id', 'CASCADE'),
	@('X18', 'player', 'placed_gameobjects', 'gameobject_id', 'world', 'gameobjects', 'id', 'CASCADE'),
	@('X19', 'player', 'placed_gameobjects', 'map_id', 'world', 'maps', 'id', 'CASCADE'),
	@('X20', 'player', 'placed_gameobjects', 'source_item_id', 'world', 'items', 'id', 'NO ACTION'),
	@('X21', 'gamedata', 'rock_tile_cooldowns', 'map_id', 'world', 'maps', 'id', 'CASCADE'),
	@('X22', 'gamedata', 'rock_clusters', 'map_id', 'world', 'maps', 'id', 'CASCADE'),
	@('X23', 'gamedata', 'rock_nodes', 'gameobject_id', 'world', 'gameobjects', 'id', 'CASCADE'),
	@('X24', 'gamedata', 'rock_respawns', 'map_id', 'world', 'maps', 'id', 'CASCADE')
)

function Fail([string]$message) {
	throw $message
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

# An [ERROR] entry of $log that contains $text, or $null. An entry is its stamped line plus the
# continuation lines under it (a Schemata refusal lists each operation on a line of its own).
function Get-ErrorNaming([string]$log, [string]$text) {
	$entries = New-Object System.Collections.Generic.List[string]
	foreach ($line in ($log -split "`r?`n")) {
		if ($line -match '^\[\d{4}-' -or $entries.Count -eq 0)
		{
			$entries.Add($line)
		}
		else
		{
			$entries[$entries.Count - 1] += ' ' + $line.Trim()
		}
	}
	foreach ($entry in $entries) {
		if ($entry -match '\[ERROR\]' -and $entry.Contains($text))
		{
			return $entry.Trim()
		}
	}
	return $null
}

# A boot that must be REFUSED: non-zero exit, never served, and an ERROR line naming $what.
function Assert-Refused($run, [string]$listening, [string]$what, [string]$case) {
	if ($run.timed_out) { Fail "$case - the server neither refused nor exited (stopped after the timeout)" }
	if ($run.log -match [regex]::Escape($listening)) { Fail "$case - the server SERVED; it must refuse" }
	if ($run.exit -eq 0) { Fail "$case - the server exited 0; a refusal must exit non-zero" }
	$line = Get-ErrorNaming $run.log $what
	if ($null -eq $line) { Fail "$case - refused (exit $($run.exit)) but no ERROR line names '$what'; first ERROR: $(Get-VerifyFirstError $run.log)" }
	return $line
}

# A boot that must SERVE: listening line and no ERROR line.
function Assert-Served($run, [string]$listening, [string]$case) {
	if ($run.timed_out) { Fail "$case - the server did not exit within the timeout (stopped)" }
	if ($run.log -notmatch [regex]::Escape($listening)) { Fail "$case - never reached a SERVING state (exit $($run.exit)); first ERROR: $(Get-VerifyFirstError $run.log)" }
	$firstError = Get-VerifyFirstError $run.log
	if ($null -ne $firstError) { Fail "$case - logged an ERROR: $firstError" }
}

# One INSERT for a probe row: the given column literals, and a filler for every other NOT NULL column
# without a default (integers 1, reals 0, text 'vprobe'), read from information_schema so a model change
# does not break the probe.
function New-ProbeInsert([string]$schema, [string]$table, [hashtable]$values) {
	$columns = @(Invoke-HbMysql -Connection $connection -Query ("SELECT COLUMN_NAME, DATA_TYPE, IFNULL(CHARACTER_MAXIMUM_LENGTH, 0), IS_NULLABLE, " +
			"IF(COLUMN_DEFAULT IS NULL, 0, 1), EXTRA FROM information_schema.COLUMNS WHERE TABLE_SCHEMA = '$schema' AND TABLE_NAME = '$table' " +
			"ORDER BY ORDINAL_POSITION"))
	if ($columns.Count -eq 0) { Fail "$schema.$table has no columns - it does not exist" }
	$names = @()
	$literals = @()
	foreach ($line in $columns) {
		$name, $type, $maxLength, $nullable, $hasDefault, $extra = $line -split "`t"
		if ($values.ContainsKey($name))
		{
			$names += "``$name``"
			$literals += $values[$name]
			continue
		}
		if ($nullable -ne 'NO' -or $hasDefault -eq '1' -or $extra -match 'auto_increment|GENERATED')
		{
			continue
		}
		$names += "``$name``"
		if ($type -match 'int$')
		{
			$literals += '1'
		}
		elseif ($type -match '^(double|float|decimal|real)$')
		{
			$literals += '0'
		}
		else
		{
			$text = $probeName
			if ([int]$maxLength -gt 0 -and $text.Length -gt [int]$maxLength)
			{
				$text = $text.Substring(0, [int]$maxLength)
			}
			$literals += "'$text'"
		}
	}
	return ('INSERT INTO `{0}`.`{1}` ({2}) VALUES ({3})' -f $schema, $table, ($names -join ', '), ($literals -join ', '))
}

# An insert that must be refused by a foreign key; returns the refusal.
function Assert-OrphanRefused([string]$schema, [string]$sql, [string]$case) {
	try
	{
		Invoke-HbMysql -Connection $connection -AllowWrite -Schema $schema -Query $sql | Out-Null
	}
	catch
	{
		$message = $_.Exception.Message
		if ($message -notmatch [regex]::Escape($foreignKeyRefusal)) { Fail "$case - refused, but not by a foreign key: $message" }
		if ($message -match 'CONSTRAINT `([^`]+)`')
		{
			return "$foreignKeyRefusal by $($Matches[1])"
		}
		return ($message -replace '^.*?(ERROR 1452)', '$1')
	}
	Fail "$case - the orphan row was ACCEPTED; the cross-schema key is not enforced"
}

# Everything an unchanged boot must leave alone in one schema: Schemata's meta (the fingerprint) and
# history, our history and stamp, and each table's CREATE_TIME (an ALTER that rebuilds a table moves it).
function Get-SchemaState([string]$schema) {
	$state = @()
	$state += Invoke-HbMysql -Connection $connection -Query ("SELECT TABLE_NAME, CREATE_TIME FROM information_schema.TABLES WHERE TABLE_SCHEMA = '$schema' " +
		"ORDER BY TABLE_NAME")
	foreach ($table in @('__schemata_meta', '__schemata_migrations', 'database_environment')) {
		$exists = Invoke-VerifyScalar -Connection $connection -Query "SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA = '$schema' AND TABLE_NAME = '$table'"
		if ([int]$exists -eq 1)
		{
			$state += "-- $table"
			$state += Invoke-HbMysql -Connection $connection -Schema $schema -Query "SELECT * FROM ``$table`` ORDER BY 1"
		}
	}
	return ($state -join "`n")
}

function Write-WorldJson($names) {
	$settings = [ordered]@{
		bind_address     = '127.0.0.1'
		port             = $worldGamePort
		interserver_port = $worldInterserverPort
		max_players      = 50
		assets_dir       = $testDir
	}
	Write-VerifyServerConfig -Path (Join-Path $testDir 'worldserver.json') -Settings $settings -Names $names -Connection $script:jsonConnection
}

$exitCode = 1
$connection = $null
$names = $null
$upgrade = $null
$copies = @()
# thrown by -LintOnly / -WriteChainManifest to leave through the finally below with success
$finishedEarly = 'db_migrate_verify: finished early'
try {
	# -----------------------------------------------------------------------------------------------
	Write-Output '[1/10] static lints - the frozen legacy chain and the live data migrations, all three schemas'

	$kinds = @('player', 'world', 'gamedata')
	# logistics is newer than the frozen legacy chain: it has data migrations and a model, no chain to lint.
	$builtKinds = $kinds + @('logistics')
	$legacyCountFor = @{}
	$dataIdsFor = @{}       # data migration ids that a FRESH schema runs (newest baseline onward)
	$chainHashes = @{}      # '<kind>/<file>' -> committed-form sha256, for the chain manifest check

	foreach ($kind in $kinds) {
		$dir = Join-Path $repoRoot "stage\server\db\$kind"
		if (-not (Test-Path $dir)) { Fail "$kind migration directory missing at $dir" }
		$files = @(Get-ChildItem $dir -Filter '*.sql' | Sort-Object Name)
		if ($files.Count -eq 0) { Fail "no $kind legacy migrations found under $dir" }

		$seen = @{}
		$versions = New-Object System.Collections.Generic.List[int]
		foreach ($file in $files) {
			if ($file.Name -notmatch '^(\d{4})_') { Fail "$kind/$($file.Name) does not start with a 4-digit NNNN_ prefix" }
			$version = [int]$Matches[1]
			if ($seen.ContainsKey($version)) { Fail "$kind has two migrations at version ${version}: $($seen[$version]) and $($file.Name)" }
			$seen[$version] = $file.Name
			$versions.Add($version)
			$chainHashes["$kind/$($file.Name)"] = Get-ChainFileHash $file.FullName

			$leading = Get-VerifyLeadingComments $file.FullName
			if ($leading -notmatch '(?m)^\s*--\s*release:\s*\S') {
				Fail "$kind/$($file.Name) has no '-- release:' header in its LEADING comment block"
			}
		}

		$sorted = $versions | Sort-Object
		for ($i = 1; $i -lt $sorted.Count; $i++) {
			if ($sorted[$i] -ne $sorted[$i - 1] + 1) {
				Fail "$kind has a numbering gap between $($sorted[$i - 1]) and $($sorted[$i])"
			}
		}
		if ($sorted[0] -ne 1) { Fail "$kind does not start at 0001 (starts at $($sorted[0]))" }

		$legacyCountFor[$kind] = $files.Count

		# The live data migrations: a shared NNNN prefix is refused by the loader, a header below the first
		# statement is recorded 'unspecified' (a warning at boot), and a phase line is `-- phase: before_schema`
		# or `-- phase: after_columns` (Schemata rc.23, HB-0665; no line = after_schema).
		$dataDir = Join-Path $dir 'data'
		$data = @()
		if (Test-Path $dataDir) { $data = @(Get-ChildItem $dataDir -Filter '*.sql' | Sort-Object Name) }
		$prefixes = @{}
		foreach ($step in $data) {
			if ($step.Name -notmatch '^(\d{4})_') { Fail "$kind/data/$($step.Name) does not start with a 4-digit NNNN_ prefix" }
			if ($prefixes.ContainsKey($Matches[1])) { Fail "$kind/data has two migrations at prefix $($Matches[1]): $($prefixes[$Matches[1]]) and $($step.Name)" }
			$prefixes[$Matches[1]] = $step.Name
			$leading = Get-VerifyLeadingComments $step.FullName
			if ($leading -notmatch '(?m)^\s*--\s*release:\s*\S') {
				Fail "$kind/data/$($step.Name) has no '-- release:' header in its LEADING comment block"
			}
			foreach ($phase in [regex]::Matches($leading, '(?m)^\s*--\s*phase:\s*(.*)$')) {
				if ($phase.Groups[1].Value.Trim() -notin @('before_schema', 'after_columns')) {
					Fail "$kind/data/$($step.Name) has '-- phase: $($phase.Groups[1].Value.Trim())' - a phase line is '-- phase: before_schema' or '-- phase: after_columns'"
				}
			}
		}
		$dataIdsFor[$kind] = Get-VerifyDataMigrationIds $dataDir

		Write-Output ("      {0,-9} legacy chain 0001..{1:d4} ({2} files, frozen), {3} data migration(s), {4} run on a fresh schema" -f $kind, $sorted[-1], $files.Count, $data.Count, $dataIdsFor[$kind].Count)
	}

	$dataIdsFor['logistics'] = Get-VerifyDataMigrationIds (Join-Path $repoRoot 'stage\server\db\logistics\data')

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
		throw $finishedEarly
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
		Write-Output 'PASS (lint only): step 1 passed; steps 2-10 not run'
		throw $finishedEarly
	}

	# -----------------------------------------------------------------------------------------------
	if ($NoBuild) {
		Write-Output "[2/10] using the existing loginserver + worldserver build ($Configuration)"
	}
	else {
		Write-Output "[2/10] building loginserver + worldserver ($Configuration)"
		foreach ($project in @('loginserver\loginserver.vcxproj', 'server\server.vcxproj')) {
			& $MSBuild (Join-Path $repoRoot "src\$project") `
				/p:Configuration=$Configuration /p:Platform=$platform "/p:SolutionDir=$repoRoot\" /m /v:minimal /nologo /nodeReuse:false
			if ($LASTEXITCODE -ne 0) { Fail "build failed: $project" }
		}
	}
	if (-not (Test-Path $loginExe)) { Fail "loginserver.exe not found at $loginExe" }
	if (-not (Test-Path $worldExe)) { Fail "worldserver.exe not found at $worldExe" }

	# -----------------------------------------------------------------------------------------------
	Write-Output '[3/10] a cold pair boot on fresh hb_verify_ schemas - all three built from the model'

	$connection = Get-HbDbConnection
	$script:jsonConnection = $connection
	Remove-StaleVerifySchemas -OlderThanHours 24 -Connection $connection | ForEach-Object { Write-Output "      $_" }
	$names = New-VerifySchemaNames -Script migrate
	Write-Output "      schemas $($names.world), _player, _gamedata"

	if (Test-Path $testDir) { Remove-Item $testDir -Recurse -Force }
	New-Item -ItemType Directory -Force $testDir | Out-Null
	& (Join-Path $PSScriptRoot 'deploy_assets.ps1') -Side server -Dest $testDir | Out-Null

	$loginSettings = [ordered]@{
		bind_address           = '127.0.0.1'
		port                   = $loginPort
		max_connections        = 10
		password_pepper        = '00112233445566778899aabbccddeeff'
		assets_dir             = $testDir
		world_address          = '127.0.0.1'
		world_interserver_port = $worldInterserverPort
		world_game_port        = $worldGamePort
	}
	Write-VerifyServerConfig -Path (Join-Path $testDir 'loginserver.json') -Settings $loginSettings -Names $names -Connection $connection
	Write-WorldJson $names

	$worldListening = $script:verify_world_listening -f $worldGamePort
	$loginListening = $script:verify_login_listening -f $loginPort

	$started = Get-Date
	$pair = Invoke-VerifyServerPair -Directory $testDir -WorldExe $worldExe -LoginExe $loginExe -RunSeconds 2
	Write-Output ("      cold pair boot + 2 s run: {0:N1} s" -f ((Get-Date) - $started).TotalSeconds)
	if ($pair.timed_out) { Fail "the cold pair did not exit within $($script:verify_boot_timeout_seconds) s (stopped)" }
	Assert-Served ([pscustomobject]@{ timed_out = $false; exit = $pair.world_exit; log = $pair.world_log }) $worldListening 'world server, cold boot'
	Assert-Served ([pscustomobject]@{ timed_out = $false; exit = $pair.login_exit; log = $pair.login_log }) $loginListening 'login server, cold boot'
	if (($pair.world_log + $pair.login_log) -match 'declares no') { Fail 'a migration was applied without a release declaration' }
	foreach ($kind in $builtKinds) {
		$problem = Get-VerifySchemaProblem -Schema $names.$kind -DataIds $dataIdsFor[$kind] -Connection $connection
		if ($null -ne $problem) { Fail $problem }
		Write-Output ("      {0,-9} built from the model, stamped {1}, {2} data migration(s) recorded" -f $kind, $script:verify_expected_channel, $dataIdsFor[$kind].Count)
	}

	# -----------------------------------------------------------------------------------------------
	Write-Output '[4/10] an unchanged reboot of the pair is a no-op'

	$before = @{}
	foreach ($kind in $builtKinds) { $before[$kind] = Get-SchemaState $names.$kind }
	$pair = Invoke-VerifyServerPair -Directory $testDir -WorldExe $worldExe -LoginExe $loginExe -RunSeconds 1
	if ($pair.timed_out) { Fail 'the warm pair did not exit within the timeout (stopped)' }
	Assert-Served ([pscustomobject]@{ timed_out = $false; exit = $pair.world_exit; log = $pair.world_log }) $worldListening 'world server, warm boot'
	Assert-Served ([pscustomobject]@{ timed_out = $false; exit = $pair.login_exit; log = $pair.login_log }) $loginListening 'login server, warm boot'
	foreach ($kind in $builtKinds) {
		if ((Get-SchemaState $names.$kind) -ne $before[$kind]) {
			Fail "$($names.$kind) changed on an unchanged reboot (DDL, history or fingerprint) - the ensure pass is not idempotent"
		}
	}
	Write-Output '      no DDL, no history row, no fingerprint change in any schema'

	# -----------------------------------------------------------------------------------------------
	Write-Output '[5/10] cross-schema keys: X1-X11, X13-X24, one refused orphan per schema pair, two cascades'

	$kindOf = @{ $names.world = 'world'; $names.player = 'player'; $names.gamedata = 'gamedata'; $names.logistics = 'logistics' }
	$found = @{}
	$keyRows = @(Invoke-HbMysql -Connection $connection -Query (
			"SELECT k.TABLE_SCHEMA, k.TABLE_NAME, k.CONSTRAINT_NAME, GROUP_CONCAT(k.COLUMN_NAME ORDER BY k.ORDINAL_POSITION), " +
			"k.REFERENCED_TABLE_SCHEMA, k.REFERENCED_TABLE_NAME, GROUP_CONCAT(k.REFERENCED_COLUMN_NAME ORDER BY k.ORDINAL_POSITION), r.DELETE_RULE " +
			"FROM information_schema.KEY_COLUMN_USAGE k JOIN information_schema.REFERENTIAL_CONSTRAINTS r " +
			"ON r.CONSTRAINT_SCHEMA = k.CONSTRAINT_SCHEMA AND r.CONSTRAINT_NAME = k.CONSTRAINT_NAME AND r.TABLE_NAME = k.TABLE_NAME " +
			"WHERE k.TABLE_SCHEMA IN ('$($names.world)', '$($names.player)', '$($names.gamedata)') " +
			"AND k.REFERENCED_TABLE_SCHEMA IS NOT NULL AND k.REFERENCED_TABLE_SCHEMA <> k.TABLE_SCHEMA " +
			"GROUP BY k.TABLE_SCHEMA, k.TABLE_NAME, k.CONSTRAINT_NAME, k.REFERENCED_TABLE_SCHEMA, k.REFERENCED_TABLE_NAME, r.DELETE_RULE"))
	foreach ($row in $keyRows) {
		$schema, $table, $constraint, $columns, $refSchema, $refTable, $refColumns, $rule = $row -split "`t"
		$childKind = $kindOf[$schema]
		$parentKind = $kindOf[$refSchema]
		if ($null -eq $parentKind) { Fail "$schema.$table key $constraint points OUTSIDE this run's schemas, at $refSchema.$refTable" }
		$found["$childKind|$table|$columns|$parentKind|$refTable|$refColumns"] = @($constraint, $rule)
	}
	foreach ($key in $crossSchemaKeys) {
		$id, $childKind, $table, $columns, $parentKind, $refTable, $refColumns, $rule = $key
		$lookup = "$childKind|$table|$columns|$parentKind|$refTable|$refColumns"
		if (-not $found.ContainsKey($lookup)) { Fail "$id missing: no key $childKind.$table($columns) -> $parentKind.$refTable($refColumns)" }
		if ($found[$lookup][1] -ne $rule) { Fail "$id $($found[$lookup][0]) is ON DELETE $($found[$lookup][1]), agreed $rule" }
	}
	if ($keyRows.Count -ne $crossSchemaKeys.Count) {
		Fail "$($keyRows.Count) cross-schema key(s) found, $($crossSchemaKeys.Count) agreed - an unagreed key crosses schemas"
	}
	Write-Output "      $($crossSchemaKeys.Count) cross-schema keys present with the agreed ON DELETE, none other"

	$missingItem = [int64](Invoke-VerifyScalar -Connection $connection -Query "SELECT COALESCE(MAX(id), 0) + 1000000 FROM ``$($names.world)``.``items``")
	$missingMap = [int64](Invoke-VerifyScalar -Connection $connection -Query "SELECT COALESCE(MAX(id), 0) + 1000000 FROM ``$($names.world)``.``maps``")
	$item = Invoke-VerifyScalar -Connection $connection -Query "SELECT MIN(id) FROM ``$($names.world)``.``items``"
	if ($null -eq $item -or $item -eq 'NULL') { Fail "$($names.world).items is empty - the seed did not land" }
	$now = [DateTimeOffset]::UtcNow.ToUnixTimeSeconds()

	Invoke-HbMysql -Connection $connection -AllowWrite -Schema $names.player -Query (New-ProbeInsert $names.player 'accounts' @{ name = "'$probeName'"; created_at = "$now" }) | Out-Null
	$account = Invoke-VerifyScalar -Connection $connection -Schema $names.player -Query "SELECT id FROM accounts WHERE name = '$probeName'"

	$refusal = Assert-OrphanRefused $names.player (New-ProbeInsert $names.player 'player_items' @{ account_id = "$account"; character_id = 'NULL'; item_id = "$missingItem" }) 'player -> world (X1)'
	Write-Output "      player -> world   refused: $refusal"
	# A probe shop of its own: a seeded shop is named by npc_offerings (NO ACTION), so it cannot be deleted for the X15 cascade.
	Invoke-HbMysql -Connection $connection -AllowWrite -Schema $names.world -Query (New-ProbeInsert $names.world 'shops' @{ internal_name = "'$probeName'" }) | Out-Null
	$shop = Invoke-VerifyScalar -Connection $connection -Schema $names.world -Query "SELECT id FROM shops WHERE internal_name = '$probeName'"
	$missingShop = [int64](Invoke-VerifyScalar -Connection $connection -Query "SELECT COALESCE(MAX(id), 0) + 1000000 FROM ``$($names.world)``.``shops``")
	$refusal = Assert-OrphanRefused $names.gamedata (New-ProbeInsert $names.gamedata 'buyback_history' @{ account_id = "$($missingItem)"; character_id = "$($missingItem)"; shop_id = "$shop"; item_id = "$item" }) 'gamedata -> player (X4/X5)'
	Write-Output "      gamedata -> player refused: $refusal"
	$refusal = Assert-OrphanRefused $names.gamedata (New-ProbeInsert $names.gamedata 'sky_state' @{ map_id = "$missingMap" }) 'gamedata -> world (X13)'
	Write-Output "      gamedata -> world refused: $refusal"

	Invoke-HbMysql -Connection $connection -AllowWrite -Schema $names.player -Query (New-ProbeInsert $names.player 'characters' @{ account_id = "$account"; name = "'$probeName'"; created_at = "$now" }) | Out-Null
	$character = Invoke-VerifyScalar -Connection $connection -Schema $names.player -Query "SELECT id FROM characters WHERE name = '$probeName'"
	$refusal = Assert-OrphanRefused $names.gamedata (New-ProbeInsert $names.gamedata 'buyback_history' @{ account_id = "$account"; character_id = "$character"; shop_id = "$missingShop"; item_id = "$item"; sold_at = "$now" }) 'gamedata -> world shops (X15)'
	Write-Output "      gamedata -> world shops refused: $refusal"
	Invoke-HbMysql -Connection $connection -AllowWrite -Schema $names.gamedata -Query (New-ProbeInsert $names.gamedata 'buyback_history' @{ account_id = "$account"; character_id = "$character"; shop_id = "$shop"; item_id = "$item"; sold_at = "$now" }) | Out-Null
	$held = Invoke-VerifyScalar -Connection $connection -Query "SELECT COUNT(*) FROM ``$($names.gamedata)``.``buyback_history`` WHERE character_id = $character"
	if ([int]$held -ne 1) { Fail "the cascade probe's buy-back row was not written ($held row(s))" }
	Invoke-HbMysql -Connection $connection -AllowWrite -Schema $names.player -Query "DELETE FROM characters WHERE id = $character" | Out-Null
	$held = Invoke-VerifyScalar -Connection $connection -Query "SELECT COUNT(*) FROM ``$($names.gamedata)``.``buyback_history`` WHERE character_id = $character"
	if ([int]$held -ne 0) { Fail "deleting character $character left $held buy-back row(s) in gamedata - X4 did not cascade" }
	Write-Output "      delete character $character -> its buy-back row gone from gamedata (X4 CASCADE)"
	Invoke-HbMysql -Connection $connection -AllowWrite -Schema $names.player -Query (New-ProbeInsert $names.player 'characters' @{ account_id = "$account"; name = "'$probeName'"; created_at = "$now" }) | Out-Null
	$character = Invoke-VerifyScalar -Connection $connection -Schema $names.player -Query "SELECT id FROM characters WHERE name = '$probeName'"
	Invoke-HbMysql -Connection $connection -AllowWrite -Schema $names.gamedata -Query (New-ProbeInsert $names.gamedata 'buyback_history' @{ account_id = "$account"; character_id = "$character"; shop_id = "$shop"; item_id = "$item"; sold_at = "$now" }) | Out-Null
	Invoke-HbMysql -Connection $connection -AllowWrite -Schema $names.world -Query "DELETE FROM shops WHERE id = $shop" | Out-Null
	$held = Invoke-VerifyScalar -Connection $connection -Query "SELECT COUNT(*) FROM ``$($names.gamedata)``.``buyback_history`` WHERE shop_id = $shop"
	if ([int]$held -ne 0) { Fail "deleting shop $shop left $held buy-back row(s) in gamedata - X15 did not cascade" }
	Write-Output "      delete shop $shop -> its buy-back row gone from gamedata (X15 CASCADE)"

	# -----------------------------------------------------------------------------------------------
	Write-Output '[6/10] a destructive drift in player: refused by name, then applied under the DEV opt-in after a __pd_ copy'

	# A schema an OLDER model built: one column the current model does not have. The recorded model
	# fingerprint is removed too, as a model change would leave it stale - otherwise the matching
	# fingerprint lets the ensure skip reading the live schema, which is its documented fast path.
	Invoke-HbMysql -Connection $connection -AllowWrite -Schema $names.player -Query ("ALTER TABLE ``$driftTable`` ADD COLUMN ``$driftColumn`` BIGINT NULL; " +
		"UPDATE ``$driftTable`` SET ``$driftColumn`` = 7; DELETE FROM __schemata_meta") | Out-Null
	$historyBefore = @(Get-VerifyAppliedDataMigrations -Schema $names.player -Connection $connection) -join ','
	$rowsBefore = [int](Invoke-VerifyScalar -Connection $connection -Schema $names.player -Query "SELECT COUNT(*) FROM ``$driftTable``")
	$hasColumn = "SELECT COUNT(*) FROM information_schema.COLUMNS WHERE TABLE_SCHEMA = '{0}' AND TABLE_NAME = '$driftTable' AND COLUMN_NAME = '$driftColumn'"
	$copyQuery = "SHOW DATABASES LIKE '$($names.player -replace '_', '\_')\_\_pd\_%'"

	# (1) An ordinary boot of the login server (world and gamedata are ready, so it boots alone) refuses.
	$run = Invoke-VerifyServerAlone -Directory $testDir -Exe $loginExe -LogName 'loginserver.log' -Arguments @('--run-seconds', '1')
	$line = Assert-Refused $run $loginListening $driftColumn 'destructive drift, ordinary boot'
	if ([int](Invoke-VerifyScalar -Connection $connection -Query ($hasColumn -f $names.player)) -ne 1) { Fail 'the refused boot dropped the column anyway' }
	if (@(Invoke-HbMysql -Connection $connection -Query $copyQuery).Count -ne 0) { Fail 'the refused boot made a __pd_ copy - only the DEV opt-in copies' }
	Write-Output "      ordinary boot refused, schema untouched: $($line.Substring(0, [math]::Min(120, $line.Length)))"

	# (2) The DEV opt-in, on the server that owns player, copies the schema and then applies the drop.
	$run = Invoke-VerifyServerAlone -Directory $testDir -Exe $loginExe -LogName 'loginserver.log' -Arguments @('--run-seconds', '1', '--allow-destructive-schema')
	Assert-Served $run $loginListening 'destructive drift, DEV opt-in'
	$copies = @(Invoke-HbMysql -Connection $connection -Query $copyQuery)
	if ($copies.Count -ne 1) { Fail "the DEV opt-in left $($copies.Count) __pd_ copies of $($names.player), expected 1" }
	$copy = $copies[0]
	if ($run.log -notmatch [regex]::Escape($copy)) { Fail "the __pd_ copy $copy is not named in the login log" }
	if ([int](Invoke-VerifyScalar -Connection $connection -Query ($hasColumn -f $names.player)) -ne 0) { Fail 'the DEV opt-in did not drop the drifted column' }
	if ([int](Invoke-VerifyScalar -Connection $connection -Query ($hasColumn -f $copy)) -ne 1) { Fail "the copy $copy does not keep the old shape ($driftColumn missing)" }
	$copyRows = [int](Invoke-VerifyScalar -Connection $connection -Query "SELECT COUNT(*) FROM ``$copy``.``$driftTable`` WHERE ``$driftColumn`` = 7")
	if ($copyRows -ne $rowsBefore) { Fail "the copy holds $copyRows $driftTable row(s) with the old column, the schema had $rowsBefore" }
	if ((@(Get-VerifyAppliedDataMigrations -Schema $names.player -Connection $connection) -join ',') -ne $historyBefore) { Fail 'the DEV opt-in rewrote the data migration history' }
	$problem = Get-VerifySchemaProblem -Schema $names.player -DataIds $dataIdsFor['player'] -Connection $connection
	if ($null -ne $problem) { Fail "after the DEV opt-in: $problem" }
	Write-Output "      DEV opt-in: copied to $copy ($copyRows row(s), old shape), column dropped, history kept"
	Remove-VerifySchemas -Names $copies -Connection $connection | ForEach-Object { Write-Output "      $_" }
	$copies = @()

	# -----------------------------------------------------------------------------------------------
	Write-Output '[7/10] drift detection - an EDITED applied data migration must be refused by name'

	# The data migration's CONTENT hash is what Schemata records and compares (contract sect. 4.1), so any
	# byte edit of an applied file is refused, fatally. The edit is made to the copy in the throwaway run
	# dir, never in stage/. The world server boots alone: player and gamedata are ready.
	if ($dataIdsFor['world'].Count -eq 0) { Fail 'world has no data migration to edit' }
	$victimId = $dataIdsFor['world'][-1]
	$victim = Join-Path $testDir "db\world\data\$victimId.sql"
	if (-not (Test-Path $victim)) { Fail "could not find world data migration $victimId in the staged run dir to corrupt" }
	$worldBefore = Get-SchemaState $names.world
	Add-Content -Path $victim -Value "`nDELETE FROM ``items`` WHERE ``id`` < 0;" -Encoding utf8
	$run = Invoke-VerifyServerAlone -Directory $testDir -Exe $worldExe -LogName 'worldserver.log' -Arguments @('--run-seconds', '2')
	$line = Assert-Refused $run $worldListening $victimId 'edited applied data migration'
	if ((Get-SchemaState $names.world) -ne $worldBefore) { Fail 'the refused boot changed the world schema' }
	Write-Output "      edit to $victimId refused by name, boot aborted, schema untouched"

	# Restoring the original bytes must let the schema open again: the refusal changed nothing.
	Copy-Item -Path (Join-Path $assets "server\db\world\data\$victimId.sql") -Destination $victim -Force
	$run = Invoke-VerifyServerAlone -Directory $testDir -Exe $worldExe -LogName 'worldserver.log' -Arguments @('--run-seconds', '2')
	Assert-Served $run $worldListening 'restored data migration'
	Write-Output '      restored file boots again, no ERROR'

	# HB-0143: a DELETED applied data migration is refused by name too (Schemata's refuse_missing, rc.15). With the
	# newest baseline gone the older one becomes the list, and the missing id is still refused first.
	Remove-Item -LiteralPath $victim -Force
	$run = Invoke-VerifyServerAlone -Directory $testDir -Exe $worldExe -LogName 'worldserver.log' -Arguments @('--run-seconds', '2')
	$line = Assert-Refused $run $worldListening $victimId 'deleted applied data migration'
	if ($run.log -notmatch [regex]::Escape("no file for $victimId")) { Fail "the deleted migration $victimId was refused, but not listed as a recorded migration with no file: $line" }
	if ((Get-SchemaState $names.world) -ne $worldBefore) { Fail 'the boot refused for a deleted migration changed the world schema' }
	Write-Output "      delete of $victimId refused by name, boot aborted, schema untouched"
	Copy-Item -Path (Join-Path $assets "server\db\world\data\$victimId.sql") -Destination $victim -Force
	$run = Invoke-VerifyServerAlone -Directory $testDir -Exe $worldExe -LogName 'worldserver.log' -Arguments @('--run-seconds', '2')
	Assert-Served $run $worldListening 'restored deleted data migration'
	Write-Output '      restored file boots again, no ERROR'

	# -----------------------------------------------------------------------------------------------
	Write-Output '[8/10] duplicate-prefix abort - two data migrations at one NNNN must refuse'

	$dupPrefix = $victimId.Substring(0, 4)
	$dupPath = Join-Path $testDir "db\world\data\${dupPrefix}_duplicate_probe.sql"
	Set-Content -Path $dupPath -Encoding utf8 -Value "-- release: 0.0.1-alpha`n-- duplicate-prefix probe written by db_migrate_verify.ps1`nDELETE FROM ``items`` WHERE ``id`` < 0;"
	$run = Invoke-VerifyServerAlone -Directory $testDir -Exe $worldExe -LogName 'worldserver.log' -Arguments @('--run-seconds', '2')
	$line = Assert-Refused $run $worldListening $dupPrefix 'duplicate data-migration prefix'
	Remove-Item -LiteralPath $dupPath -Force
	Write-Output "      duplicate prefix $dupPrefix refused and boot aborted"

	# -----------------------------------------------------------------------------------------------
	Write-Output '[9/10] the name guard - a schema name outside the admitted set is refused before connecting'

	$guard = [pscustomobject]@{ world = "${guardPrefix}_world"; player = "${guardPrefix}_player"; gamedata = "${guardPrefix}_gamedata"; logistics = "${guardPrefix}_logistics" }
	$script:jsonConnection = @{ host = $connection.host; port = $deadPort; user = $connection.user; password = $connection.password }
	Write-WorldJson $guard
	$run = Invoke-VerifyServerAlone -Directory $testDir -Exe $worldExe -LogName 'worldserver.log' -Arguments @('--run-seconds', '2')
	$line = Assert-Refused $run $worldListening $guard.world 'schema name outside the admitted set'
	if ($run.log -match "Can't connect|\b2003\b") { Fail 'the guard let the name reach a connect attempt - it must refuse BEFORE connecting' }
	foreach ($name in @($guard.world, $guard.player, $guard.gamedata, $guard.logistics)) {
		if (Test-VerifySchemaExists $name $connection) { Fail "$name exists on the server" }
	}
	Write-Output "      refused before connecting: $($line.Substring(0, [math]::Min(120, $line.Length)))"
	$script:jsonConnection = $connection
	Write-WorldJson $names

	# -----------------------------------------------------------------------------------------------
	Write-Output '[10/10] the live upgrade - copies of the live schemas booted by this build'

	$upgrade = New-VerifySchemaNames -Script upgrade
	Write-Output "      copies $($upgrade.world), _player, _gamedata"
	foreach ($kind in $upgradeOrder) {
		$live = $liveSchemas[$kind]
		if (-not (Test-VerifySchemaExists $live $connection)) { Fail "the live schema $live does not exist - nothing to upgrade" }
		$dumpFile = Join-Path $testDir "upgrade_$kind.sql"
		Invoke-HbMysqlProcess -Tool 'mysqldump.exe' -Connection $connection -Arguments @(
			'--default-character-set=utf8mb4', '--single-transaction', '--set-gtid-purged=OFF', "--result-file=$dumpFile", $live) | Out-Null
		# Cross-schema keys name their parent schema: point them at the copies, never at the live schemas.
		$utf8 = New-Object System.Text.UTF8Encoding $false
		$text = [System.IO.File]::ReadAllText($dumpFile, $utf8)
		foreach ($other in $upgradeOrder) {
			$text = $text.Replace(('`{0}`.' -f $liveSchemas[$other]), ('`{0}`.' -f $upgrade.$other))
		}
		[System.IO.File]::WriteAllText($dumpFile, $text, $utf8)
		Invoke-HbMysql -Connection $connection -AllowWrite -NoBinlog -Query (
			"CREATE DATABASE ``$($upgrade.$kind)`` CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_bin") | Out-Null
		Invoke-HbMysql -Connection $connection -AllowWrite -Schema $upgrade.$kind -InputFile $dumpFile | Out-Null
		Remove-Item -LiteralPath $dumpFile
		$liveIds = @(Get-VerifyAppliedDataMigrations -Schema $upgrade.$kind -Connection $connection)
		Write-Output ("      {0,-9} copied from {1}: {2} data migration(s) already recorded" -f $kind, $live, $liveIds.Count)
	}
	$leaked = Invoke-VerifyScalar -Connection $connection -Query ("SELECT COUNT(*) FROM information_schema.KEY_COLUMN_USAGE WHERE TABLE_SCHEMA IN " +
		"('$($upgrade.world)', '$($upgrade.player)', '$($upgrade.gamedata)') AND REFERENCED_TABLE_SCHEMA IN ('hb_world', 'hb_player', 'hb_gamedata')")
	if ([int]$leaked -ne 0) { Fail "a copy still holds $leaked key column(s) pointing at a live schema" }

	Write-WorldJson $upgrade
	Write-VerifyServerConfig -Path (Join-Path $testDir 'loginserver.json') -Settings $loginSettings -Names $upgrade -Connection $connection
	$pair = Invoke-VerifyServerPair -Directory $testDir -WorldExe $worldExe -LoginExe $loginExe -RunSeconds 2
	if ($pair.timed_out) { Fail 'the upgrade pair did not exit within the timeout (stopped)' }
	$served = ($pair.world_log -match [regex]::Escape($worldListening)) -and ($pair.login_log -match [regex]::Escape($loginListening))
	if ($served) {
		Assert-Served ([pscustomobject]@{ timed_out = $false; exit = $pair.world_exit; log = $pair.world_log }) $worldListening 'world server, live upgrade'
		Assert-Served ([pscustomobject]@{ timed_out = $false; exit = $pair.login_exit; log = $pair.login_log }) $loginListening 'login server, live upgrade'
		Write-Output '      an ordinary boot upgrades the live schemas: no DEV opt-in needed'
	}
	else {
		$refusal = Get-VerifyFirstError ($pair.world_log + "`n" + $pair.login_log)
		if ($refusal -notmatch 'destructive') { Fail "the live upgrade was refused, and not as destructive: $refusal" }
		Write-Output "      an ordinary boot refuses (destructive): $($refusal.Substring(0, [math]::Min(140, $refusal.Length)))"
		$pair = Invoke-VerifyServerPair -Directory $testDir -WorldExe $worldExe -LoginExe $loginExe -RunSeconds 2 `
			-WorldArguments @('--allow-destructive-schema') -LoginArguments @('--allow-destructive-schema')
		if ($pair.timed_out) { Fail 'the opt-in upgrade pair did not exit within the timeout (stopped)' }
		Assert-Served ([pscustomobject]@{ timed_out = $false; exit = $pair.world_exit; log = $pair.world_log }) $worldListening 'world server, live upgrade, DEV opt-in'
		Assert-Served ([pscustomobject]@{ timed_out = $false; exit = $pair.login_exit; log = $pair.login_log }) $loginListening 'login server, live upgrade, DEV opt-in'
		Write-Output '      the DEV opt-in upgrades them: the live boot needs --allow-destructive-schema'
	}
	foreach ($kind in $builtKinds) {
		$recorded = @(Get-VerifyAppliedDataMigrations -Schema $upgrade.$kind -Connection $connection)
		$missing = @($dataIdsFor[$kind] | Where-Object { $recorded -notcontains $_ })
		if ($missing.Count -gt 0) { Fail "$($upgrade.$kind) did not apply $($missing -join ', ')" }
		Write-Output ("      {0,-9} upgraded: {1} data migration(s) recorded, none pending" -f $kind, $recorded.Count)
	}
	Write-WorldJson $names

	# -----------------------------------------------------------------------------------------------
	$total = $legacyCountFor['player'] + $legacyCountFor['world'] + $legacyCountFor['gamedata']
	Write-Output ''
	Write-Output ("PASS: all four schemas built from the model ({0} frozen chain files linted), stamped, data migrations applied, reboot a no-op, {1} cross-schema keys enforced (orphans refused, cascade works), destructive drift refused then copied and applied under the DEV opt-in, edited migration refused, deleted migration refused, duplicate prefixes refused, names outside the admitted set refused before connecting, the live schemas' copies upgraded by this build" -f $total, $crossSchemaKeys.Count)
	$exitCode = 0
}
catch {
	if ($_.Exception.Message -eq $finishedEarly) {
		$exitCode = 0
	}
	else {
		Write-Output "FAIL: $($_.Exception.Message)"
	}
}
finally {
	Stop-VerifyServers
	if ($null -ne $names) {
		try {
			# the __pd_ copies too: anything under this run's player prefix that the steps left behind
			$left = @(Invoke-HbMysql -Connection $connection -Query "SHOW DATABASES LIKE '$($names.player -replace '_', '\_')\_\_pd\_%'")
			Remove-VerifySchemas -Names (@($names.logistics, $names.gamedata, $names.player, $names.world) + $left) -Connection $connection | ForEach-Object { Write-Output "      $_" }
			if ($null -ne $upgrade) {
				# step 10's copies and any __pd_ copy a DEV opt-in boot made of them
				$upgradeLeft = @()
				foreach ($kind in @('logistics', 'gamedata', 'player', 'world')) {
					$upgradeLeft += @(Invoke-HbMysql -Connection $connection -Query "SHOW DATABASES LIKE '$($upgrade.$kind -replace '_', '\_')\_\_pd\_%'")
					if (Test-VerifySchemaExists $upgrade.$kind $connection) {
						$upgradeLeft += $upgrade.$kind
					}
				}
				if ($upgradeLeft.Count -gt 0) {
					Remove-VerifySchemas -Names $upgradeLeft -Connection $connection | ForEach-Object { Write-Output "      $_" }
				}
			}
		}
		catch {
			Write-Output "FAIL: could not drop this run's schemas: $($_.Exception.Message)"
			$exitCode = 1
		}
	}
}
exit $exitCode
