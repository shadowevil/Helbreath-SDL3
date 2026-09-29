# load_measure.ps1 - how the world server's latency grows with the number of connected players.
#
# Stands up an isolated login + world pair against its own database set under build/loadtest (never the
# dev pair's ports or databases), then for each bot count runs load_probe: N headless clients that log
# in, idle while probing the server clock, then walk while probing. New characters all spawn at the map's
# start point, so the bots stand together - the crowded case, where every step is broadcast to everyone.
# load_probe logs the spawn spread so that is checked, not assumed. Per run this records the probe and
# step round trips, the messages the bots received per second, the world server's CPU over each phase and
# its tick-hitch warnings; the ladder is written to build/loadtest_results/results-[<label>-]<config>.txt
# (+ .csv), outside build/loadtest so -Fresh keeps earlier runs.
#
# The login server always runs Release: its PBKDF2 path is not what is measured, and a Debug one makes a
# large ramp crawl. The WORLD server's configuration is the variable - measure both
# (.claude/docs/performance_measurement.md). load_probe is Debug-only (DEF_CLAUDE_TESTING). Nothing is
# built here: build server + loginserver (both configs as needed) and load_probe (Debug) first.
#
# The world server runs at HIGH priority. The bots share its machine and spin up to eight cores; a dedicated
# server would have its core to itself, and without this the measurement partly times the scheduler.
#
#   load_measure.ps1 [-WorldConfiguration Release|Debug] [-Bots 5,25,100] [-IdleSeconds 20] [-WalkSeconds 20] [-Fresh]

param(
	[ValidateSet('Debug', 'Release')][string]$WorldConfiguration = 'Release',
	[int[]]$Bots = @(5, 25, 100, 250, 500, 1000),
	[int]$IdleSeconds = 20,
	[int]$WalkSeconds = 20,
	# ceiling on the walk home before measuring; a large crowd leaving a stacked spawn needs the time
	[int]$SpreadSeconds = 180,
	[switch]$Fresh,
	# an explicit world server exe (e.g. a saved pre-change copy for a before/after), and the label its
	# results are filed under; both default to the build output of -WorldConfiguration
	[string]$WorldExe = '',
	[string]$Label = ''
)

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$buildBin = Join-Path $repoRoot 'build\bin\x64'
$world = if ($WorldExe) { (Resolve-Path $WorldExe).Path } else { Join-Path $buildBin ('{0}\worldserver.exe' -f $WorldConfiguration.ToLower()) }
$runLabel = if ($Label) { "$Label ($WorldConfiguration)" } else { $WorldConfiguration }
# the configuration is always in the file name, so a Release and a Debug run under one label never collide
$resultsStem = if ($Label) { "$Label-$WorldConfiguration" } else { $WorldConfiguration }
$login = Join-Path $buildBin 'release\loginserver.exe'
$probe = Join-Path $buildBin 'debug\load_probe.exe'
$migrator = Join-Path $buildBin 'debug\worldserver.exe'
$testDir = Join-Path $repoRoot 'build\loadtest'
# outside $testDir, so -Fresh never wipes an earlier run's results
$resultsDir = Join-Path $repoRoot 'build\loadtest_results'

# PORTS THAT MISS THE DEV PAIR (18100 / 18201 / 18301) AND handoff_verify (18194 / 18294 / 18394), so this
# runs beside either. A test that silently retargets the live servers is worse than one that fails (bug 0011).
$loginPort = 18196
$worldGamePort = 18296
$worldInterserverPort = 18396
$maxPlayers = 2000
$listenTimeoutSeconds = 60
$serverBackstopSeconds = 3600 # the servers' own --run-seconds, so a crashed script never leaves them up
$pollMilliseconds = 200
$exitWaitMilliseconds = 5000
# CPU is read from a sampled time series, trimmed at both ends of each phase so a sample straddling a
# phase boundary (the probe's own start-up, the ramp's tail) never lands in the wrong phase
$phaseTrimSeconds = 0.5

function Fail([string]$message) {
	Write-Output "FAIL: $message"
	exit 1
}

