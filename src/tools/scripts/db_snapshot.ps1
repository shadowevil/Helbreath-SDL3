# db_snapshot.ps1 - MySQL schema snapshots, the companion to backup.ps1 (which is file-only; plan
# .claude/design/plans/mysql_transition.md sect. 5.6). For hand work: take one before touching a
# schema, restore it to roll back.
#
#   db_snapshot.ps1 save    -Label <name> -Schemas <schema...>
#   db_snapshot.ps1 list
#   db_snapshot.ps1 restore -Set <set-name> -Schema <target> [-From <dumped schema>] [-Force]
#   db_snapshot.ps1 orphans -Schema <schema>
#   db_snapshot.ps1 selftest
#   (every action takes -DbConfig <json> for the "database" block; default bin\server\worldserver.json)
#
# A set is <repo>\.claude\.backups\<yyyyMMdd-HHmmss>-<label>\ - the same naming and folder as
# backup.ps1, so `backup.ps1 list` shows it and `backup.ps1 purge -Set <name>` removes it (and the
# 48-hour purge rule covers it). Each schema is dumped to mysql\<schema>.sql by
#   mysqldump --single-transaction --routines --triggers --set-gtid-purged=OFF
# (one consistent InnoDB snapshot per schema, no CREATE DATABASE / USE, so it restores under any
# name). manifest.txt lines are "MYSQL|<schema>|mysql\<schema>.sql"; backup.ps1 restore ignores
# them, since a schema is restored here, never as a file.
#
# RESTORE is for a local DEV server only (HB-0141). The schema names are the same in every channel
# (hb_world, hb_player, hb_gamedata), so a name cannot tell DEV from PROD; the server and each schema's
# database_environment stamp do. A restore is refused - and -Force does not override it - when:
#   * the connection's host is not loopback (a remote server may be TEST or PROD);
#   * the target's stamp, or the dump's own stamp, names a channel other than DEV;
#   * the target holds tables but no stamp (an hb_verify_ scratch target is exempt from this one);
#   * the target is a retired hb_prod_* name.
# Beyond that it refuses an existing target that holds tables unless -Force (the dump's DROP TABLE IF
# EXISTS replaces the tables it holds; tables it does not hold are left). An hb_verify_ target's
# session runs sql_log_bin = 0.
#
# AFTER a restore the foreign keys are checked for orphan rows (HB-0142): the dump replays
# FOREIGN_KEY_CHECKS = 0, so a restored set can hold a row whose parent is gone (a player dump restored
# over a world that lost an item). Every key that starts or ends in the restored schema is read from
# information_schema and each child row is looked up in its parent - the same enumeration
# db_migrate_verify.ps1 uses for X1-X13, none hardcoded. Orphans make the restore fail (it has already
# been applied); a parent table that does not exist is reported, not failed. `orphans` runs the same
# read-only check on any schema.

param(
	[Parameter(Mandatory)][ValidateSet('save', 'restore', 'list', 'orphans', 'selftest')]
	[string]$Action,
	[string]$Label,
	[string[]]$Schemas = @(),
	[string]$Set,
	[string]$Schema,
	[string]$From,
	[switch]$Force,
	[string]$DbConfig
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'db_schemas.ps1')

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$backupRoot = Join-Path $repoRoot '.claude\.backups'
$dumpFolder = 'mysql'
# A restore only ever targets this channel; the stamp table and the pattern for a dump's stamp rows
# are Schemata's database_environment (id, channel, created_at).
$allowedChannel = 'DEV'
$stampTable = 'database_environment'
$stampTuplePattern = "\(\d+,'([^']*)',-?\d+\)"
# Hosts a DEV server can be reached on; any other host may be TEST or PROD.
$loopbackHosts = @('127.0.0.1', 'localhost', '::1')
# The retired per-channel name, kept refused in case an old dump or habit names one.
$legacyProdPattern = '^hb_prod_'
# All lower case: the server lowercases names (lower_case_table_names = 1) and the facade admits [a-z0-9_].
$schemaPattern = '^[a-z0-9_]+$'

function Assert-SchemaName([string]$name) {
	if ($name -cnotmatch $schemaPattern) {
		throw "refusing schema name '$name'"
	}
}

