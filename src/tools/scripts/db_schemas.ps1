# db_schemas.ps1 - MySQL schema helpers for the verify scripts and PM tools (plan
# .claude/design/plans/mysql_transition.md sect. 7). DOT-SOURCE it:
#
#   . "$PSScriptRoot\db_schemas.ps1"
#   $connection = Get-HbDbConnection                      # bin\server\worldserver.json "database" block
#   $names = New-VerifySchemaNames -Script boot           # .world / .player / .gamedata / .logistics, <= 43 chars
#   Remove-StaleVerifySchemas -OlderThanHours 24 -Connection $connection
#   Invoke-HbMysql -Query 'SELECT 1' -Schema $names.world -Connection $connection    # READ-ONLY by default
#   Invoke-HbMysql -AllowWrite -Query 'INSERT ...' -Schema $names.world -Connection $connection
#   Remove-VerifySchemas -Names $names.logistics, $names.gamedata, $names.player, $names.world -Connection $connection
#
# or run it to prove itself (creates and drops a throwaway hb_verify_ set):
#
#   powershell -File src\tools\scripts\db_schemas.ps1 -SelfTest [-Config <json>]
#
# RULES IT HOLDS:
#   * Invoke-HbMysql is READ-ONLY unless the caller passes -AllowWrite: the session runs SET SESSION
#     TRANSACTION READ ONLY (the server refuses a write with error 1792), and -Query text that changes a
#     server setting or undoes read-only is refused before it is sent. Only an owner's writes (a fixture,
#     a restore, a verify schema's setup and drop) pass -AllowWrite; an -InputFile script is not scanned,
#     so it could undo read-only itself - the guard stops accidents, not intent;
#   * a verify schema is hb_verify_<tag>_<UTC yyyymmdd>t<hhmmss>_{world,player,gamedata,logistics}, <tag> 1-7 of
#     [a-z0-9], so at most 43 characters and ALL LOWER CASE (the server runs lower_case_table_names = 1,
#     and the database facade's name guard admits only [a-z0-9_]);
#   * ONE shape is ever dropped or swept: that name, or the DEV opt-in's copy of it
#     (<name>__pd_<yyyymmdd>t<hhmmss>z, at most 64). The live schemas (hb_world, hb_player,
#     hb_gamedata, hb_logistics) and any other name are refused before a single statement runs - the self-test proves
#     it. A set drops logistics -> gamedata -> player -> world (the reverse of the cross-schema keys). The one other
#     shape swept is a LIVE schema's DEV opt-in copy (hb_world__pd_<stamp>z), dropped by the verify sweep
#     once it is older than 48 h (Remove-StaleLiveCopies); the live schemas themselves never match;
#   * every session on an hb_verify_ schema, and every hb_verify_ drop, runs SET SESSION sql_log_bin = 0 (user
#     decision Q7) - verify traffic never reaches the binary log;
#   * the password reaches mysql.exe through MYSQL_PWD in the CHILD's environment only: never on a
#     command line, never in this shell's environment, never printed;
#   * credentials come from parameters, else HB_DB_USER / HB_DB_PASSWORD, else the "database" block
#     of a worldserver.json-shaped file, read as the servers read it: // comments allowed and the
#     untracked <name>.local.json beside it laid over it (server_config.ps1, HB-0262).
# PowerShell 5.1: no && / ||, no ternary, no null-coalescing.
#
# NO param() BLOCK: a dot-sourced script's parameters are bound in the CALLER's scope, so one named
# -Config or -SelfTest would reset the caller's own variable of that name. The self-test switch is
# read from $args, and only when the file is run rather than dot-sourced (bottom of the file).

. (Join-Path $PSScriptRoot 'server_config.ps1')

