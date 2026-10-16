# verify_servers.ps1 - server plumbing shared by the verify scripts on MySQL (plan
# .claude/design/plans/mysql_transition.md sect. 7). DOT-SOURCE it; it dot-sources db_schemas.ps1 too:
#
#   . "$PSScriptRoot\verify_servers.ps1"
#   $connection = Get-HbDbConnection
#   $names = New-VerifySchemaNames -Script boot
#   Write-VerifyServerConfig -Path <dir>\worldserver.json -Settings $world -Names $names -Connection $connection
#   $run = Invoke-VerifyServerPair -Directory <dir> -WorldExe <exe> -LoginExe <exe> -RunSeconds 2
#   ...
#   Stop-VerifyServers; Remove-VerifySchemas -Names $names.gamedata, $names.player, $names.world
#
# WHY A PAIR. Under MySQL the two servers each own schemas (login: player; world: world + gamedata + logistics) and
# each waits, bounded, for the other's: the login server waits for world, the world server waits for
# player. So a serving world needs a login server beside it, and "world first, then login once it
# listens" DEADLOCKS - the world never listens before player exists. Both start together; the order
# between the two Start-Process calls does not matter. Once all three schemas are built, either server
# boots alone (its wait is satisfied at once), which the refusal steps rely on.
#
# Every process started here is tracked; Stop-VerifyServers stops those and nothing else (a running
# worldserver / loginserver may be the dev pair or the user's).
# PowerShell 5.1: no && / ||, no ternary. No param() block (dot-sourced; see db_schemas.ps1).

. (Join-Path $PSScriptRoot 'db_schemas.ps1')

# The contract's bounded schema wait (c2_contract.md sect. 1.4), written into every verify json.
$script:verify_ready_wait_seconds = 300
# A cold boot seeds the world (the 0004 baseline, ~53k rows) before either server listens; the bound
# is the schema wait itself plus the seed's own margin.
$script:verify_boot_timeout_seconds = 600
$script:verify_poll_milliseconds = 200
$script:verify_exit_wait_milliseconds = 5000

# Log lines the scripts assert on - one place, so a wording change is one edit.
$script:verify_world_listening = 'world: game port listening on port {0}'
$script:verify_login_listening = 'login server listening on port {0}'
$script:verify_link_verified = 'login link verified'
$script:verify_link_agreed = 'agreed with the world server'
$script:verify_link_mismatch = 'hb_schema mismatch'

$script:verify_started = New-Object System.Collections.Generic.List[System.Diagnostics.Process]

function Write-VerifyJson([string]$Path, $Value) {
	# UTF-8 without a BOM; -Depth covers database.schemas.
	[System.IO.File]::WriteAllText($Path, ($Value | ConvertTo-Json -Depth 8), (New-Object System.Text.UTF8Encoding $false))
}

function New-VerifyDatabaseBlock {
	<# The json "database" block both servers read (plan sect. 6), naming this run's hb_verify_ schemas. #>
	param(
		[Parameter(Mandatory)]$Names,
		[Parameter(Mandatory)][hashtable]$Connection,
		[int]$ReadyWaitSeconds = $script:verify_ready_wait_seconds
	)
	return [ordered]@{
		host               = $Connection.host
		port               = $Connection.port
		user               = $Connection.user
		password           = $Connection.password
		ready_wait_seconds = $ReadyWaitSeconds
		schemas            = [ordered]@{
			world    = $Names.world
			player   = $Names.player
			gamedata = $Names.gamedata
			logistics = $Names.logistics
		}
	}
}

function Write-VerifyServerConfig {
	<# A server json: -Settings (ordered) plus the "database" block. #>
	param(
		[Parameter(Mandatory)][string]$Path,
		[Parameter(Mandatory)]$Settings,
		[Parameter(Mandatory)]$Names,
		[Parameter(Mandatory)][hashtable]$Connection,
		[int]$ReadyWaitSeconds = $script:verify_ready_wait_seconds
	)
	$config = [ordered]@{}
	foreach ($key in $Settings.Keys) {
		$config[$key] = $Settings[$key]
	}
	$config['database'] = New-VerifyDatabaseBlock -Names $Names -Connection $Connection -ReadyWaitSeconds $ReadyWaitSeconds
	Write-VerifyJson $Path $config
}