# The channels named by the stamp rows in a dump (an empty list when the dump holds no stamp table).
function Get-DumpChannels([string]$path) {
	$channels = @()
	$insert = "INSERT INTO ``$stampTable`` VALUES"
	foreach ($line in [System.IO.File]::ReadLines($path)) {
		if ($line.StartsWith($insert)) {
			foreach ($match in [regex]::Matches($line, $stampTuplePattern)) {
				$channels += $match.Groups[1].Value
			}
		}
	}
	return $channels
}

# The channels stamped in a schema (an empty list when it has no stamp table, or does not exist).
function Get-SchemaStamps([string]$schema, [hashtable]$connection) {
	$has = [int]@(Invoke-HbMysql -Connection $connection -Query (
			"SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA = '$schema' AND TABLE_NAME = '$stampTable'"))[0]
	if ($has -eq 0) {
		return @()
	}
	return @(Invoke-HbMysql -Connection $connection -Schema $schema -Query "SELECT channel FROM $stampTable ORDER BY id")
}

# Why a restore into $schema must not run, or $null. Pure: no server. -Force never overrides this.
function Get-RestoreRefusal([string]$schema, [string]$serverHost, [int]$tables, [string[]]$stamps, [string[]]$dumpChannels) {
	if ($schema -match $legacyProdPattern) {
		return 'a hb_prod_* schema is never restored by this tool'
	}
	if ($loopbackHosts -notcontains $serverHost.ToLowerInvariant()) {
		return "the server is '$serverHost', not a local DEV server - a remote server may be TEST or PROD"
	}
	foreach ($channel in $dumpChannels) {
		if ($channel -cne $allowedChannel) {
			return "the dump is stamped for the '$channel' channel, this tool restores $allowedChannel only"
		}
	}
	foreach ($channel in $stamps) {
		if ($channel -cne $allowedChannel) {
			return "the schema is stamped for the '$channel' channel, this tool restores $allowedChannel only"
		}
	}
	if ($tables -gt 0 -and @($stamps).Count -eq 0 -and $schema -cnotmatch $script:verify_name_pattern) {
		return "it holds $tables table(s) but no $stampTable stamp, so its channel is unknown"
	}
	return $null
}

function Format-Identifier([string]$name) {
	return '`' + $name.Replace('`', '``') + '`'
}