$script:hb_repo_root = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$script:hb_default_config = Join-Path $script:hb_repo_root 'bin\server\worldserver.json'
$script:hb_mysql_bin = 'C:\Program Files\MySQL\MySQL Server 8.4\bin'
# The DEV server (plan sect. 6) when nothing else names one.
$script:hb_default_host = '127.0.0.1'
$script:hb_default_port = 3306
# A script's tag: 7 characters keeps the longest name (_logistics) to 43, so the DEV destructive opt-in's copy
# (<name>__pd_<16-char stamp>, c2_contract.md sect. 1.5) still fits MySQL's 64-character identifier.
$script:verify_tag_pattern = '^[a-z0-9]{1,7}$'
$script:verify_max_name_length = 43
$script:verify_max_copy_length = 64
# A lower-case t between date and time: 't' is quoted because bare t is .NET's AM/PM designator.
$script:verify_stamp_format = "yyyyMMdd't'HHmmss"
# THE ONLY SHAPE managed here - every drop and the sweep. Group 1 is the name's own stamp, which also
# dates its __pd_ copy (group 3), so a copy falls to the sweep with its source.
$script:verify_name_pattern = '^hb_verify_[a-z0-9]{1,8}_(\d{8}t\d{6})_(world|player|gamedata|logistics)(__pd_\d{8}t\d{6}z)?$'
# Drop order: gamedata points at player and world, player at world (X1-X13); logistics points at none.
$script:verify_drop_order = @('_logistics', '_gamedata', '_player', '_world')
# A LIVE schema's DEV opt-in copy (hb_world__pd_<stamp>z): the way back for one destructive boot. User rule
# 2026-10-07 ("Make sure we drop what is not needed when we detect that they are there"): the verify sweep
# drops a copy once it is older than the backup sets' 48 h keep window. Group 1 is the copy's own stamp.
$script:live_copy_pattern = '^hb_(?:world|player|gamedata|logistics)__pd_(\d{8}t\d{6})z$'
$script:live_copy_keep_hours = 48
# Invoke-HbMysql is read-only by default. The server refuses a write in a READ ONLY session with error
# 1792; it does not refuse the statements below, so -Query text holding one is refused client-side:
# a server setting (SET GLOBAL / PERSIST), a way out of read-only (READ WRITE, transaction_read_only),
# and an admin statement at the start of a statement (FLUSH, KILL, RESET, ...).
$script:read_only_error_pattern = 'ERROR 1792'
$script:read_only_refused_pattern = '(?i)\bSET\s+(GLOBAL|PERSIST|PERSIST_ONLY|@@GLOBAL|@@PERSIST)\b|\bREAD\s+WRITE\b|\b(transaction|tx)_read_only\b|(^|;)\s*(FLUSH|KILL|RESET|SHUTDOWN|RESTART|INSTALL|UNINSTALL|PURGE|CLONE)\b'

function Get-HbMysqlTool([string]$name) {
	$path = Join-Path $script:hb_mysql_bin $name
	if (-not (Test-Path -LiteralPath $path)) {
		$found = Get-Command $name -ErrorAction SilentlyContinue
		if ($null -eq $found) {
			throw "$name not found in $($script:hb_mysql_bin) or on PATH"
		}
		$path = $found.Source
	}
	return $path
}