function Start-VerifyServer {
	<# Start a server hidden, in -Directory, and track it. Its old log is deleted first so a stale line
	can never satisfy a wait. #>
	param(
		[Parameter(Mandatory)][string]$Exe,
		[Parameter(Mandatory)][string]$Directory,
		[string[]]$Arguments = @(),
		[string]$LogName
	)
	if (-not (Test-Path -LiteralPath $Exe)) {
		throw "missing $Exe - build it first"
	}
	if ($LogName) {
		$log = Join-Path $Directory $LogName
		if (Test-Path -LiteralPath $log) {
			Remove-Item -LiteralPath $log -Force
		}
	}
	$start = @{ FilePath = $Exe; WorkingDirectory = $Directory; PassThru = $true; WindowStyle = 'Hidden' }
	if ($Arguments.Count -gt 0) {
		$start['ArgumentList'] = $Arguments
	}
	$process = Start-Process @start
	# Cache the handle now, or ExitCode reads back empty once the process is gone.
	$null = $process.Handle
	$script:verify_started.Add($process)
	return $process
}

function Stop-VerifyServers {
	<# Stop every process this run started that is still running - and only those. #>
	foreach ($process in $script:verify_started) {
		if ($null -ne $process -and -not $process.HasExited) {
			try {
				Stop-Process -Id $process.Id -Force -ErrorAction Stop
			}
			catch {
			}
			$process.WaitForExit($script:verify_exit_wait_milliseconds) | Out-Null
		}
	}
}

function Wait-VerifyExit {
	<# Wait for every process to exit; $false (and the survivors stopped) on a timeout. #>
	param(
		[Parameter(Mandatory)][System.Diagnostics.Process[]]$Processes,
		[int]$TimeoutSeconds = $script:verify_boot_timeout_seconds
	)
	$deadline = (Get-Date).AddSeconds($TimeoutSeconds)
	foreach ($process in $Processes) {
		$left = [int][math]::Max(0, ($deadline - (Get-Date)).TotalMilliseconds)
		if (-not $process.WaitForExit($left)) {
			foreach ($other in $Processes) {
				if (-not $other.HasExited) {
					try {
						Stop-Process -Id $other.Id -Force -ErrorAction Stop
					}
					catch {
					}
					$other.WaitForExit($script:verify_exit_wait_milliseconds) | Out-Null
				}
			}
			return $false
		}
	}
	foreach ($process in $Processes) {
		# The async readers finish after exit; this makes ExitCode final.
		$process.WaitForExit()
	}
	return $true
}

function Wait-VerifyLogLine {
	<# Wait until -LogFile holds a line matching -Pattern (a regex). Returns 'found', 'exited' (any of
	-Processes exited first) or 'timeout'. #>
	param(
		[Parameter(Mandatory)][string]$LogFile,
		[Parameter(Mandatory)][string]$Pattern,
		[System.Diagnostics.Process[]]$Processes = @(),
		[int]$TimeoutSeconds = $script:verify_boot_timeout_seconds
	)
	$deadline = (Get-Date).AddSeconds($TimeoutSeconds)
	while ((Get-Date) -lt $deadline) {
		if ((Test-Path -LiteralPath $LogFile) -and (Select-String -LiteralPath $LogFile -Pattern $Pattern -Quiet)) {
			return 'found'
		}
		foreach ($process in $Processes) {
			if ($process.HasExited) {
				# One last look: the line may have landed just before the exit.
				if ((Test-Path -LiteralPath $LogFile) -and (Select-String -LiteralPath $LogFile -Pattern $Pattern -Quiet)) {
					return 'found'
				}
				return 'exited'
			}
		}
		Start-Sleep -Milliseconds $script:verify_poll_milliseconds
	}
	return 'timeout'
}