# Every foreign key that starts or ends in $schema, each with the number of child rows whose parent is
# missing (-1 when the parent table does not exist). Read-only. A row with a NULL key column is not
# checked, as the server does not.
function Get-OrphanRows([string]$schema, [hashtable]$connection) {
	$keys = @(Invoke-HbMysql -Connection $connection -Query (
			"SELECT k.TABLE_SCHEMA, k.TABLE_NAME, GROUP_CONCAT(k.COLUMN_NAME ORDER BY k.ORDINAL_POSITION), k.REFERENCED_TABLE_SCHEMA, " +
			"k.REFERENCED_TABLE_NAME, GROUP_CONCAT(k.REFERENCED_COLUMN_NAME ORDER BY k.ORDINAL_POSITION) " +
			"FROM information_schema.KEY_COLUMN_USAGE k WHERE k.REFERENCED_TABLE_SCHEMA IS NOT NULL " +
			"AND (k.TABLE_SCHEMA = '$schema' OR k.REFERENCED_TABLE_SCHEMA = '$schema') " +
			"GROUP BY k.TABLE_SCHEMA, k.TABLE_NAME, k.CONSTRAINT_NAME, k.REFERENCED_TABLE_SCHEMA, k.REFERENCED_TABLE_NAME " +
			"ORDER BY 1, 2, 4, 5"))
	if ($keys.Count -eq 0) {
		return @()
	}
	$parents = @($keys | ForEach-Object { ($_ -split "`t")[3] } | Sort-Object -Unique)
	$existing = @(Invoke-HbMysql -Connection $connection -Query (
			"SELECT CONCAT(TABLE_SCHEMA, '.', TABLE_NAME) FROM information_schema.TABLES WHERE TABLE_SCHEMA IN ('" + ($parents -join "', '") + "')"))
	$results = @()
	$selects = @()
	foreach ($key in $keys) {
		$childSchema, $childTable, $childColumns, $parentSchema, $parentTable, $parentColumns = $key -split "`t"
		$childList = @($childColumns -split ',')
		$parentList = @($parentColumns -split ',')
		$label = "$childSchema.$childTable($childColumns) -> $parentSchema.$parentTable($parentColumns)"
		if ($existing -notcontains "$parentSchema.$parentTable") {
			$results += [pscustomobject]@{ foreign_key = $label; orphans = -1 }
			continue
		}
		$present = (0..($childList.Count - 1) | ForEach-Object { 'c.{0} IS NOT NULL' -f (Format-Identifier $childList[$_]) }) -join ' AND '
		$joined = (0..($childList.Count - 1) | ForEach-Object { 'p.{0} = c.{1}' -f (Format-Identifier $parentList[$_]), (Format-Identifier $childList[$_]) }) -join ' AND '
		$selects += ("SELECT (SELECT COUNT(*) FROM {0}.{1} c WHERE {2} AND NOT EXISTS (SELECT 1 FROM {3}.{4} p WHERE {5})) AS n, '{6}' AS label" -f
			(Format-Identifier $childSchema), (Format-Identifier $childTable), $present,
			(Format-Identifier $parentSchema), (Format-Identifier $parentTable), $joined, $label.Replace("'", "''"))
	}
	if ($selects.Count -gt 0) {
		# One mysql session for every key; each row carries its own label, so the order does not matter.
		foreach ($line in @(Invoke-HbMysql -Connection $connection -Query ($selects -join ' UNION ALL '))) {
			$count, $label = $line -split "`t", 2
			$results += [pscustomobject]@{ foreign_key = $label; orphans = [int]$count }
		}
	}
	return $results
}

# Checks $schema's keys, prints the result, and throws when a row has no parent.
function Assert-NoOrphans([string]$schema, [hashtable]$connection) {
	$results = @(Get-OrphanRows -schema $schema -connection $connection)
	$orphaned = @($results | Where-Object { $_.orphans -gt 0 })
	$unchecked = @($results | Where-Object { $_.orphans -lt 0 })
	Write-Output ("orphan check on {0}: {1} foreign key(s) read, {2} checked, {3} orphaned, {4} not checkable" -f
		$schema, $results.Count, ($results.Count - $unchecked.Count), $orphaned.Count, $unchecked.Count)
	foreach ($result in $unchecked) {
		Write-Output "  not checked (the parent table does not exist): $($result.foreign_key)"
	}
	foreach ($result in $orphaned) {
		Write-Output "  ORPHANS: $($result.orphans) row(s) with no parent: $($result.foreign_key)"
	}
	if ($orphaned.Count -gt 0) {
		throw "orphan check on '$schema': $($orphaned.Count) foreign key(s) hold rows whose parent is missing (a restore, if one ran, has already been applied)"
	}
}

function Save-Snapshot([string]$label, [string[]]$schemas, [hashtable]$connection) {
	if (-not $label) {
		throw 'save requires -Label'
	}
	if ($label -notmatch '^[A-Za-z0-9_.-]+$') {
		throw "label '$label' must be letters, digits, '_', '-' or '.'"
	}
	if ($schemas.Count -eq 0) {
		throw 'save requires -Schemas'
	}
	foreach ($name in $schemas) {
		Assert-SchemaName $name
	}
	$setName = '{0}-{1}' -f (Get-Date -Format 'yyyyMMdd-HHmmss'), $label
	$setDir = Join-Path $backupRoot $setName
	$dumpDir = Join-Path $setDir $dumpFolder
	New-Item -ItemType Directory -Force $dumpDir | Out-Null
	$manifest = @()
	foreach ($name in $schemas) {
		$target = Join-Path $dumpDir "$name.sql"
		Invoke-HbMysqlProcess -Tool 'mysqldump.exe' -Connection $connection -Arguments @(
			'--default-character-set=utf8mb4', '--single-transaction', '--routines', '--triggers',
			'--set-gtid-purged=OFF', "--result-file=$target", $name) | Out-Null
		$manifest += "MYSQL|$name|$dumpFolder\$name.sql"
		Write-Output ('  {0} -> {1} ({2} bytes)' -f $name, "$dumpFolder\$name.sql", (Get-Item -LiteralPath $target).Length)
	}
	$manifest | Out-File (Join-Path $setDir 'manifest.txt') -Encoding utf8
	Write-Output "saved set: $setName ($($schemas.Count) schema(s))"
	return
}