# Waits until a freshly started server logs that it is listening; fails if it exits or never gets there.
function Wait-Listening($proc, [string]$logFile, [string]$pattern) {
	$deadline = (Get-Date).AddSeconds($listenTimeoutSeconds)
	while ((Get-Date) -lt $deadline) {
		if ($proc.HasExited) { Fail "a server exited during startup - see $logFile" }
		if ((Test-Path $logFile) -and (Select-String -Path $logFile -Pattern $pattern -Quiet)) { return }
		Start-Sleep -Milliseconds $pollMilliseconds
	}
	Fail "no '$pattern' within $listenTimeoutSeconds s - see $logFile"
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

foreach ($exe in @($world, $login, $probe, $migrator)) {
	if (-not (Test-Path $exe)) { Fail "missing $exe - build it first" }
}

if ($Fresh -and (Test-Path $testDir)) { Remove-Item $testDir -Recurse -Force -Confirm:$false }
$needsSetup = -not (Test-Path (Join-Path $testDir 'data\player.db'))
if ($needsSetup) {
	Write-Output 'setup: staging server assets into build\loadtest'
	New-Item -ItemType Directory -Force $testDir | Out-Null
	& (Join-Path $PSScriptRoot 'deploy_assets.ps1') -Side server -Dest $testDir | Out-Null
}

$loginConfig = [ordered]@{
	bind_address           = '127.0.0.1'
	port                   = $loginPort
	max_connections        = $maxPlayers
	password_pepper        = '00112233445566778899aabbccddeeff'
	databases              = [ordered]@{ player = 'data/player.db' }
	assets_dir             = $testDir
	world_address          = '127.0.0.1'
	world_interserver_port = $worldInterserverPort
	world_game_port        = $worldGamePort
}
$worldConfig = [ordered]@{
	bind_address     = '127.0.0.1'
	port             = $worldGamePort
	interserver_port = $worldInterserverPort
	max_players      = $maxPlayers
	databases        = [ordered]@{ player = 'data/player.db'; gamedata = 'data/gamedata.db'; world = 'data/world.db' }
	assets_dir       = $testDir
}
Set-Content (Join-Path $testDir 'loginserver.json') ($loginConfig | ConvertTo-Json) -Encoding utf8
Set-Content (Join-Path $testDir 'worldserver.json') ($worldConfig | ConvertTo-Json) -Encoding utf8

if ($needsSetup) {
	# migrate once, single-threaded, so the two servers never race to create the databases
	Write-Output 'setup: migrating databases (one-shot)'
	Push-Location $testDir
	try {
		$saved = $ErrorActionPreference
		$ErrorActionPreference = 'Continue'
		& $migrator --self-test 2>&1 | Out-Null
		$ErrorActionPreference = $saved
	}
	finally {
		Pop-Location
	}
	if (-not (Test-Path (Join-Path $testDir 'data\player.db'))) { Fail 'one-shot migrate did not create player.db' }
}

$rows = @()
foreach ($count in $Bots) {
	Write-Output ("[bots {0}] world {1}, login Release" -f $count, $runLabel)
	$outFile = Join-Path $testDir 'load_probe.stdout.txt'
	$errFile = Join-Path $testDir 'load_probe.stderr.txt'
	Remove-Item $outFile, $errFile -ErrorAction SilentlyContinue

	$worldProc = $null
	$loginProc = $null
	$probeProc = $null
	$samples = New-Object System.Collections.Generic.List[object]
	try {
		# WORLD FIRST, THEN LOGIN, each only once it is listening. Started together, the login server died at
		# startup with "player.db: exec failed: database is locked" while the world was still opening the same
		# file (measured 2026-09-15: the first run of a ladder survived on timing, the second did not). Each
		# log is deleted first so a stale line from the previous run can never satisfy the wait.
		$worldLogFile = Join-Path $testDir 'worldserver.log'
		$loginLogFile = Join-Path $testDir 'loginserver.log'
		Remove-Item $worldLogFile, $loginLogFile -ErrorAction SilentlyContinue
		$worldProc = Start-Process -FilePath $world -ArgumentList '--run-seconds', $serverBackstopSeconds `
			-WorkingDirectory $testDir -PassThru -WindowStyle Hidden
		Wait-Listening $worldProc $worldLogFile 'game port listening'
		$worldProc.PriorityClass = [Diagnostics.ProcessPriorityClass]::High
		$loginProc = Start-Process -FilePath $login -ArgumentList '--run-seconds', $serverBackstopSeconds `
			-WorkingDirectory $testDir -PassThru -WindowStyle Hidden
		Wait-Listening $loginProc $loginLogFile 'login server listening'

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
		foreach ($proc in @($probeProc, $loginProc, $worldProc)) {
			if ($null -ne $proc -and -not $proc.HasExited) {
				try { Stop-Process -Id $proc.Id -Force -ErrorAction Stop } catch {}
				$proc.WaitForExit($exitWaitMilliseconds) | Out-Null
			}
		}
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
$lines = @("world server: $runLabel (ms round trips; world_cpu = percent of one core; loop_mean = the probe's own worst mean pass, its measurement floor)") + $lines
$lines | ForEach-Object { Write-Output $_ }
New-Item -ItemType Directory -Force $resultsDir | Out-Null
$resultsName = $resultsStem.ToLower()
Set-Content (Join-Path $resultsDir "results-$resultsName.txt") $lines -Encoding utf8
$rows | Export-Csv (Join-Path $resultsDir "results-$resultsName.csv") -NoTypeInformation -Encoding utf8
Write-Output "results: $(Join-Path $resultsDir "results-$resultsName.txt")"
exit 0
