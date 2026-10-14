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
#
# A REFUSED CONFIG (exit code 78: a syntax error, wrong type or out-of-range value in a server json or its
# .local.json override) is not restarted at all: the supervisor logs the server's "config REFUSED" lines
# and exits at the first one, since no restart can fix a file (HB-0262).
#
# MySQL (plan P4): both servers need the MySQL server named by the "database" block of
# bin/server/worldserver.json, and the three client DLLs deploy_assets copies into bin/server. Without
# either, both exit at once and the pair would crash-loop in ~6 s with nothing in this log to say why -
# so both are checked BEFORE anything is stopped or started, and MySQL again before every restart; a
# failure logs one clear line and exits. The two servers start together: each waits, bounded by
# database.ready_wait_seconds, for the other's schemas (login: world then gamedata; world: player), so
# neither listens until all three are ready and no start order is needed.
#
# -NoDeploy restarts the copies already in bin/server without copying the build over them: use it when
# build/bin holds another agent's unverified server build and the live pair must not pick it up.
#
# -AllowDestructiveSchema passes --allow-destructive-schema to the FIRST start only, for a boot that must drop
# columns (the DEV opt-in; the server keeps a __pd_ copy first). Restarts after that run without it.

param(
	[ValidateSet('Debug', 'Release')][string]$Configuration = 'Debug',
	[switch]$NoDeploy,
	[switch]$AllowDestructiveSchema,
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
# A server that refuses its config exits with this code (shared/util/config.h config_refused_exit_code).
$configRefusedExitCode = 78
. (Join-Path $PSScriptRoot 'server_config.ps1')

function Log([string]$message) {
	$line = '[{0}] {1}' -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'), $message
	Add-Content -Path $superLog -Value $line
}

function TailLog([string]$name) {
	$path = Join-Path $serverDir "$name.log"
	if (Test-Path $path) { return ((Get-Content $path -Tail 15) -join "`n") }
	return "(no $name.log)"
}

# The MySQL client runtime the servers load (deploy_assets.ps1 $serverRuntimeDlls).
$mysqlDlls = @('libmysql.dll', 'libssl-3-x64.dll', 'libcrypto-3-x64.dll')
$mysqlConnectTimeoutMilliseconds = 3000

# The host and port of the "database" block both servers read (the world's json names the same server).
function Get-DatabaseEndpoint {
	$endpoint = @{ host = '127.0.0.1'; port = 3306 }
	# comments allowed, and worldserver.local.json laid over it, as the servers read it (server_config.ps1).
	# A file that cannot be parsed keeps the defaults here: the server refuses it itself, with the line.
	$json = $null
	try {
		$json = Get-HbServerConfig -Path (Join-Path $serverDir 'worldserver.json')
	}
	catch {
		Log "could not read the database block: $($_.Exception.Message)"
	}
	if ($null -ne $json -and $json.PSObject.Properties.Name -contains 'database') {
		if ($json.database.host) { $endpoint.host = [string]$json.database.host }
		if ($json.database.port) { $endpoint.port = [int]$json.database.port }
	}
	return $endpoint
}

# True when a TCP connection to the MySQL port opens within the timeout (no credentials involved).
function Test-MySqlReachable($endpoint) {
	$client = New-Object System.Net.Sockets.TcpClient
	try {
		$attempt = $client.BeginConnect($endpoint.host, $endpoint.port, $null, $null)
		if (-not $attempt.AsyncWaitHandle.WaitOne($mysqlConnectTimeoutMilliseconds)) { return $false }
		$client.EndConnect($attempt)
		return $true
	}
	catch {
		return $false
	}
	finally {
		$client.Close()
	}
}

function Assert-MySqlReachable {
	$endpoint = Get-DatabaseEndpoint
	if (-not (Test-MySqlReachable $endpoint)) {
		Log ('MySQL NOT REACHABLE at {0}:{1} - start the MySQL service (or fix the "database" block of bin\server\worldserver.json); supervisor exiting without starting the servers' -f $endpoint.host, $endpoint.port)
		exit 1
	}
}

# stage bin/server's OWN assets (db migrations + its own .map copy + the MySQL DLLs) so the servers
# (assets_dir=".") find db/ + maps/ even when this supervisor runs pre-built exes without an MSBuild
# deploy. Idempotent: deploy_assets only touches differences, so it is safe to run every start.
& (Join-Path $PSScriptRoot 'deploy_assets.ps1') -Side server -Dest $serverDir | Out-Null

# Checked BEFORE the clean slate below, so a missing prerequisite never stops a working pair.
$missingDlls = @($mysqlDlls | Where-Object { -not (Test-Path (Join-Path $serverDir $_)) })
if ($missingDlls.Count -gt 0) {
	Log ('MySQL client DLL(s) missing from bin\server: {0} - run deploy_assets.ps1 -Side server -Dest bin\server; supervisor exiting without starting the servers' -f ($missingDlls -join ', '))
	exit 1
}
Assert-MySqlReachable

# clean slate, in order:
#   1. a RIVAL SUPERVISOR: another running instance of this script would just resurrect the servers
#      we are about to kill (the two then crash-loop fighting over them). Each supervisor records its
#      own pid in supervisor.pid; on startup we read any prior pid and, if it is still a live
#      PowerShell host (a PID-reuse guard so we never kill an unrelated process that inherited the
#      number), force-close it so this instance becomes the sole owner.
#   2. the SERVERS: stop any worldserver/loginserver still running FROM bin/server - an orphaned set
#      left by a supervisor that already exited, or the ones the rival we just killed had spawned.
#      Servers running from anywhere else (the *_verify.ps1 throwaway instances) are left alone.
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
	$ours = Join-Path $serverDir "$name.exe"
	Get-Process -Name $name -ErrorAction SilentlyContinue |
		Where-Object { $_.Path -and ($_.Path -ieq $ours) } |
		Stop-Process -Force -ErrorAction SilentlyContinue
}
Start-Sleep -Milliseconds 500

