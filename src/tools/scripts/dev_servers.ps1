# dev_servers.ps1 - keeps the login + world servers running for local play.
#
# Runs both servers against the persistent bin/server config + databases (so accounts/characters
# survive restarts), monitors them, and auto-restarts the pair whenever either exits - so you never
# have to relaunch them by hand. It runs COPIES of the freshly built binaries (copied into bin/server)
# rather than the build/bin originals, so a rebuild is never blocked by a running server. To deploy a
# new build, just restart this supervisor. Starting a fresh instance force-closes any prior supervisor
# (tracked via supervisor.pid) and any leftover servers first, so it always becomes the sole owner.
#
# Crash handling: a one-off exit is logged (with the dead server's last log lines) and the pair is
# restarted after a short backoff. A crash LOOP (3 exits within 30s) is treated as a real fault: the
# supervisor logs both servers' tails and exits, so the problem gets looked at instead of hammering a
# broken build. Everything is written to bin/server/supervisor.log.

param(
	[ValidateSet('Debug', 'Release')][string]$Configuration = 'Debug',
	[int]$CrashLoopCount = 3,
	[int]$CrashLoopWindowSeconds = 30,
	[int]$RestartBackoffSeconds = 2
)

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$binDir = Join-Path $repoRoot ("build\bin\x64\{0}" -f $Configuration.ToLower())
$serverDir = Join-Path $repoRoot 'bin\server'
$superLog = Join-Path $serverDir 'supervisor.log'
$pidFile = Join-Path $serverDir 'supervisor.pid'

function Log([string]$message) {
	$line = '[{0}] {1}' -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'), $message
	Add-Content -Path $superLog -Value $line
}

function TailLog([string]$name) {
	$path = Join-Path $serverDir "$name.log"
	if (Test-Path $path) { return ((Get-Content $path -Tail 15) -join "`n") }
	return "(no $name.log)"
}

# stage bin/server's OWN assets (db migrations + its own .map copy) so the servers (assets_dir=".")
# find db/ + maps/ even when this supervisor runs pre-built exes without an MSBuild deploy.
# Idempotent: deploy_assets only touches differences, so it is safe to run every start.
& (Join-Path $PSScriptRoot 'deploy_assets.ps1') -Side server -Dest $serverDir | Out-Null

# clean slate, in order:
#   1. a RIVAL SUPERVISOR: another running instance of this script would just resurrect the servers
#      we are about to kill (the two then crash-loop fighting over them). Each supervisor records its
#      own pid in supervisor.pid; on startup we read any prior pid and, if it is still a live
#      PowerShell host (a PID-reuse guard so we never kill an unrelated process that inherited the
#      number), force-close it so this instance becomes the sole owner.
#   2. the SERVERS: stop any worldserver/loginserver still running - an orphaned set left by a
#      supervisor that already exited, or the ones the rival we just killed had spawned.
if (Test-Path $pidFile) {
	$priorPid = 0
	$raw = (Get-Content $pidFile -Raw -ErrorAction SilentlyContinue)
	if ($raw -and [int]::TryParse($raw.Trim(), [ref]$priorPid) -and $priorPid -ne $PID) {
		$prior = Get-Process -Id $priorPid -ErrorAction SilentlyContinue
		if ($prior -and $prior.ProcessName -in @('powershell', 'pwsh')) {
			Log "stopping rival supervisor (pid $priorPid) so it cannot respawn the servers"
			Stop-Process -Id $priorPid -Force -ErrorAction SilentlyContinue
		}
	}
}
Set-Content -Path $pidFile -Value $PID -Encoding ascii

foreach ($name in 'worldserver', 'loginserver') {
	Get-Process -Name $name -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
}
Start-Sleep -Milliseconds 500

Log "supervisor starting (config $Configuration, bin $binDir)"

$crashTimes = New-Object System.Collections.Generic.List[datetime]
while ($true) {
	# deploy the latest build into bin/server, then run those copies (keeps build/bin unlocked)
	try {
		Copy-Item (Join-Path $binDir 'worldserver.exe') $serverDir -Force
		Copy-Item (Join-Path $binDir 'loginserver.exe') $serverDir -Force
	}
	catch {
		Log "could not copy server binaries: $($_.Exception.Message)"
		Start-Sleep -Seconds $RestartBackoffSeconds
		continue
	}

	# world first so the login server's interserver link finds it up
	$world = Start-Process -FilePath (Join-Path $serverDir 'worldserver.exe') -WorkingDirectory $serverDir -PassThru -WindowStyle Hidden
	Start-Sleep -Milliseconds 700
	$login = Start-Process -FilePath (Join-Path $serverDir 'loginserver.exe') -WorkingDirectory $serverDir -PassThru -WindowStyle Hidden
	Log ('servers up (world pid {0}, login pid {1})' -f $world.Id, $login.Id)

	while (-not $world.HasExited -and -not $login.HasExited) { Start-Sleep -Seconds 1 }

	$dead = if ($world.HasExited) { 'worldserver' } else { 'loginserver' }
	$code = if ($world.HasExited) { $world.ExitCode } else { $login.ExitCode }
	Log ("{0} exited (code {1}); last log:`n{2}" -f $dead, $code, (TailLog $dead))

	# stop the survivor so the pair restarts cleanly together
	foreach ($proc in @($world, $login)) {
		if (-not $proc.HasExited) { try { Stop-Process -Id $proc.Id -Force } catch {} }
	}

	$crashTimes.Add((Get-Date))
	$cutoff = (Get-Date).AddSeconds(-$CrashLoopWindowSeconds)
	$recent = @($crashTimes | Where-Object { $_ -ge $cutoff })
	$crashTimes = New-Object System.Collections.Generic.List[datetime]
	$recent | ForEach-Object { $crashTimes.Add($_) }
	if ($recent.Count -ge $CrashLoopCount) {
		Log ('CRASH-LOOP: {0} exits within {1}s - stopping so the fault can be reviewed' -f $recent.Count, $CrashLoopWindowSeconds)
		Log ("worldserver tail:`n{0}" -f (TailLog 'worldserver'))
		Log ("loginserver tail:`n{0}" -f (TailLog 'loginserver'))
		exit 1
	}

	Log "restarting in ${RestartBackoffSeconds}s..."
	Start-Sleep -Seconds $RestartBackoffSeconds
}