function Get-SnapshotSets {
	if (-not (Test-Path -LiteralPath $backupRoot)) {
		return @()
	}
	return @(Get-ChildItem -LiteralPath $backupRoot -Directory | Where-Object {
			Test-Path -LiteralPath (Join-Path $_.FullName $dumpFolder)
		} | Sort-Object Name)
}

function Show-Snapshots {
	$sets = Get-SnapshotSets
	if ($sets.Count -eq 0) {
		Write-Output '(no schema snapshot sets)'
		return
	}
	foreach ($dir in $sets) {
		$dumps = @(Get-ChildItem -LiteralPath (Join-Path $dir.FullName $dumpFolder) -Filter '*.sql' | Sort-Object Name |
				ForEach-Object { '{0} ({1} bytes)' -f $_.BaseName, $_.Length })
		Write-Output ('{0}  {1}' -f $dir.Name, ($dumps -join ', '))
	}
}

function Restore-Snapshot([string]$set, [string]$schema, [string]$from, [bool]$force, [hashtable]$connection) {
	if (-not $set) {
		throw 'restore requires -Set'
	}
	if (-not $schema) {
		throw 'restore requires -Schema (the schema to restore into)'
	}
	Assert-SchemaName $schema
	$dumpDir = Join-Path (Join-Path $backupRoot $set) $dumpFolder
	if (-not (Test-Path -LiteralPath $dumpDir)) {
		throw "no schema snapshot set: $set"
	}
	$dumps = @(Get-ChildItem -LiteralPath $dumpDir -Filter '*.sql')
	$dump = $null
	if ($from) {
		Assert-SchemaName $from
		$dump = $dumps | Where-Object { $_.BaseName -eq $from }
	}
	elseif ($dumps | Where-Object { $_.BaseName -eq $schema }) {
		$dump = $dumps | Where-Object { $_.BaseName -eq $schema }
	}
	elseif ($dumps.Count -eq 1) {
		$dump = $dumps[0]
	}
	if ($null -eq $dump) {
		throw ("set {0} holds {1} - name the one to restore with -From" -f $set, (($dumps | ForEach-Object { $_.BaseName }) -join ', '))
	}
	# The rules that need no server first, so a remote or PROD-stamped restore never even connects.
	$dumpChannels = @(Get-DumpChannels $dump.FullName)
	$refusal = Get-RestoreRefusal -schema $schema -serverHost $connection.host -tables 0 -stamps @() -dumpChannels $dumpChannels
	if ($null -ne $refusal) {
		throw "refusing to restore into '$schema': $refusal"
	}
	$noBinlog = $schema.StartsWith('hb_verify_')
	# @()[0]: a one-line result comes back as a bare string, and "0"[0] is the character '0'.
	$tables = [int]@(Invoke-HbMysql -Connection $connection -NoBinlog:$noBinlog -Query (
			"SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA = '$schema'"))[0]
	$stamps = @(Get-SchemaStamps $schema $connection)
	$refusal = Get-RestoreRefusal -schema $schema -serverHost $connection.host -tables $tables -stamps $stamps -dumpChannels $dumpChannels
	if ($null -ne $refusal) {
		throw "refusing to restore into '$schema': $refusal"
	}
	if ($tables -gt 0 -and -not $force) {
		throw "refusing to restore into '$schema': it holds $tables table(s) - pass -Force to replace them"
	}
	Invoke-HbMysql -Connection $connection -AllowWrite -NoBinlog:$noBinlog -Query (
		"CREATE DATABASE IF NOT EXISTS ``$schema`` CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_bin") | Out-Null
	Invoke-HbMysql -Connection $connection -AllowWrite -Schema $schema -NoBinlog:$noBinlog -InputFile $dump.FullName | Out-Null
	Write-Output "restored $($dump.BaseName) from set $set into $schema"
	Assert-NoOrphans -schema $schema -connection $connection
}