function Get-HbDbConnection {
	<# Host, port, user and password as a hashtable. The password is held, never printed. #>
	param(
		[string]$Config,
		[string]$HostName,
		[int]$Port = 0,
		[string]$User,
		[string]$Password
	)
	$block = $null
	if (-not $Config) {
		$Config = $script:hb_default_config
	}
	# comments allowed, and <name>.local.json laid over the file, as the servers read it (server_config.ps1)
	$json = Get-HbServerConfig -Path $Config
	if ($null -ne $json -and $json.PSObject.Properties.Name -contains 'database') {
		$block = $json.database
	}
	$result = @{
		host     = $script:hb_default_host
		port     = $script:hb_default_port
		user     = $null
		password = $null
	}
	if ($null -ne $block) {
		if ($block.host) {
			$result.host = [string]$block.host
		}
		if ($block.port) {
			$result.port = [int]$block.port
		}
		if ($block.user) {
			$result.user = [string]$block.user
		}
		if ($null -ne $block.password) {
			$result.password = [string]$block.password
		}
	}
	if ($env:HB_DB_USER) {
		$result.user = $env:HB_DB_USER
	}
	if ($null -ne $env:HB_DB_PASSWORD) {
		$result.password = $env:HB_DB_PASSWORD
	}
	if ($HostName) {
		$result.host = $HostName
	}
	if ($Port -gt 0) {
		$result.port = $Port
	}
	if ($User) {
		$result.user = $User
	}
	if ($PSBoundParameters.ContainsKey('Password')) {
		$result.password = $Password
	}
	if (-not $result.user -or $null -eq $result.password) {
		throw "no MySQL credentials: pass -User/-Password, set HB_DB_USER/HB_DB_PASSWORD, or add a `"database`" block to $Config"
	}
	return $result
}

function Assert-VerifyName([string]$name) {
	if (-not ($name -cmatch $script:verify_name_pattern)) {
		throw "refusing '$name': only names matching $($script:verify_name_pattern) are managed here"
	}
	$limit = $script:verify_max_name_length
	# group 3 is the __pd_ copy suffix
	if ($Matches[3]) {
		$limit = $script:verify_max_copy_length
	}
	if ($name.Length -gt $limit) {
		throw "refusing '$name': $($name.Length) characters, the limit is $limit"
	}
}

function New-VerifySchemaNames {
	<# hb_verify_<tag>_<UTC yyyymmdd>t<hhmmss>_{world,player,gamedata,logistics}, all lower case. Creates nothing. #>
	param(
		[Parameter(Mandatory)][string]$Script,
		[datetime]$UtcNow = [datetime]::UtcNow
	)
	if ($Script -cnotmatch $script:verify_tag_pattern) {
		throw "script tag '$Script' must be 1-7 lowercase letters or digits"
	}
	$stamp = $UtcNow.ToString($script:verify_stamp_format, [System.Globalization.CultureInfo]::InvariantCulture)
	$prefix = 'hb_verify_{0}_{1}' -f $Script, $stamp
	$names = [ordered]@{
		world    = "${prefix}_world"
		player   = "${prefix}_player"
		gamedata = "${prefix}_gamedata"
		logistics = "${prefix}_logistics"
	}
	foreach ($name in $names.Values) {
		Assert-VerifyName $name
	}
	return [pscustomobject]$names
}

function Invoke-HbMysqlProcess {
	<# mysql.exe or mysqldump.exe with the password in the child's MYSQL_PWD only. Input is UTF-8
	bytes: a string, a file, or both (the string first). Returns stdout; throws on a non-zero exit
	with stderr (which never holds the password). #>
	param(
		[Parameter(Mandatory)][string]$Tool,
		[Parameter(Mandatory)][string[]]$Arguments,
		[Parameter(Mandatory)][hashtable]$Connection,
		[string]$InputText,
		[string]$InputFile
	)
	$info = New-Object System.Diagnostics.ProcessStartInfo
	$info.FileName = Get-HbMysqlTool $Tool
	$common = @("--host=$($Connection.host)", "--port=$($Connection.port)", "--user=$($Connection.user)")
	$info.Arguments = (($common + $Arguments) | ForEach-Object {
			if ($_ -match '[\s"]') {
				'"' + ($_ -replace '"', '\"') + '"'
			}
			else {
				$_
			}
		}) -join ' '
	$info.UseShellExecute = $false
	$info.CreateNoWindow = $true
	$info.RedirectStandardInput = $true
	$info.RedirectStandardOutput = $true
	$info.RedirectStandardError = $true
	$info.StandardOutputEncoding = New-Object System.Text.UTF8Encoding $false
	$info.StandardErrorEncoding = New-Object System.Text.UTF8Encoding $false
	$info.EnvironmentVariables['MYSQL_PWD'] = $Connection.password
	$process = [System.Diagnostics.Process]::Start($info)
	$stdout = $process.StandardOutput.ReadToEndAsync()
	$stderr = $process.StandardError.ReadToEndAsync()
	try {
		$stream = $process.StandardInput.BaseStream
		if ($InputText) {
			$bytes = (New-Object System.Text.UTF8Encoding $false).GetBytes($InputText)
			$stream.Write($bytes, 0, $bytes.Length)
		}
		if ($InputFile) {
			$file = [System.IO.File]::OpenRead($InputFile)
			try {
				$file.CopyTo($stream)
			}
			finally {
				$file.Dispose()
			}
		}
	}
	finally {
		$process.StandardInput.Close()
	}
	$process.WaitForExit()
	$out = $stdout.Result
	$err = $stderr.Result
	if ($process.ExitCode -ne 0) {
		throw ("{0} exited {1}: {2}" -f $Tool, $process.ExitCode, $err.Trim())
	}
	return $out
}

function Invoke-HbMysql {
	<# Run SQL through mysql.exe --default-character-set=utf8mb4 and return the output lines
	(tab-separated, no header unless -WithHeader). READ-ONLY unless -AllowWrite: the session starts
	SET SESSION TRANSACTION READ ONLY, so the server refuses any INSERT / UPDATE / DELETE / DDL (error
	1792), and -Query text that changes a server setting or turns read-only off is refused here. An
	hb_verify_ -Schema, or -NoBinlog, runs SET SESSION sql_log_bin = 0 first. -InputFile appends a
	script file after -Query. #>
	param(
		[string]$Query,
		[string]$Schema,
		[string]$InputFile,
		[hashtable]$Connection,
		[switch]$NoBinlog,
		[switch]$WithHeader,
		[switch]$AllowWrite
	)
	if (-not $Query -and -not $InputFile) {
		throw 'Invoke-HbMysql needs -Query and/or -InputFile'
	}
	if (-not $AllowWrite -and $Query -match $script:read_only_refused_pattern) {
		throw "Invoke-HbMysql is read-only: refusing '$($Matches[0])' - pass -AllowWrite if it is meant"
	}
	if ($null -eq $Connection) {
		$Connection = Get-HbDbConnection
	}
	$arguments = @('--default-character-set=utf8mb4', '--batch')
	if (-not $WithHeader) {
		$arguments += '--skip-column-names'
	}
	if ($Schema) {
		if ($Schema -cnotmatch '^[a-z0-9_]+$') {
			throw "refusing schema name '$Schema'"
		}
		$arguments += "--database=$Schema"
		if ($Schema.StartsWith('hb_verify_')) {
			$NoBinlog = $true
		}
	}
	$text = ''
	if ($NoBinlog) {
		$text = "SET SESSION sql_log_bin = 0;`n"
	}
	if (-not $AllowWrite) {
		$text += "SET SESSION TRANSACTION READ ONLY;`n"
	}
	if ($Query) {
		$text += $Query.TrimEnd() + "`n"
		if (-not $text.TrimEnd().EndsWith(';')) {
			$text = $text.TrimEnd() + ";`n"
		}
	}
	try {
		$output = Invoke-HbMysqlProcess -Tool 'mysql.exe' -Arguments $arguments -Connection $Connection -InputText $text -InputFile $InputFile
	}
	catch {
		if (-not $AllowWrite -and $_.Exception.Message -match $script:read_only_error_pattern) {
			throw "Invoke-HbMysql is read-only and this statement writes - pass -AllowWrite if it is meant. $($_.Exception.Message)"
		}
		throw
	}
	return @($output -split "`r?`n" | Where-Object { $_ -ne '' })
}