function Read-VerifyLog([string]$Path) {
	if (Test-Path -LiteralPath $Path) {
		$text = Get-Content -LiteralPath $Path -Raw -Encoding UTF8
		if ($null -ne $text) {
			return $text
		}
	}
	return ''
}

function Get-VerifyFirstError([string]$Log) {
	<# The first [ERROR] line of a log, or $null. #>
	$match = ([regex]'(?m)^.*\[ERROR\].*$').Match($Log)
	if ($match.Success) {
		return $match.Value.Trim()
	}
	return $null
}

function Invoke-VerifyServerPair {
	<# Boot login + world together with --run-seconds and wait for both to exit on their own. Returns
	world/login exit codes and logs, and timed_out. #>
	param(
		[Parameter(Mandatory)][string]$Directory,
		[Parameter(Mandatory)][string]$WorldExe,
		[Parameter(Mandatory)][string]$LoginExe,
		[double]$RunSeconds = 2,
		[string[]]$WorldArguments = @(),
		[string[]]$LoginArguments = @(),
		[int]$TimeoutSeconds = $script:verify_boot_timeout_seconds
	)
	$seconds = [string]$RunSeconds
	$world = Start-VerifyServer -Exe $WorldExe -Directory $Directory -LogName 'worldserver.log' -Arguments (@('--run-seconds', $seconds) + $WorldArguments)
	$login = Start-VerifyServer -Exe $LoginExe -Directory $Directory -LogName 'loginserver.log' -Arguments (@('--run-seconds', $seconds) + $LoginArguments)
	$finished = Wait-VerifyExit -Processes @($world, $login) -TimeoutSeconds ($TimeoutSeconds + [int][math]::Ceiling($RunSeconds))
	return [pscustomobject]@{
		timed_out  = -not $finished
		world_exit = $world.ExitCode
		login_exit = $login.ExitCode
		world_log  = Read-VerifyLog (Join-Path $Directory 'worldserver.log')
		login_log  = Read-VerifyLog (Join-Path $Directory 'loginserver.log')
	}
}

function Invoke-VerifyServerPairUntilServing {
	<# For a build without --run-seconds (Release compiles it out with DEF_CLAUDE_TESTING): boot login + world,
	wait until both log their listening line, keep them up -HoldSeconds, then stop them. Same result shape as
	Invoke-VerifyServerPair; the exit codes are those of a forced stop, so callers judge the logs only. #>
	param(
		[Parameter(Mandatory)][string]$Directory,
		[Parameter(Mandatory)][string]$WorldExe,
		[Parameter(Mandatory)][string]$LoginExe,
		[Parameter(Mandatory)][int]$WorldPort,
		[Parameter(Mandatory)][int]$LoginPort,
		[double]$HoldSeconds = 2,
		[int]$TimeoutSeconds = $script:verify_boot_timeout_seconds
	)
	$world = Start-VerifyServer -Exe $WorldExe -Directory $Directory -LogName 'worldserver.log'
	$login = Start-VerifyServer -Exe $LoginExe -Directory $Directory -LogName 'loginserver.log'
	$pair = @($world, $login)
	$waits = @(
		@((Join-Path $Directory 'worldserver.log'), ($script:verify_world_listening -f $WorldPort)),
		@((Join-Path $Directory 'loginserver.log'), ($script:verify_login_listening -f $LoginPort))
	)
	# One deadline for both waits, as the Debug path has one bound for the whole run.
	$deadline = (Get-Date).AddSeconds($TimeoutSeconds)
	$state = 'found'
	foreach ($wait in $waits) {
		$left = [int][math]::Max(1, ($deadline - (Get-Date)).TotalSeconds)
		$state = Wait-VerifyLogLine -LogFile $wait[0] -Pattern ([regex]::Escape($wait[1])) -Processes $pair -TimeoutSeconds $left
		if ($state -ne 'found') {
			break
		}
	}
	# A server that dies during the hold has already logged its listening line, so the hold watches the processes.
	$died = $false
	if ($state -eq 'found') {
		$hold_end = (Get-Date).AddSeconds($HoldSeconds)
		while (-not $died -and (Get-Date) -lt $hold_end) {
			$died = ($world.HasExited -or $login.HasExited)
			Start-Sleep -Milliseconds $script:verify_poll_milliseconds
		}
		$died = ($died -or $world.HasExited -or $login.HasExited)
	}
	Stop-VerifyServers
	return [pscustomobject]@{
		timed_out  = ($state -eq 'timeout')
		wait_state = $state
		died       = $died
		world_exit = $world.ExitCode
		login_exit = $login.ExitCode
		world_log  = Read-VerifyLog (Join-Path $Directory 'worldserver.log')
		login_log  = Read-VerifyLog (Join-Path $Directory 'loginserver.log')
	}
}