function Invoke-SnapshotSelfTest([hashtable]$connection) {
	$failures = 0
	$script:snapshot_test_failures = 0
	function Check([bool]$condition, [string]$what) {
		if ($condition) {
			Write-Output "  pass  $what"
		}
		else {
			Write-Output "  FAIL  $what"
			$script:snapshot_test_failures++
		}
	}
	$names = New-VerifySchemaNames -Script snaptest
	$source = $names.world
	$copy = $names.player
	$stamped = $names.gamedata
	$orphan_names = New-VerifySchemaNames -Script snaporph
	$scratch = @($source, $copy, $stamped, $orphan_names.world, $orphan_names.player)
	$setName = $null
	$extraSets = @()
	try {
		Invoke-HbMysql -Connection $connection -AllowWrite -NoBinlog -Query "CREATE DATABASE ``$source`` CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_bin" | Out-Null
		Invoke-HbMysql -Connection $connection -AllowWrite -Schema $source -Query (@(
				"CREATE TABLE parent (id BIGINT PRIMARY KEY, name VARCHAR(16) NOT NULL) COLLATE utf8mb4_0900_bin",
				"CREATE TABLE child (id BIGINT PRIMARY KEY, parent_id BIGINT NOT NULL, ratio DOUBLE NOT NULL, KEY ix (parent_id), CONSTRAINT fk_child_parent FOREIGN KEY (parent_id) REFERENCES parent (id) ON DELETE CASCADE) COLLATE utf8mb4_0900_bin",
				"CREATE TRIGGER trg_parent_lower BEFORE INSERT ON parent FOR EACH ROW SET NEW.name = LOWER(NEW.name)",
				"CREATE FUNCTION answer() RETURNS INT DETERMINISTIC RETURN 42",
				"INSERT INTO parent VALUES (1, 'CAF$([char]0xC9)'), (2, 'Two')",
				"INSERT INTO child VALUES (1, 1, 0.1), (2, 2, 1e-05)") -join ";`n") | Out-Null

		$saved = Save-Snapshot -label 'snaptest' -schemas @($source) -connection $connection
		$saved | ForEach-Object { Write-Output "  $_" }
		$setName = (($saved | Where-Object { $_ -like 'saved set:*' }) -replace '^saved set: (\S+).*$', '$1')

		$refused = $false
		try {
			Restore-Snapshot -set $setName -schema 'hb_prod_world' -from $source -force $true -connection $connection
		}
		catch {
			$refused = $true
		}
		if ($refused) {
			Write-Output '  pass  restore into hb_prod_world is refused'
		}
		else {
			Write-Output '  FAIL  restore into hb_prod_world was not refused'
			$failures++
		}

		$refused = $false
		try {
			Restore-Snapshot -set $setName -schema $source -from $source -force $false -connection $connection
		}
		catch {
			$refused = $true
		}
		if ($refused) {
			Write-Output '  pass  restore over a non-empty schema needs -Force'
		}
		else {
			Write-Output '  FAIL  restore over a non-empty schema went ahead without -Force'
			$failures++
		}

		Restore-Snapshot -set $setName -schema $copy -from $source -force $false -connection $connection | ForEach-Object { Write-Output "  $_" }
		$probe = "SELECT (SELECT GROUP_CONCAT(HEX(name) ORDER BY id) FROM parent), (SELECT GROUP_CONCAT(ratio ORDER BY id) FROM child), answer(), (SELECT COUNT(*) FROM information_schema.TRIGGERS WHERE TRIGGER_SCHEMA = DATABASE()), (SELECT COUNT(*) FROM information_schema.REFERENTIAL_CONSTRAINTS WHERE CONSTRAINT_SCHEMA = DATABASE())"
		$before = Invoke-HbMysql -Connection $connection -Schema $source -Query $probe
		$after = Invoke-HbMysql -Connection $connection -Schema $copy -Query $probe
		if (("$before" -eq "$after") -and ("$after" -like '*42*1*1')) {
			Write-Output "  pass  restored copy matches: rows, DOUBLEs, routine, trigger, foreign key ($after)"
		}
		else {
			Write-Output "  FAIL  restored copy differs: source '$before' copy '$after'"
			$failures++
		}

		Invoke-HbMysql -Connection $connection -AllowWrite -Schema $source -Query 'DELETE FROM child WHERE id = 2' | Out-Null
		Restore-Snapshot -set $setName -schema $source -from $source -force $true -connection $connection | Out-Null
		$again = Invoke-HbMysql -Connection $connection -Schema $source -Query $probe
		if ("$again" -eq "$before") {
			Write-Output '  pass  -Force restore over the drifted source puts it back'
		}
		else {
			Write-Output "  FAIL  -Force restore left '$again', expected '$before'"
			$failures++
		}

		# HB-0141: the channel guard. The rules first, as pure cases (no server, no PROD to touch) ...
		$verify_shaped = $names.world
		$cases = @(
			@('live schema on the local DEV server, stamped DEV', 'hb_world', '127.0.0.1', 10, @('DEV'), @('DEV'), $false),
			@('an empty, unstamped target', 'hb_world', '127.0.0.1', 0, @(), @('DEV'), $false),
			@('localhost is a DEV host', 'hb_world', 'localhost', 10, @('DEV'), @(), $false),
			@('::1 is a DEV host', 'hb_world', '::1', 10, @('DEV'), @(), $false),
			@('a scratch hb_verify_ target with tables and no stamp', $verify_shaped, '127.0.0.1', 3, @(), @(), $false),
			@('a dump with no stamp table', 'hb_world', '127.0.0.1', 10, @('DEV'), @(), $false),
			@('a remote host', 'hb_world', 'db.example.com', 10, @('DEV'), @('DEV'), $true),
			@('a remote IP', 'hb_world', '10.0.0.5', 0, @(), @(), $true),
			@('a target stamped PROD', 'hb_world', '127.0.0.1', 10, @('PROD'), @('DEV'), $true),
			@('a target stamped TEST', 'hb_world', '127.0.0.1', 10, @('TEST'), @('DEV'), $true),
			@('a target with a DEV and a PROD stamp row', 'hb_world', '127.0.0.1', 10, @('DEV', 'PROD'), @(), $true),
			@('a lower-case channel is not DEV', 'hb_world', '127.0.0.1', 10, @('dev'), @(), $true),
			@('a dump stamped PROD into a DEV schema', 'hb_world', '127.0.0.1', 10, @('DEV'), @('PROD'), $true),
			@('a dump stamped PROD into an empty target', 'hb_world', '127.0.0.1', 0, @(), @('PROD'), $true),
			@('a live schema holding tables but no stamp', 'hb_player', '127.0.0.1', 4, @(), @('DEV'), $true),
			@('a scratch target stamped PROD', $verify_shaped, '127.0.0.1', 3, @('PROD'), @(), $true),
			@('the retired hb_prod_world name', 'hb_prod_world', '127.0.0.1', 0, @(), @('DEV'), $true))
		foreach ($case in $cases) {
			$what, $case_schema, $case_host, $case_tables, $case_stamps, $case_dump, $expect_refused = $case
			$reason = Get-RestoreRefusal -schema $case_schema -serverHost $case_host -tables $case_tables -stamps $case_stamps -dumpChannels $case_dump
			$verdict = 'allowed'
			if ($expect_refused) {
				$verdict = 'refused'
			}
			Check (($null -ne $reason) -eq $expect_refused) "guard: $what -> $verdict"
		}

		# ... then against the server: a scratch schema stamped PROD refuses a -Force restore and keeps its
		# tables, and a dump taken from it is refused as a source.
		Invoke-HbMysql -Connection $connection -AllowWrite -NoBinlog -Query "CREATE DATABASE ``$stamped`` CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_bin" | Out-Null
		Invoke-HbMysql -Connection $connection -AllowWrite -Schema $stamped -Query (@(
				"CREATE TABLE database_environment (id BIGINT PRIMARY KEY, channel VARCHAR(16) NOT NULL, created_at BIGINT NOT NULL) COLLATE utf8mb4_0900_bin",
				"INSERT INTO database_environment VALUES (1, 'PROD', 1)",
				"CREATE TABLE keepme (id BIGINT PRIMARY KEY) COLLATE utf8mb4_0900_bin",
				"INSERT INTO keepme VALUES (7)") -join ";`n") | Out-Null
		Check ((@(Get-SchemaStamps $stamped $connection) -join ',') -eq 'PROD') 'Get-SchemaStamps reads the PROD stamp of the scratch schema'
		$message = ''
		try {
			Restore-Snapshot -set $setName -schema $stamped -from $source -force $true -connection $connection | Out-Null
		}
		catch {
			$message = $_.Exception.Message
		}
		$kept = @(Invoke-HbMysql -Connection $connection -Schema $stamped -Query 'SELECT (SELECT COUNT(*) FROM keepme), (SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA = DATABASE())')[0]
		Check (($message -match "stamped for the 'PROD' channel") -and $kept -eq "1`t2") "a -Force restore into a schema stamped PROD is refused and leaves it alone ($kept)"

		$saved = Save-Snapshot -label 'snapprod' -schemas @($stamped) -connection $connection
		$prodSet = (($saved | Where-Object { $_ -like 'saved set:*' }) -replace '^saved set: (\S+).*$', '$1')
		$extraSets += $prodSet
		$dumpPath = Join-Path (Join-Path (Join-Path $backupRoot $prodSet) $dumpFolder) "$stamped.sql"
		Check ((@(Get-DumpChannels $dumpPath) -join ',') -eq 'PROD') 'Get-DumpChannels reads the PROD stamp out of a real mysqldump file'
		$sourceDump = Join-Path (Join-Path (Join-Path $backupRoot $setName) $dumpFolder) "$source.sql"
		Check (@(Get-DumpChannels $sourceDump).Count -eq 0) 'Get-DumpChannels finds nothing in a dump without a stamp table'
		$message = ''
		try {
			Restore-Snapshot -set $prodSet -schema $orphan_names.world -from $stamped -force $false -connection $connection | Out-Null
		}
		catch {
			$message = $_.Exception.Message
		}
		$created = @(Invoke-HbMysql -Connection $connection -Query "SELECT COUNT(*) FROM information_schema.SCHEMATA WHERE SCHEMA_NAME = '$($orphan_names.world)'")[0]
		Check (($message -match "dump is stamped for the 'PROD' channel") -and $created -eq '0') 'a dump stamped PROD is refused into a fresh target before anything is created'

		# HB-0142: the orphan check. A parent schema and a child schema with real cross-schema keys (one
		# composite), rows a server would have refused inserted with the checks off, as a restore does.
		$parent = $orphan_names.world
		$child = $orphan_names.player
		Invoke-HbMysql -Connection $connection -AllowWrite -NoBinlog -Query "CREATE DATABASE ``$parent`` CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_bin" | Out-Null
		Invoke-HbMysql -Connection $connection -AllowWrite -NoBinlog -Query "CREATE DATABASE ``$child`` CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_bin" | Out-Null
		Invoke-HbMysql -Connection $connection -AllowWrite -Schema $parent -Query (@(
				"CREATE TABLE owner (id BIGINT PRIMARY KEY, sub BIGINT NOT NULL, UNIQUE KEY ux (id, sub)) COLLATE utf8mb4_0900_bin",
				"INSERT INTO owner VALUES (1, 10), (2, 20)") -join ";`n") | Out-Null
		Invoke-HbMysql -Connection $connection -AllowWrite -Schema $child -Query (@(
				"SET FOREIGN_KEY_CHECKS = 0",
				"CREATE TABLE pair (id BIGINT PRIMARY KEY, a BIGINT NULL, b BIGINT NULL, KEY ix (a, b), CONSTRAINT fk_pair FOREIGN KEY (a, b) REFERENCES ``$parent``.owner (id, sub)) COLLATE utf8mb4_0900_bin",
				"CREATE TABLE single (id BIGINT PRIMARY KEY, owner_id BIGINT NOT NULL, KEY ix (owner_id), CONSTRAINT fk_single FOREIGN KEY (owner_id) REFERENCES ``$parent``.owner (id)) COLLATE utf8mb4_0900_bin",
				"CREATE TABLE lost (id BIGINT PRIMARY KEY, gone_id BIGINT NOT NULL, KEY ix (gone_id), CONSTRAINT fk_lost FOREIGN KEY (gone_id) REFERENCES ``$parent``.gone (id)) COLLATE utf8mb4_0900_bin",
				"INSERT INTO pair VALUES (1, 1, 10), (2, 2, 20), (3, NULL, NULL), (4, 1, 99), (5, NULL, 10)",
				"INSERT INTO single VALUES (1, 1), (2, 77)",
				"INSERT INTO lost VALUES (1, 5)") -join ";`n") | Out-Null
		$pair_key = "$child.pair(a,b) -> $parent.owner(id,sub)"
		$single_key = "$child.single(owner_id) -> $parent.owner(id)"
		$lost_key = "$child.lost(gone_id) -> $parent.gone(id)"
		foreach ($side in @($child, $parent)) {
			$found = @{}
			foreach ($result in @(Get-OrphanRows -schema $side -connection $connection)) {
				$found[$result.foreign_key] = $result.orphans
			}
			$from = 'parent'
			if ($side -eq $child) {
				$from = 'child'
			}
			Check ($found.Count -eq 3 -and $found[$pair_key] -eq 1 -and $found[$single_key] -eq 1 -and $found[$lost_key] -eq -1) "orphan check from the $from side: composite key 1 orphan (NULL parts unchecked), single key 1 orphan, missing parent table not checkable"
		}
		$thrown = ''
		$report = @()
		try {
			# Piped, so the lines printed before the throw are kept.
			Assert-NoOrphans -schema $child -connection $connection | ForEach-Object { $report += $_ }
		}
		catch {
			$thrown = $_.Exception.Message
		}
		Check (($thrown -match '2 foreign key') -and ($report -join '|') -match 'ORPHANS: 1 row') 'Assert-NoOrphans reports the orphans and throws'
		Invoke-HbMysql -Connection $connection -AllowWrite -Schema $child -Query 'DELETE FROM pair WHERE id = 4; DELETE FROM single WHERE id = 2' | Out-Null
		$thrown = ''
		$report = @()
		try {
			$report = @(Assert-NoOrphans -schema $child -connection $connection)
		}
		catch {
			$thrown = $_.Exception.Message
		}
		Check (($thrown -eq '') -and ($report -join '|') -match '0 orphaned, 1 not checkable') 'with the orphan rows gone the check passes (the missing parent table is reported, not failed)'
	}
	finally {
		$left = @(Get-VerifySchemas -Connection $connection | Where-Object { $scratch -contains $_ })
		if ($left.Count -gt 0) {
			Remove-VerifySchemas -Names $left -Connection $connection | ForEach-Object { Write-Output "  $_" }
		}
		foreach ($set in (@($setName) + $extraSets)) {
			if ($set) {
				& (Join-Path $PSScriptRoot 'backup.ps1') purge -Set $set | ForEach-Object { Write-Output "  $_" }
			}
		}
	}
	$failures += $script:snapshot_test_failures
	if ($failures -gt 0) {
		throw "db_snapshot self-test: $failures failure(s)"
	}
	Write-Output 'db_snapshot self-test: all passed'
}

switch ($Action) {
	'save' {
		Save-Snapshot -label $Label -schemas $Schemas -connection (Get-HbDbConnection -Config $DbConfig)
	}
	'list' {
		Show-Snapshots
	}
	'orphans' {
		if (-not $Schema) {
			throw 'orphans requires -Schema'
		}
		Assert-SchemaName $Schema
		Assert-NoOrphans -schema $Schema -connection (Get-HbDbConnection -Config $DbConfig)
	}
	'restore' {
		Restore-Snapshot -set $Set -schema $Schema -from $From -force $Force.IsPresent -connection (Get-HbDbConnection -Config $DbConfig)
	}
	'selftest' {
		Invoke-SnapshotSelfTest -connection (Get-HbDbConnection -Config $DbConfig)
	}
}