function Remove-VerifySchemas {
	<# DROP DATABASE IF EXISTS for each name, logistics -> gamedata -> player -> world. Anything not matching
	the verify shape (Assert-VerifyName) is refused before a single drop runs. #>
	param(
		[Parameter(Mandatory)][string[]]$Names,
		[hashtable]$Connection
	)
	foreach ($name in $Names) {
		Assert-VerifyName $name
	}
	if ($null -eq $Connection) {
		$Connection = Get-HbDbConnection
	}
	$ordered = @()
	foreach ($suffix in $script:verify_drop_order) {
		$ordered += @($Names | Where-Object { $_.EndsWith($suffix) } | Sort-Object)
	}
	$ordered += @($Names | Where-Object { $ordered -notcontains $_ } | Sort-Object)
	foreach ($name in $ordered) {
		Invoke-HbMysql -Query "DROP DATABASE IF EXISTS ``$name``" -NoBinlog -AllowWrite -Connection $Connection | Out-Null
		Write-Output "dropped $name"
	}
}

function Get-VerifySchemas {
	<# Every schema on the server whose name starts hb_verify_ (not all of them are the verify shape). #>
	param([hashtable]$Connection)
	if ($null -eq $Connection) {
		$Connection = Get-HbDbConnection
	}
	return @(Invoke-HbMysql -Query "SHOW DATABASES LIKE 'hb\_verify\_%'" -Connection $Connection)
}