function Invoke-VerifyServerAlone {
	<# Boot ONE server and wait for it to exit (a refusal exits at once; a boot runs --run-seconds).
	Returns exit code, log and timed_out. #>
	param(
		[Parameter(Mandatory)][string]$Directory,
		[Parameter(Mandatory)][string]$Exe,
		[Parameter(Mandatory)][string]$LogName,
		[string[]]$Arguments = @(),
		[int]$TimeoutSeconds = $script:verify_boot_timeout_seconds
	)
	$process = Start-VerifyServer -Exe $Exe -Directory $Directory -LogName $LogName -Arguments $Arguments
	$finished = Wait-VerifyExit -Processes @($process) -TimeoutSeconds $TimeoutSeconds
	return [pscustomobject]@{
		timed_out = -not $finished
		exit      = $process.ExitCode
		log       = Read-VerifyLog (Join-Path $Directory $LogName)
	}
}

function Invoke-VerifyScalar {
	<# One value from one query (the first column of the first row), or $null. #>
	param(
		[Parameter(Mandatory)][string]$Query,
		[string]$Schema,
		[hashtable]$Connection
	)
	$lines = @(Invoke-HbMysql -Query $Query -Schema $Schema -Connection $Connection)
	if ($lines.Count -eq 0) {
		return $null
	}
	return ($lines[0] -split "`t")[0]
}

function Test-VerifySchemaExists([string]$Name, [hashtable]$Connection) {
	$found = Invoke-VerifyScalar -Connection $Connection -Query "SELECT COUNT(*) FROM information_schema.SCHEMATA WHERE SCHEMA_NAME = '$Name'"
	return ([int]$found -eq 1)
}

function Get-VerifyLeadingComments([string]$Path) {
	<# The run of blank / -- lines at the very top of a migration file, as the loader's parse_header reads it. #>
	$leading = @()
	foreach ($line in ((Get-Content -LiteralPath $Path -Raw -Encoding UTF8) -split "`r?`n")) {
		$trimmed = $line.Trim()
		if ($trimmed -eq '') {
			continue
		}
		if (-not $trimmed.StartsWith('--')) {
			break
		}
		$leading += $trimmed
	}
	return ($leading -join "`n")
}

function Get-VerifyDataMigrationIds([string]$DataDirectory) {
	<# The data migration ids a FRESH schema runs: the newest -- baseline file onward. #>
	$data = @()
	if (Test-Path -LiteralPath $DataDirectory) {
		$data = @(Get-ChildItem -LiteralPath $DataDirectory -Filter '*.sql' | Sort-Object Name)
	}
	$first = 0
	for ($index = 0; $index -lt $data.Count; $index++) {
		if ((Get-VerifyLeadingComments $data[$index].FullName) -match '(?m)^--\s*baseline\s*$') {
			$first = $index
		}
	}
	$ids = @()
	for ($index = $first; $index -lt $data.Count; $index++) {
		$ids += $data[$index].BaseName
	}
	return , $ids
}

$script:verify_expected_collation = 'utf8mb4_0900_bin'
$script:verify_expected_channel = 'DEV'

