# load_measure.ps1 - how the world server's latency grows with the number of connected players.
#
# Stands up an isolated login + world pair against its own MySQL schemas (never the dev pair's ports or
# schemas), then for each bot count runs load_probe: N headless clients that log in, idle while probing
# the server clock, then walk while probing. New characters all spawn at the map's start point, so the
# bots stand together - the crowded case, where every step is broadcast to everyone. load_probe logs the
# spawn spread so that is checked, not assumed. Per run this records the probe and step round trips, the
# messages the bots received per second, the world server's CPU over each phase and its tick-hitch
# warnings; the ladder is written to build/loadtest_results/results-[<label>-]<config>.txt (+ .csv),
# outside build/loadtest so -Fresh keeps earlier runs.
#
# ON MYSQL (plan sect. 7). One invocation owns hb_verify_load_<UTC stamp>_{world,player,gamedata}: built cold by
# the first bot count's pair, reused by every later count (the bots' accounts accumulate across the
# ladder, as they did in the old hb_player), and dropped at the end, on failure too. Every hb_verify_ schema
# older than 24 h is swept first. There is no one-shot "migrate first" boot: the two servers start
# TOGETHER (the world waits for player, which the login server ensures), and the old "world first, then
# login" order would deadlock. -Fresh re-stages the run directory; the schemas are always fresh.
#
# The login server runs the WORLD'S configuration by default. It used to run Release always (its PBKDF2
# path is not what is measured, and a Debug one makes a large ramp crawl), but the inter-server link now
# refuses a peer whose hb_schema library hash differs, and Debug and Release hash differently by design -
# so a Debug world measures beside a Debug login. -LoginConfiguration overrides it; a mismatched pair
# fails at the link check below rather than half-running. The WORLD server's configuration is the
# variable - measure both (.claude/docs/performance_measurement.md). load_probe is Debug-only
# (DEF_CLAUDE_TESTING). Nothing is built here: build server + loginserver (the configs needed) and
# load_probe (Debug) first.
#
# The world server runs at HIGH priority. The bots share its machine and spin up to eight cores; a dedicated
# server would have its core to itself, and without this the measurement partly times the scheduler.
#
#   load_measure.ps1 [-WorldConfiguration Release|Debug] [-LoginConfiguration Release|Debug] [-Bots 5,25,100]
#                    [-IdleSeconds 20] [-WalkSeconds 20] [-Fresh] [-WorldExe <exe> -LoginExe <exe> -ProbeExe <exe> -Label <name>]

param(
	[ValidateSet('Debug', 'Release')][string]$WorldConfiguration = 'Release',
	# defaults to -WorldConfiguration: the link refuses a login whose hb_schema hash differs from the world's
	[ValidateSet('', 'Debug', 'Release')][string]$LoginConfiguration = '',
	[int[]]$Bots = @(5, 25, 100, 250, 500, 1000),
	[int]$IdleSeconds = 20,
	[int]$WalkSeconds = 20,
	# ceiling on the walk home before measuring; a large crowd leaving a stacked spawn needs the time
	[int]$SpreadSeconds = 180,
	[switch]$Fresh,
	# an explicit world server exe (e.g. a saved pre-change copy for a before/after), and the label its
	# results are filed under; both default to the build output of -WorldConfiguration
	[string]$WorldExe = '',
	# the login exe to pair with a saved -WorldExe: it must come from the same source state, or the link's
	# hb_schema hash check refuses it
	[string]$LoginExe = '',
	# a saved load_probe copy, so both arms of a before/after use one probe even if a build relinks it
	[string]$ProbeExe = '',
	[string]$Label = ''
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'verify_servers.ps1')
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$buildBin = Join-Path $repoRoot 'build\bin\x64'
$world = if ($WorldExe) { (Resolve-Path $WorldExe).Path } else { Join-Path $buildBin ('{0}\worldserver.exe' -f $WorldConfiguration.ToLower()) }
$runLabel = if ($Label) { "$Label ($WorldConfiguration)" } else { $WorldConfiguration }
# the configuration is always in the file name, so a Release and a Debug run under one label never collide
$resultsStem = if ($Label) { "$Label-$WorldConfiguration" } else { $WorldConfiguration }
if (-not $LoginConfiguration) { $LoginConfiguration = $WorldConfiguration }
$login = if ($LoginExe) { (Resolve-Path $LoginExe).Path } else { Join-Path $buildBin ('{0}\loginserver.exe' -f $LoginConfiguration.ToLower()) }
$probe = if ($ProbeExe) { (Resolve-Path $ProbeExe).Path } else { Join-Path $buildBin 'debug\load_probe.exe' }
$testDir = Join-Path $repoRoot 'build\loadtest'
# outside $testDir, so -Fresh never wipes an earlier run's results
$resultsDir = Join-Path $repoRoot 'build\loadtest_results'