function Select-StaleVerifySchemas {
	<# Of -Names, the verify-shaped ones whose UTC name stamp is older than -OlderThanHours. Anything not
	the verify shape is never selected; with -Report it is named on the warning stream. Pure: no server. #>
	param(
		[string[]]$Names = @(),
		[int]$OlderThanHours = 24,
		[datetime]$UtcNow = [datetime]::UtcNow,
		[switch]$Report
	)
	$cutoff = $UtcNow.AddHours(-$OlderThanHours)
	$stale = @()
	foreach ($name in $Names) {
		if ($name -cnotmatch $script:verify_name_pattern) {
			if ($Report) {
				Write-Warning "schema '$name' is not the verify shape - left alone"
			}
			continue
		}
		$stamp = [datetime]::ParseExact($Matches[1], $script:verify_stamp_format,
			[System.Globalization.CultureInfo]::InvariantCulture,
			([System.Globalization.DateTimeStyles]::AssumeUniversal -bor [System.Globalization.DateTimeStyles]::AdjustToUniversal))
		if ($stamp -lt $cutoff) {
			$stale += $name
		}
	}
	return , $stale
}

function Remove-StaleVerifySchemas {
	<# Drop every verify-shaped schema whose UTC name stamp is older than -OlderThanHours. A name that is
	not the verify shape is reported and left alone - nothing is guessed. #>
	param(
		[int]$OlderThanHours = 24,
		[hashtable]$Connection
	)
	if ($null -eq $Connection) {
		$Connection = Get-HbDbConnection
	}
	$stale = Select-StaleVerifySchemas -Names (Get-VerifySchemas -Connection $Connection) -OlderThanHours $OlderThanHours -Report
	if ($stale.Count -eq 0) {
		Write-Output "no verify schema older than $OlderThanHours h"
	}
	else {
		Remove-VerifySchemas -Names $stale -Connection $Connection
	}
	Remove-StaleLiveCopies -Connection $Connection
}

function Get-LiveCopies {
	<# Every schema on the server whose name starts with a live schema's __pd_ copy prefix. #>
	param([hashtable]$Connection)
	if ($null -eq $Connection) {
		$Connection = Get-HbDbConnection
	}
	return @(Invoke-HbMysql -Query "SHOW DATABASES WHERE ``Database`` REGEXP '^hb_(world|player|gamedata|logistics)__pd_'" -Connection $Connection)
}