function Get-VerifySchemaProblem {
	<# What a schema built from the model must hold (c2_contract.md sect. 1.3, 3.2, 4.1): the default
	collation, the environment stamp, no retired schema_migrations table, and exactly the expected data
	migrations recorded in Schemata's history. $null when it holds, else the first problem. #>
	param(
		[Parameter(Mandatory)][string]$Schema,
		[string[]]$DataIds = @(),
		[Parameter(Mandatory)][hashtable]$Connection
	)
	$collation = Invoke-VerifyScalar -Connection $Connection -Query "SELECT DEFAULT_COLLATION_NAME FROM information_schema.SCHEMATA WHERE SCHEMA_NAME = '$Schema'"
	if ($null -eq $collation) {
		return "$Schema does not exist"
	}
	if ($collation -ne $script:verify_expected_collation) {
		return "$Schema default collation is $collation, expected $($script:verify_expected_collation)"
	}

	$stamp = @(Invoke-HbMysql -Schema $Schema -Connection $Connection -Query 'SELECT id, channel, created_at FROM database_environment ORDER BY id')
	if ($stamp.Count -ne 1) {
		return "$Schema database_environment holds $($stamp.Count) row(s), expected 1"
	}
	$fields = $stamp[0] -split "`t"
	if ($fields[0] -ne '1' -or $fields[1] -ne $script:verify_expected_channel -or [int64]$fields[2] -le 0) {
		return "$Schema environment stamp is ($($stamp[0] -replace "`t", ', ')), expected (1, $($script:verify_expected_channel), <unix seconds>)"
	}

	$retired = Invoke-VerifyScalar -Connection $Connection -Query ("SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA = '$Schema' AND TABLE_NAME = 'schema_migrations'")
	if ([int]$retired -ne 0) {
		return "$Schema still holds the retired schema_migrations table (HB-0227)"
	}

	$applied = @(Get-VerifyAppliedDataMigrations -Schema $Schema -Connection $Connection)
	$expected = @($DataIds | Sort-Object)
	if (($applied -join ',') -ne ($expected -join ',')) {
		return "$Schema records data migration(s) [$($applied -join ', ')], expected [$($expected -join ', ')]"
	}
	return $null
}

function Get-VerifyAppliedDataMigrations {
	<# The data migration ids Schemata's history records as applied in a schema (none when it has no
	history table yet). #>
	param(
		[Parameter(Mandatory)][string]$Schema,
		[Parameter(Mandatory)][hashtable]$Connection
	)
	$table = Invoke-VerifyScalar -Connection $Connection -Query ("SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA = '$Schema' " +
		"AND TABLE_NAME = '__schemata_migrations'")
	if ([int]$table -eq 0) {
		return @()
	}
	return @(Invoke-HbMysql -Schema $Schema -Connection $Connection -Query 'SELECT id FROM __schemata_migrations ORDER BY id')
}

function Get-VerifySeedHeader {
	<# The content hash a fresh <kind> database must hold: the '-- content sha256:' of the NEWEST data migration
	   from the newest -- baseline onward (HB-0331). A data migration after the baseline changes the content, so it
	   states the hash after it; one that states none yields a null content_sha256 naming that file. #>
	param(
		[Parameter(Mandatory)][string]$DataDirectory
	)
	$baseline = $null
	foreach ($file in @(Get-ChildItem -LiteralPath $DataDirectory -Filter '*.sql' | Sort-Object Name)) {
		$head = @(Get-Content -LiteralPath $file.FullName -TotalCount 40 -Encoding UTF8)
		$leading = @()
		foreach ($line in $head) {
			$trimmed = $line.Trim()
			if ($trimmed -eq '') {
				continue
			}
			if (-not $trimmed.StartsWith('--')) {
				break
			}
			$leading += $trimmed
		}
		$is_baseline = [bool]($leading -match '^--\s*baseline\s*$')
		if (-not $is_baseline -and $null -eq $baseline) {
			continue
		}
		$hash = $null
		foreach ($line in $leading) {
			if ($line -match '^--\s*content sha256:\s*([0-9a-f]{64})\s*$') {
				$hash = $Matches[1]
			}
		}
		$baseline = [pscustomobject]@{ file = $file; id = $file.BaseName; content_sha256 = $hash }
	}
	return $baseline
}