Log "supervisor starting (config $Configuration, bin $binDir)"

$crashTimes = New-Object System.Collections.Generic.List[datetime]
while ($true) {
	# deploy the latest build into bin/server, then run those copies (keeps build/bin unlocked)
	try {
		if (-not $NoDeploy) {
			Copy-Item (Join-Path $binDir 'worldserver.exe') $serverDir -Force
			Copy-Item (Join-Path $binDir 'loginserver.exe') $serverDir -Force
		}
	}
	catch {
		Log "could not copy server binaries: $($_.Exception.Message)"
		Start-Sleep -Seconds $RestartBackoffSeconds
		continue
	}

	# a MySQL that went away since the last start would otherwise turn into a crash loop
	Assert-MySqlReachable

	# together: each waits for the other's schemas, and the login server retries its link until the world answers
	$serverArgs = @{}
	if ($AllowDestructiveSchema) {
		$serverArgs = @{ ArgumentList = '--allow-destructive-schema' }
		Log 'this start allows destructive schema changes (--allow-destructive-schema)'
		$AllowDestructiveSchema = $false
	}
	$world = Start-Process -FilePath (Join-Path $serverDir 'worldserver.exe') -WorkingDirectory $serverDir -PassThru -WindowStyle Hidden @serverArgs
	$login = Start-Process -FilePath (Join-Path $serverDir 'loginserver.exe') -WorkingDirectory $serverDir -PassThru -WindowStyle Hidden @serverArgs
	Log ('servers up (world pid {0}, login pid {1})' -f $world.Id, $login.Id)

	while (-not $world.HasExited -and -not $login.HasExited) { Start-Sleep -Seconds 1 }

	$dead = if ($world.HasExited) { 'worldserver' } else { 'loginserver' }
	$code = if ($world.HasExited) { $world.ExitCode } else { $login.ExitCode }
	Log ("{0} exited (code {1}); last log:`n{2}" -f $dead, $code, (TailLog $dead))

	# stop the survivor so the pair restarts cleanly together
	foreach ($proc in @($world, $login)) {
		if (-not $proc.HasExited) { try { Stop-Process -Id $proc.Id -Force } catch {} }
	}

	# A refused config is not a crash: restarting cannot fix a file, so stop at once and say so (HB-0262).
	if ($code -eq $configRefusedExitCode) {
		Log ('CONFIG REFUSED: {0} would not start on its config files (bin\server\{0}.json / {0}.local.json) - see the "config REFUSED" lines above. Supervisor exiting WITHOUT restarting: fix the file, then start the supervisor again.' -f $dead)
		exit 1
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