function Select-StaleLiveCopies {
	<# Of -Names, the live-copy-shaped ones whose UTC stamp is older than -OlderThanHours. Anything else,
	the live schemas included, is never selected. Pure: no server. #>
	param(
		[string[]]$Names = @(),
		[int]$OlderThanHours = $script:live_copy_keep_hours,
		[datetime]$UtcNow = [datetime]::UtcNow
	)
	$cutoff = $UtcNow.AddHours(-$OlderThanHours)
	$stale = @()
	foreach ($name in $Names) {
		if ($name -cnotmatch $script:live_copy_pattern) {
			continue
		}
		$stamp = [datetime]::ParseExact($Matches[1], $script:verify_stamp_format,
			[System.Globalization.CultureInfo]::InvariantCulture,
			([System.Globalization.DateTimeStyles]::AssumeUniversal -bor [System.Globalization.DateTimeStyles]::AdjustToUniversal))
		if ($stamp -lt $cutoff) {
			$stale += $name
		}
	}
	return , $stale
}

function Remove-StaleLiveCopies {
	<# Drop each live schema's DEV opt-in copy older than -OlderThanHours. Silent when there is none. #>
	param(
		[int]$OlderThanHours = $script:live_copy_keep_hours,
		[hashtable]$Connection
	)
	if ($null -eq $Connection) {
		$Connection = Get-HbDbConnection
	}
	$stale = Select-StaleLiveCopies -Names (Get-LiveCopies -Connection $Connection) -OlderThanHours $OlderThanHours
	foreach ($name in $stale) {
		if ($name -cnotmatch $script:live_copy_pattern) {
			throw "refusing '$name': not a live schema's __pd_ copy"
		}
		Invoke-HbMysql -Query "DROP DATABASE IF EXISTS ``$name``" -NoBinlog -AllowWrite -Connection $Connection | Out-Null
		Write-Output "dropped $name (destructive-boot copy older than $OlderThanHours h)"
	}
}

