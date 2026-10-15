# bake_snapshot.ps1 - exports the read-only database snapshot the demo's world runtime reads instead of MySQL
# (HB-0568 wave 2). The demo links demo/src/db/snapshot_*.cpp in place of src/shared/db/connection.cpp + database.cpp.
#
#   powershell -NoProfile -File demo\tools\bake_snapshot.ps1 [-Config <json>]
#
# READ-ONLY: every statement goes through db_schemas.ps1 Invoke-HbMysql (session READ ONLY). For hb_world, hb_player
# and hb_gamedata it records every table's columns (order, type, auto-increment), primary key and unique keys, and
# the complete data migrations. Rows are baked for hb_world (the authored content) and for every schema's
# database_environment; hb_player and hb_gamedata start empty, as a fresh world does (the demo is stateless).
# Then a self-check: every table name src/server names in a facade call must be in the snapshot.
# Writes demo\content\snapshot.json. PowerShell 5.1: no && / ||, no ternary.

param(
	[string]$Config = '',
	# diagnosis only: leave the snapshot untrimmed (trim_snapshot.py --why reads it); never shipped
	[switch]$Untrimmed
)

$ErrorActionPreference = 'Stop'
$demo_root = Split-Path -Parent $PSScriptRoot
$repo_root = Split-Path -Parent $demo_root
. (Join-Path $repo_root 'src\tools\scripts\db_schemas.ps1')

if ($Config) {
	$connection = Get-HbDbConnection -Config $Config
} else {
	$connection = Get-HbDbConnection
}

# schema kind (shared/db/schemas.h) -> live schema; whose rows are baked
$schemas = [ordered]@{
	world = @{ name = 'hb_world'; all_rows = $true }
	player = @{ name = 'hb_player'; all_rows = $false }
	gamedata = @{ name = 'hb_gamedata'; all_rows = $false }
}
# tables whose rows are baked in every schema: the environment stamp the servers check
$always_rows = @('database_environment')

# the demo's maps (demo/content/demo_config.json active_maps): every other maps row is baked inactive, so the world
# loads only these, and the runtime treats the rest as it treats any map taken out of service
$demo_config = Get-Content -Raw -LiteralPath (Join-Path $demo_root 'content\demo_config.json') | ConvertFrom-Json
$active_maps = @($demo_config.active_maps)
if ($active_maps.Count -eq 0) {
	throw 'demo_config.json names no active_maps'
}
$active_list = ($active_maps | ForEach-Object { "'" + ($_ -replace "'", "''") + "'" }) -join ', '

function Select-Lines([string]$query, [string]$schema) {
	return @(Invoke-HbMysql -Query $query -Schema $schema -Connection $connection | Where-Object { $null -ne $_ -and "$_".Length -gt 0 })
}