# PORTS THAT MISS THE DEV PAIR (12100 / 12201 / 12301) AND handoff_verify (12194 / 12294 / 12394), so this
# runs beside either. A test that silently retargets the live servers is worse than one that fails (bug 0011).
$loginPort = 12196
$worldGamePort = 12296
$worldInterserverPort = 12396
$maxPlayers = 2000
$serverBackstopSeconds = 3600 # the servers' own --run-seconds, so a crashed script never leaves them up
$pollMilliseconds = 200
$exitWaitMilliseconds = 5000
# the login server dials the world once both listen; the hello round trip is immediate
$linkTimeoutSeconds = 30
# CPU is read from a sampled time series, trimmed at both ends of each phase so a sample straddling a
# phase boundary (the probe's own start-up, the ramp's tail) never lands in the wrong phase
$phaseTrimSeconds = 0.5

function Fail([string]$message) {
	throw $message
}

# Average CPU (percent of ONE core) between two points of the run, from the sampled series.
function Get-CpuPercent($samples, [double]$from, [double]$to) {
	$first = $null
	$last = $null
	foreach ($sample in $samples) {
		if ($null -eq $first -and $sample[0] -ge $from) { $first = $sample }
		if ($sample[0] -le $to) { $last = $sample }
	}
	if ($null -eq $first -or $null -eq $last -or $last[0] -le $first[0]) { return 'n/a' }
	return '{0:N1}' -f ((($last[1] - $first[1]) / ($last[0] - $first[0])) * 100)
}

