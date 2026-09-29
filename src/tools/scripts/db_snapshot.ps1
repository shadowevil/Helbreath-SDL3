# db_snapshot.ps1 - MySQL schema snapshots, the companion to backup.ps1 (which is file-only; plan
# .claude/design/plans/mysql_transition.md sect. 5.6). For hand work: take one before touching a
# schema, restore it to roll back.
#
#   db_snapshot.ps1 save    -Label <name> -Schemas <schema...>
#   db_snapshot.ps1 list
#   db_snapshot.ps1 restore -Set <set-name> -Schema <target> [-From <dumped schema>] [-Force]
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
# RESTORE refuses a hb_prod_* target outright, and an existing target that holds tables unless
# -Force (the dump's DROP TABLE IF EXISTS replaces the tables it holds; tables it does not hold are
# left). An hb_verify_ target's session runs sql_log_bin = 0.

param(
	[Parameter(Mandatory)][ValidateSet('save', 'restore', 'list', 'selftest')]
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
$prodPattern = '^hb_prod_'
# All lower case: the server lowercases names (lower_case_table_names = 1) and the facade admits [a-z0-9_].
$schemaPattern = '^[a-z0-9_]+$'

function Assert-SchemaName([string]$name) {
	if ($name -cnotmatch $schemaPattern) {
		throw "refusing schema name '$name'"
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
	if ($schema -match $prodPattern) {
		throw "refusing to restore into '$schema': a hb_prod_* schema is never restored by this tool"
	}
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
	$noBinlog = $schema.StartsWith('hb_verify_')
	# @()[0]: a one-line result comes back as a bare string, and "0"[0] is the character '0'.
	$tables = [int]@(Invoke-HbMysql -Connection $connection -NoBinlog:$noBinlog -Query (
			"SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA = '$schema'"))[0]
	if ($tables -gt 0 -and -not $force) {
		throw "refusing to restore into '$schema': it holds $tables table(s) - pass -Force to replace them"
	}
	Invoke-HbMysql -Connection $connection -NoBinlog:$noBinlog -Query (
		"CREATE DATABASE IF NOT EXISTS ``$schema`` CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_bin") | Out-Null
	Invoke-HbMysql -Connection $connection -Schema $schema -NoBinlog:$noBinlog -InputFile $dump.FullName | Out-Null
	Write-Output "restored $($dump.BaseName) from set $set into $schema"
}

function Invoke-SnapshotSelfTest([hashtable]$connection) {
	$failures = 0
	$names = New-VerifySchemaNames -Script snaptest
	$source = $names.world
	$copy = $names.player
	$setName = $null
	try {
		Invoke-HbMysql -Connection $connection -NoBinlog -Query "CREATE DATABASE ``$source`` CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_bin" | Out-Null
		Invoke-HbMysql -Connection $connection -Schema $source -Query (@(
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

		Invoke-HbMysql -Connection $connection -Schema $source -Query 'DELETE FROM child WHERE id = 2' | Out-Null
		Restore-Snapshot -set $setName -schema $source -from $source -force $true -connection $connection | Out-Null
		$again = Invoke-HbMysql -Connection $connection -Schema $source -Query $probe
		if ("$again" -eq "$before") {
			Write-Output '  pass  -Force restore over the drifted source puts it back'
		}
		else {
			Write-Output "  FAIL  -Force restore left '$again', expected '$before'"
			$failures++
		}
	}
	finally {
		$left = @(Get-VerifySchemas -Connection $connection | Where-Object { @($source, $copy) -contains $_ })
		if ($left.Count -gt 0) {
			Remove-VerifySchemas -Names $left -Connection $connection | ForEach-Object { Write-Output "  $_" }
		}
		if ($setName) {
			& (Join-Path $PSScriptRoot 'backup.ps1') purge -Set $setName | ForEach-Object { Write-Output "  $_" }
		}
	}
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
	'restore' {
		Restore-Snapshot -set $Set -schema $Schema -from $From -force $Force.IsPresent -connection (Get-HbDbConnection -Config $DbConfig)
	}
	'selftest' {
		Invoke-SnapshotSelfTest -connection (Get-HbDbConnection -Config $DbConfig)
	}
}