# mysql --batch escapes a backslash as two; the JSON it prints has no tab or newline of its own
function Read-JsonLine([string]$query, [string]$schema) {
	$lines = Select-Lines $query $schema
	if ($lines.Count -eq 0 -or $lines[0] -eq 'NULL') {
		return $null
	}
	return ($lines -join '').Replace('\\', '\')
}

function Cell-Type([string]$data_type) {
	switch -regex ($data_type) {
		'^(tinyint|smallint|mediumint|int|integer|bigint|bit|year|bool|boolean)$' { return 'int64' }
		'^(float|double|real|decimal|numeric)$' { return 'real' }
		'^(binary|varbinary|tinyblob|blob|mediumblob|longblob)$' { return 'blob' }
		default { return 'text' }
	}
}

$out = [ordered]@{ format = 1; schemas = [ordered]@{} }
$table_total = 0
$raw_rows = @{}
$row_total = 0

foreach ($kind in $schemas.Keys) {
	$schema = $schemas[$kind].name
	# COLUMN_DEFAULT last: mysql --batch prints NULL for none; a DEFAULT_GENERATED one is an expression, recorded as such
	$columns = Select-Lines ("SELECT TABLE_NAME, COLUMN_NAME, DATA_TYPE, EXTRA, COLUMN_DEFAULT FROM information_schema.COLUMNS " +
		"WHERE TABLE_SCHEMA = '$schema' ORDER BY TABLE_NAME, ORDINAL_POSITION") $schema
	$keys = Select-Lines ("SELECT TABLE_NAME, INDEX_NAME, COLUMN_NAME FROM information_schema.STATISTICS " +
		"WHERE TABLE_SCHEMA = '$schema' AND NON_UNIQUE = 0 ORDER BY TABLE_NAME, INDEX_NAME, SEQ_IN_INDEX") $schema

	# foreign keys inside the schema: what the demo's reference walk (trim_snapshot.py) follows
	$references = Select-Lines ("SELECT TABLE_NAME, CONSTRAINT_NAME, COLUMN_NAME, REFERENCED_TABLE_NAME, REFERENCED_COLUMN_NAME " +
		"FROM information_schema.KEY_COLUMN_USAGE WHERE TABLE_SCHEMA = '$schema' AND REFERENCED_TABLE_SCHEMA = '$schema' " +
		"ORDER BY TABLE_NAME, CONSTRAINT_NAME, ORDINAL_POSITION") $schema

	$tables = [ordered]@{}
	foreach ($line in $columns) {
		$f = $line -split "`t"
		if (-not $tables.Contains($f[0])) {
			$tables[$f[0]] = [ordered]@{ name = $f[0]; columns = @(); primary_key = @(); unique_keys = [ordered]@{}; rows = @() }
		}
		$column = [ordered]@{ name = $f[1]; type = (Cell-Type $f[2]); auto_increment = ($f[3] -match 'auto_increment') }
		if ($f.Count -gt 4 -and $f[4] -ne 'NULL') {
			if ($f[3] -match 'DEFAULT_GENERATED') {
				$column.default_expression = $f[4]
			} else {
				$column.default = $f[4]
			}
		}
		$tables[$f[0]].columns += , $column
	}
	foreach ($line in $keys) {
		$f = $line -split "`t"
		if ($f[1] -eq 'PRIMARY') {
			$tables[$f[0]].primary_key += $f[2]
		} else {
			if (-not $tables[$f[0]].unique_keys.Contains($f[1])) {
				$tables[$f[0]].unique_keys[$f[1]] = @()
			}
			$tables[$f[0]].unique_keys[$f[1]] += $f[2]
		}
	}

	foreach ($line in $references) {
		$f = $line -split "`t"
		$table = $tables[$f[0]]
		if (-not $table.Contains('foreign_keys')) {
			$table.foreign_keys = [ordered]@{}
		}
		if (-not $table.foreign_keys.Contains($f[1])) {
			$table.foreign_keys[$f[1]] = [ordered]@{ table = $f[3]; columns = @(); referenced = @() }
		}
		$table.foreign_keys[$f[1]].columns += $f[2]
		$table.foreign_keys[$f[1]].referenced += $f[4]
	}

	foreach ($table in $tables.Values) {
		$table_total += 1
		if ($table.Contains('foreign_keys')) {
			$table.foreign_keys = @($table.foreign_keys.Values)
		}
		$bake_rows = $schemas[$kind].all_rows -or ($always_rows -contains $table.name)
		if ($table.name.StartsWith('__schemata')) {
			$bake_rows = $false # Schemata's own bookkeeping: the migration ids are recorded below
		}
		if ($bake_rows) {
			$cells = ($table.columns | ForEach-Object {
				if ($_.type -eq 'blob') {
					"TO_BASE64(``$($_.name)``)"
				} elseif ($table.name -eq 'maps' -and $_.name -eq 'active') {
					"IF(``internal_name`` IN ($active_list), ``active``, 0)"
				} else {
					"``$($_.name)``"
				}
			}) -join ', '
			$json = Read-JsonLine "SELECT JSON_ARRAYAGG(JSON_ARRAY($cells)) FROM ``$($table.name)``" $schema
			if ($null -ne $json) {
				# kept as the server printed it: PowerShell 5.1 would re-wrap nested arrays as {value, Count}
				$token = "@@rows_$($raw_rows.Count)@@"
				$raw_rows[$token] = $json
				$table.rows = $token
				$row_total += ([regex]::Matches($json, '\],\s*\[')).Count + 1
			}
		}
		$table.unique_keys = @($table.unique_keys.Values | ForEach-Object { , @($_) })
	}

	$migrations = Select-Lines "SELECT CAST(id AS CHAR) FROM __schemata_migrations WHERE complete = 1 ORDER BY id" $schema
	$fingerprint = Select-Lines "SELECT value FROM __schemata_meta WHERE ``key`` = 'model_fingerprint'" $schema
	$out.schemas[$kind] = [ordered]@{
		name = $schema
		model_fingerprint = ($fingerprint | Select-Object -First 1)
		applied_data_migrations = @($migrations)
		tables = @($tables.Values)
	}
}

# --- self-check: every table src/server names in a facade call is in the snapshot ---
$known = @{}
foreach ($kind in $out.schemas.Keys) {
	foreach ($t in $out.schemas[$kind].tables) { $known[$t.name] = $true }
}
# three shapes name a table: a facade call's first argument, a *_table constant, a content_reload table_read
$patterns = @(
	'(?:select_rows|for_each_row|insert|update|remove|insert_many|upsert_many|upsert|count|max_of|select|for_each)\(\s*"([a-z_0-9]+)"',
	'\b\w+_table\s*=\s*"([a-z_0-9]+)"',
	'table_read>\{\{"([a-z_0-9]+)"|^\s*\{"([a-z_0-9]+)",\s*\{[^}]*\}\}'
)
$sources = @(Get-ChildItem -LiteralPath (Join-Path $repo_root 'src\server') -Include '*.cpp', '*.h' -Recurse |
	Where-Object { $_.Name -notlike '*self_test*' }) + @(Get-Item -LiteralPath (Join-Path $repo_root 'src\shared\net\cache_service.cpp'))
$named = $sources | Select-String -Pattern $patterns -AllMatches | ForEach-Object { $_.Matches } |
	ForEach-Object { $_.Groups | Select-Object -Skip 1 | Where-Object { $_.Success } } |
	ForEach-Object { $_.Value } | Sort-Object -Unique
$missing = @($named | Where-Object { -not $known.ContainsKey($_) })
if ($missing.Count -gt 0) {
	throw "snapshot self-check: src/server names tables the snapshot lacks: $($missing -join ', ')"
}

$out_file = Join-Path $demo_root 'content\snapshot.json'
$text = $out | ConvertTo-Json -Depth 12 -Compress
foreach ($token in $raw_rows.Keys) {
	$text = $text.Replace('"' + $token + '"', $raw_rows[$token])
}
[IO.File]::WriteAllText($out_file, $text, (New-Object Text.UTF8Encoding($false)))
# the reference walk: only what the demo's maps reference (and the whole item catalogue) stays
if (-not $Untrimmed) {
	python (Join-Path $PSScriptRoot 'trim_snapshot.py') $out_file (Join-Path $demo_root 'content\demo_config.json') (Join-Path $repo_root 'bin\server\scripts')
	if ($LASTEXITCODE -ne 0) {
		throw "trim_snapshot.py failed ($LASTEXITCODE)"
	}
}
Write-Output ("baked {0}: {1} tables, {2} rows, {3} bytes; self-check: {4} table names in src/server all present" -f `
	$out_file, $table_total, $row_total, (Get-Item -LiteralPath $out_file).Length, $named.Count)