$exitCode = 1
$connection = $null
$names = $null
try {
	foreach ($exe in @($world, $login, $probe)) {
		if (-not (Test-Path $exe)) { Fail "missing $exe - build it first" }
	}

	$connection = Get-HbDbConnection
	Remove-StaleVerifySchemas -OlderThanHours 24 -Connection $connection | ForEach-Object { Write-Output "setup: $_" }
	$names = New-VerifySchemaNames -Script load
	Write-Output "setup: schemas $($names.world), _player, _gamedata (login $LoginConfiguration)"

	if ($Fresh -and (Test-Path $testDir)) { Remove-Item $testDir -Recurse -Force -Confirm:$false }
	# deploy_assets is incremental, so staging every run only copies what changed (and brings the DLLs)
	Write-Output 'setup: staging server assets into build\loadtest'
	New-Item -ItemType Directory -Force $testDir | Out-Null
	& (Join-Path $PSScriptRoot 'deploy_assets.ps1') -Side server -Dest $testDir | Out-Null

	$loginSettings = [ordered]@{
		bind_address           = '127.0.0.1'
		port                   = $loginPort
		max_connections        = $maxPlayers
		password_pepper        = '00112233445566778899aabbccddeeff'
		assets_dir             = $testDir
		world_address          = '127.0.0.1'
		world_interserver_port = $worldInterserverPort
		world_game_port        = $worldGamePort
	}
	$worldSettings = [ordered]@{
		bind_address     = '127.0.0.1'
		port             = $worldGamePort
		interserver_port = $worldInterserverPort
		max_players      = $maxPlayers
		assets_dir       = $testDir
	}
	Write-VerifyServerConfig -Path (Join-Path $testDir 'loginserver.json') -Settings $loginSettings -Names $names -Connection $connection
	Write-VerifyServerConfig -Path (Join-Path $testDir 'worldserver.json') -Settings $worldSettings -Names $names -Connection $connection

	$rows = @()
	foreach ($count in $Bots) {
		Write-Output ("[bots {0}] world {1}, login {2}" -f $count, $runLabel, $LoginConfiguration)
		$outFile = Join-Path $testDir 'load_probe.stdout.txt'
		$errFile = Join-Path $testDir 'load_probe.stderr.txt'
		Remove-Item $outFile, $errFile -ErrorAction SilentlyContinue

		$worldProc = $null
		$loginProc = $null
		$probeProc = $null
		$samples = New-Object System.Collections.Generic.List[object]
		try {
			# BOTH TOGETHER: each server waits (bounded) for the other's schemas, so neither listens until
			# both have ensured theirs. Start-VerifyServer deletes each log first, so a stale line from the
			# previous count can never satisfy a wait.
			$worldLogFile = Join-Path $testDir 'worldserver.log'
			$loginLogFile = Join-Path $testDir 'loginserver.log'
			$started = Get-Date
			$worldProc = Start-VerifyServer -Exe $world -Directory $testDir -LogName 'worldserver.log' -Arguments @('--run-seconds', $serverBackstopSeconds)
			$loginProc = Start-VerifyServer -Exe $login -Directory $testDir -LogName 'loginserver.log' -Arguments @('--run-seconds', $serverBackstopSeconds)
			$both = @($worldProc, $loginProc)
			$waits = @(
				@('world', $worldLogFile, [regex]::Escape(($script:verify_world_listening -f $worldGamePort))),
				@('login', $loginLogFile, [regex]::Escape(($script:verify_login_listening -f $loginPort)))
			)
			foreach ($wait in $waits) {
				$state = Wait-VerifyLogLine -LogFile $wait[1] -Pattern $wait[2] -Processes $both
				if ($state -ne 'found') {
					Fail "the $($wait[0]) server did not serve ($state) - see $($wait[1]); first ERROR: $(Get-VerifyFirstError (Read-VerifyLog $wait[1]))"
				}
			}
			$worldProc.PriorityClass = [Diagnostics.ProcessPriorityClass]::High
			$state = Wait-VerifyLogLine -LogFile $worldLogFile -Pattern ([regex]::Escape($script:verify_link_verified)) -Processes $both -TimeoutSeconds $linkTimeoutSeconds
			if ($state -ne 'found') {
				$mismatch = @(Select-String -LiteralPath $worldLogFile, $loginLogFile -Pattern ([regex]::Escape($script:verify_link_mismatch)) -ErrorAction SilentlyContinue)
				if ($mismatch.Count -gt 0) { Fail "the inter-server link was refused (world $WorldConfiguration, login $LoginConfiguration): $($mismatch[0].Line.Trim())" }
				Fail "the inter-server link never verified ($state within $linkTimeoutSeconds s)"
			}
			Write-Output ("  pair serving, link verified, after {0:N1} s" -f ((Get-Date) - $started).TotalSeconds)

			$probeArgs = @('--login-port', $loginPort, '--bots', $count, '--idle-seconds', $IdleSeconds,
				'--walk-seconds', $WalkSeconds, '--spread-seconds', $SpreadSeconds)
			$stopwatch = [Diagnostics.Stopwatch]::StartNew()
			$probeProc = Start-Process -FilePath $probe -ArgumentList $probeArgs -WorkingDirectory $testDir `
				-PassThru -NoNewWindow -RedirectStandardOutput $outFile -RedirectStandardError $errFile
			$null = $probeProc.Handle # cache the handle now, or ExitCode reads back empty once the process is gone
			while (-not $probeProc.HasExited) {
				$worldProc.Refresh()
				$samples.Add(@($stopwatch.Elapsed.TotalSeconds, $worldProc.TotalProcessorTime.TotalSeconds))
				Start-Sleep -Milliseconds $pollMilliseconds
			}
			$probeProc.WaitForExit()
		}
		finally {
			if ($null -ne $probeProc -and -not $probeProc.HasExited) {
				try { Stop-Process -Id $probeProc.Id -Force -ErrorAction Stop } catch {}
				$probeProc.WaitForExit($exitWaitMilliseconds) | Out-Null
			}
			Stop-VerifyServers
		}

		$text = ''
		foreach ($file in @($outFile, $errFile)) {
			if (Test-Path $file) { $text += (Get-Content $file -Raw -ErrorAction SilentlyContinue) + "`n" }
		}
		$worldLog = Get-Content (Join-Path $testDir 'worldserver.log') -ErrorAction SilentlyContinue
		$hitchCount = 0
		$hitchMax = 0
		foreach ($line in $worldLog) {
			if ($line -match 'tick hitch - (\d+) ms') {
				$hitchCount++
				$hitchMax = [math]::Max($hitchMax, [int]$Matches[1])
			}
		}
		# the timed phases start after login AND the spread, and load_probe logs exactly when, from its own start
		$measureStart = $null
		if ($text -match 'PHASE idle begin at ([\d.]+) s') { $measureStart = [double]$Matches[1] }
		$entered = if ($text -match 'load: (\d+) of (\d+) bot\(s\) entered the world in ([\d.]+) s') { "$($Matches[1])/$($Matches[2]) in $($Matches[3])s" } else { 'unknown' }
		$spread = if ($text -match 'load: spawn spread (.+)') { $Matches[1].Trim() } else { 'unknown' }
		$homes = if ($text -match 'load: crowd: (.+)') { $Matches[1].Trim() } else { 'unknown' }
		$spreadResult = if ($text -match 'load: spread ended (.+)') { $Matches[1].Trim() } else { 'unknown' }
		Write-Output ("  entered {0}; spawn spread {1}; load_probe exit {2}; world tick hitches over the whole run (login + spread included): {3} (max {4} ms)" -f `
			$entered, $spread, $probeProc.ExitCode, $hitchCount, $hitchMax)
		Write-Output "  homes: $homes"
		Write-Output "  spread: $spreadResult"
		foreach ($line in ($text -split "`n" | Where-Object { $_ -match 'load: (spread steps|cannot)' })) { Write-Output "  $($line.Trim())" }

		$windows = @{}
		if ($null -ne $measureStart) {
			$windows['idle'] = @(($measureStart + $phaseTrimSeconds), ($measureStart + $IdleSeconds - $phaseTrimSeconds))
			$windows['walk'] = @(($measureStart + $IdleSeconds + $phaseTrimSeconds),
				($measureStart + $IdleSeconds + $WalkSeconds - $phaseTrimSeconds))
		}
		foreach ($match in [regex]::Matches($text, 'RESULT (.+)')) {
			$fields = @{}
			foreach ($pair in ($match.Groups[1].Value.Trim() -split '\s+')) {
				$key, $value = $pair -split '=', 2
				$fields[$key] = $value
			}
			$phase = $fields['phase']
			$cpu = 'n/a'
			if ($windows.ContainsKey($phase)) { $cpu = Get-CpuPercent $samples $windows[$phase][0] $windows[$phase][1] }
			$rows += [pscustomobject]@{
				world         = $runLabel
				bots          = [int]$fields['bots']
				phase         = $phase
				alive         = [int]$fields['alive']
				threads       = $fields['threads']
				spawn_spread  = $spread
				probe_n       = $fields['probe_n']
				probe_p50     = $fields['probe_p50']
				probe_p90     = $fields['probe_p90']
				probe_p99     = $fields['probe_p99']
				probe_max     = $fields['probe_max']
				probe_lost    = $fields['probe_lost']
				step_n        = $fields['step_n']
				step_p50      = $fields['step_p50']
				step_p90      = $fields['step_p90']
				step_p99      = $fields['step_p99']
				step_max      = $fields['step_max']
				step_lost     = $fields['step_lost']
				rejects       = $fields['rejects']
				msgs_in_per_s = $fields['msgs_in_per_s']
				world_cpu     = $cpu
				loop_mean     = $fields['loop_mean_ms']
				loop_max      = $fields['loop_max_ms']
				hitches       = $hitchCount
				hitch_max     = $hitchMax
			}
		}
	}

	# a fixed-width table rather than Format-Table, whose -AutoSize sizes to the console and drops columns
	$format = '{0,5} {1,-5} {2,5} {3,9} {4,9} {5,9} {6,9} {7,8} {8,8} {9,8} {10,6} {11,9} {12,9} {13,7} {14,9} {15}'
	$lines = @($format -f 'bots', 'phase', 'alive', 'probe_p50', 'probe_p90', 'probe_p99', 'probe_max', 'step_p50',
		'step_p99', 'step_max', 'lost', 'msgs_in/s', 'world_cpu', 'hitches', 'loop_mean', 'rejects')
	foreach ($row in $rows) {
		$lost = [int]$row.probe_lost + [int]$row.step_lost
		$lines += $format -f $row.bots, $row.phase, $row.alive, $row.probe_p50, $row.probe_p90, $row.probe_p99,
			$row.probe_max, $row.step_p50, $row.step_p99, $row.step_max, $lost, $row.msgs_in_per_s, $row.world_cpu,
			$row.hitches, $row.loop_mean, $row.rejects
	}
	$lines = @("world server: $runLabel, login $LoginConfiguration (ms round trips; world_cpu = percent of one core; loop_mean = the probe's own worst mean pass, its measurement floor)") + $lines
	$lines | ForEach-Object { Write-Output $_ }
	New-Item -ItemType Directory -Force $resultsDir | Out-Null
	$resultsName = $resultsStem.ToLower()
	Set-Content (Join-Path $resultsDir "results-$resultsName.txt") $lines -Encoding utf8
	$rows | Export-Csv (Join-Path $resultsDir "results-$resultsName.csv") -NoTypeInformation -Encoding utf8
	Write-Output "results: $(Join-Path $resultsDir "results-$resultsName.txt")"
	$exitCode = 0
}
catch {
	Write-Output "FAIL: $($_.Exception.Message)"
}
finally {
	Stop-VerifyServers
	if ($null -ne $names) {
		try {
			Remove-VerifySchemas -Names $names.logistics, $names.gamedata, $names.player, $names.world -Connection $connection | ForEach-Object { Write-Output "setup: $_" }
		}
		catch {
			Write-Output "FAIL: could not drop this run's schemas: $($_.Exception.Message)"
			$exitCode = 1
		}
	}
}
exit $exitCode