function Invoke-VerifySelfTest {
	param([string]$Config)
	$ErrorActionPreference = 'Stop'
	$connection = Get-HbDbConnection -Config $Config
	function Check([bool]$condition, [string]$what) {
		if ($condition) {
			Write-Output "  pass  $what"
		}
		else {
			Write-Output "  FAIL  $what"
			$script:verify_self_test_failures++
		}
	}
	$script:verify_self_test_failures = 0

	$names = New-VerifySchemaNames -Script selftst
	Check ($names.logistics.Length -le 43) "a 7-character tag keeps names <= 43 chars ($($names.logistics), $($names.logistics.Length))"
	foreach ($tag in @('a_script_name_too_long', 'ninechars', 'eightchr', 'Boot', 'bo_ot')) {
		$refused = $false
		try {
			New-VerifySchemaNames -Script $tag | Out-Null
		}
		catch {
			$refused = $true
		}
		Check $refused "tag '$tag' is refused (tags are 1-7 of [a-z0-9])"
	}
	$copy = '{0}__pd_{1}z' -f $names.gamedata, ([datetime]::UtcNow.ToString($script:verify_stamp_format, [System.Globalization.CultureInfo]::InvariantCulture))
	$accepted = $true
	try {
		Assert-VerifyName $copy
	}
	catch {
		$accepted = $false
	}
	Check ($accepted -and $copy.Length -le 64 -and $copy -cmatch $script:verify_name_pattern -and $names.gamedata.Contains($Matches[1])) "a __pd_ copy is managed and dated by its source's stamp ($($copy.Length) chars)"

	# The live schemas, the retired per-channel shapes, and near misses of the verify shape: never
	# matched, never selected by the sweep (every stamp here is years old), never dropped - alone or in a
	# list with a real verify name, the call is refused before any statement runs.
	$protected = @('hb_world', 'hb_player', 'hb_gamedata', 'hb_logistics', 'hb_dev_world', 'hb_test_world', 'hb_prod_world',
		'hb_verify_world', 'hb_verify_boot_world', 'hb_verify_ninechars_20200101t000000_world',
		'hb_verify_boot_20200101t000000_world_x', 'xhb_verify_boot_20200101t000000_world')
	$old = New-VerifySchemaNames -Script selftst -UtcNow ([datetime]::UtcNow.AddHours(-30))
	$selected = Select-StaleVerifySchemas -Names ($protected + @($old.world, $names.world)) -OlderThanHours 24
	Check (($selected -join ',') -eq $old.world) "the sweep selects only the stale verify name out of $($protected.Count) protected names + 2 verify names"

	# The live-copy sweep: only a live schema's __pd_ copy past the keep window, never a live schema, a fresh
	# copy, a verify copy or a near miss. Pure - nothing here is created.
	$copy_now = [datetime]::UtcNow
	$fresh_copy = 'hb_world__pd_{0}z' -f $copy_now.AddHours(-1).ToString($script:verify_stamp_format, [System.Globalization.CultureInfo]::InvariantCulture)
	$stale_copy = 'hb_player__pd_{0}z' -f $copy_now.AddHours(-($script:live_copy_keep_hours + 1)).ToString($script:verify_stamp_format, [System.Globalization.CultureInfo]::InvariantCulture)
	$copy_misses = @('hb_world', 'hb_player', 'hb_gamedata', "$($old.world)__pd_20200101t000000z", 'hb_world__pd_20200101t000000', 'xhb_world__pd_20200101t000000z', 'hb_dev_world__pd_20200101t000000z')
	$copy_selected = Select-StaleLiveCopies -Names ($copy_misses + @($fresh_copy, $stale_copy)) -UtcNow $copy_now
	Check (($copy_selected -join ',') -eq $stale_copy) "the live-copy sweep selects only the copy older than $($script:live_copy_keep_hours) h out of $($copy_misses.Count) near misses + 2 copies"
	foreach ($name in $protected) {
		$matched = $name -cmatch $script:verify_name_pattern
		$refused = $false
		try {
			Remove-VerifySchemas -Names @($names.world, $name) -Connection $connection | Out-Null
		}
		catch {
			$refused = $true
		}
		Check ((-not $matched) -and $refused) "$name is never matched and never dropped"
	}

	$created = @($names.world, $names.player, $names.gamedata, $names.logistics, $old.world)
	try {
		foreach ($name in $created) {
			Invoke-HbMysql -Query "CREATE DATABASE ``$name`` CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_bin" -NoBinlog -AllowWrite -Connection $connection | Out-Null
		}
		$listed = Get-VerifySchemas -Connection $connection
		Check (@($created | Where-Object { $listed -contains $_ }).Count -eq 5) 'five throwaway schemas created'

		Invoke-HbMysql -Schema $names.world -Connection $connection -AllowWrite -Query "CREATE TABLE t (id BIGINT PRIMARY KEY, s VARCHAR(16)) COLLATE utf8mb4_0900_bin; INSERT INTO t VALUES (1, 'caf$([char]0xE9)')" | Out-Null
		$row = Invoke-HbMysql -Schema $names.world -Connection $connection -Query 'SELECT id, s, HEX(s), @@SESSION.sql_log_bin FROM t'
		# The row holds non-ASCII; only its hex and the binlog flag are printed (ASCII console).
		$fields = "$row" -split "`t"
		Check ($row -eq "1`tcaf$([char]0xE9)`t636166C3A9`t0") "utf8mb4 round trip and sql_log_bin = 0 in a verify session (hex $($fields[2]), sql_log_bin $($fields[3]))"

		# The read-only default (HB-0130): a SELECT runs, every write is refused by the server with the
		# hint, and a server-setting change is refused before it is sent. The probes are harmless if the
		# guard were broken (a no-op SET GLOBAL, rows that are checked afterwards).
		Check (@(Invoke-HbMysql -Schema $names.world -Connection $connection -Query 'SELECT COUNT(*) FROM t')[0] -eq '1') 'a SELECT runs read-only by default'
		$writes = [ordered]@{
			'INSERT'          = 'INSERT INTO t VALUES (2, ''x'')'
			'UPDATE'          = 'UPDATE t SET s = ''x'''
			'DELETE'          = 'DELETE FROM t'
			'DDL'             = 'CREATE TABLE u (id INT)'
			'DROP'            = 'DROP TABLE t'
			'temporary table' = 'CREATE TEMPORARY TABLE tt (id INT)'
		}
		foreach ($kind in $writes.Keys) {
			$hint = $null
			try {
				Invoke-HbMysql -Schema $names.world -Connection $connection -Query $writes[$kind] | Out-Null
			}
			catch {
				$hint = $_.Exception.Message
			}
			Check (($null -ne $hint) -and $hint -match 'pass -AllowWrite' -and $hint -match 'ERROR 1792') "write '$kind' is refused by the read-only session, with the -AllowWrite hint"
		}
		foreach ($unsafe in @('SET GLOBAL net_read_timeout = @@GLOBAL.net_read_timeout', 'SET SESSION TRANSACTION READ WRITE', 'SET SESSION transaction_read_only = 0', 'SET @@GLOBAL.net_read_timeout = @@GLOBAL.net_read_timeout', 'SELECT 1; FLUSH TABLES')) {
			$refused = $false
			try {
				Invoke-HbMysql -Connection $connection -Query $unsafe | Out-Null
			}
			catch {
				$refused = $_.Exception.Message -match 'is read-only: refusing'
			}
			Check $refused "'$unsafe' is refused client-side"
		}
		$untouched = @(Invoke-HbMysql -Schema $names.world -Connection $connection -Query 'SELECT COUNT(*), MIN(id), MAX(id) FROM t')[0]
		Check ($untouched -eq "1`t1`t1") 'no refused write changed a row'
		Invoke-HbMysql -Schema $names.world -Connection $connection -AllowWrite -Query 'INSERT INTO t VALUES (2, ''ok'')' | Out-Null
		Check (@(Invoke-HbMysql -Schema $names.world -Connection $connection -Query 'SELECT COUNT(*) FROM t')[0] -eq '2') '-AllowWrite lets the same INSERT through'
		Invoke-HbMysql -Schema $names.world -Connection $connection -AllowWrite -Query 'DELETE FROM t WHERE id = 2' | Out-Null

		Remove-StaleVerifySchemas -OlderThanHours 24 -Connection $connection | Out-Null
		$listed = Get-VerifySchemas -Connection $connection
		Check (($listed -notcontains $old.world) -and ($listed -contains $names.world)) 'stale sweep drops the 30 h old schema only'

		$dropped = Remove-VerifySchemas -Names $names.world, $names.player, $names.gamedata, $names.logistics -Connection $connection
		Check (($dropped -join ',') -eq "dropped $($names.logistics),dropped $($names.gamedata),dropped $($names.player),dropped $($names.world)") 'set drops logistics -> gamedata -> player -> world'
	}
	finally {
		$left = Get-VerifySchemas -Connection $connection | Where-Object { $created -contains $_ }
		if ($left) {
			Remove-VerifySchemas -Names $left -Connection $connection | Out-Null
		}
	}
	$left = @(Get-VerifySchemas -Connection $connection | Where-Object { $created -contains $_ })
	Check ($left.Count -eq 0) 'nothing the self-test created is left'
	if ($script:verify_self_test_failures -gt 0) {
		throw "db_schemas self-test: $($script:verify_self_test_failures) failure(s)"
	}
	Write-Output 'db_schemas self-test: all passed'
}

if ($MyInvocation.InvocationName -ne '.' -and $args -contains '-SelfTest') {
	$verify_self_test_config = $null
	$at = [array]::IndexOf($args, '-Config')
	if ($at -ge 0 -and $at + 1 -lt $args.Count) {
		$verify_self_test_config = $args[$at + 1]
	}
	Invoke-VerifySelfTest -Config $verify_self_test_config
}
