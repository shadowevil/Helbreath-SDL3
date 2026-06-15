# move_protocol_verify.ps1 - Phase P5 end-to-end test: networked, server-authoritative movement.
#
# Stands up the login + world servers against a fresh shared database, seeds an account + character
# with handoff_probe, then launches the real game client through the enter-game flow with the
# "automove+" prefix so the in-world screen auto-paths a short walk right after spawning:
#   --start-screen automove+charselect-test:enter,<account>,<password>,<character>
#
# The client runs in REAL TIME (no --frames) for a few seconds so its step cadence matches wall clock
# and the server's anti-speedhack floor is exercised correctly (a frame-limited capture would advance
# the simulation faster than real time and trip that floor). We then assert the server ACCEPTED the
# predicted steps (move ok) with NO rejects, and the client logged the steps without a snap-back.
#
# Debug/testing build only.

param(
	[ValidateSet('Debug')][string]$Configuration = 'Debug',
	[int]$RunSeconds = 11,
	[string]$MSBuild = 'C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe'
)

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$platform = 'x64'
$binDir = Join-Path $repoRoot ("build\bin\{0}\{1}" -f $platform, $Configuration.ToLower())
$assets = Join-Path $repoRoot 'assets'
$serverDir = Join-Path $repoRoot 'build\movetest'
$runClient = Join-Path $repoRoot 'run\client'
$world = Join-Path $binDir 'worldserver.exe'
$login = Join-Path $binDir 'loginserver.exe'
$probe = Join-Path $binDir 'handoff_probe.exe'
$client = Join-Path $binDir 'client.exe'

$account = 'probe'
$password = 'probe123'
$character = 'probehero'

function Fail([string]$message) {
	Write-Output "FAIL: $message"
	exit 1
}

Write-Output "[1/6] building servers + probe + client ($Configuration)"
foreach ($proj in @('server\server.vcxproj', 'loginserver\loginserver.vcxproj',
		'tools\handoff_probe\handoff_probe.vcxproj', 'client\client.vcxproj')) {
	& $MSBuild (Join-Path $repoRoot "projects\$proj") `
		/p:Configuration=$Configuration /p:Platform=$platform "/p:SolutionDir=$repoRoot\" /m /v:minimal /nologo
	if ($LASTEXITCODE -ne 0) { Fail "build failed: $proj" }
}

Write-Output '[2/6] preparing server run directory + databases'
if (Test-Path $serverDir) { Remove-Item $serverDir -Recurse -Force }
New-Item -ItemType Directory -Force $serverDir | Out-Null
# stage the server's OWN assets (db migrations + its own .map copy) into the throwaway run dir,
# exactly as the real run/server deploy does - the server reads db + maps from here (assets_dir).
& (Join-Path $PSScriptRoot 'deploy_assets.ps1') -Side server -Dest $serverDir | Out-Null
$loginConfig = [ordered]@{
	bind_address = '127.0.0.1'; port = 18100; max_connections = 10
	password_pepper = '00112233445566778899aabbccddeeff'
	databases = [ordered]@{ player = 'data/player.db' }
	assets_dir = $serverDir; world_address = '127.0.0.1'; world_interserver_port = 18301; world_game_port = 18201
}
$worldConfig = [ordered]@{
	bind_address = '127.0.0.1'; port = 18201; interserver_port = 18301; max_players = 50
	databases = [ordered]@{ player = 'data/player.db'; gamedata = 'data/gamedata.db'; world = 'data/world.db' }
	assets_dir = $serverDir
}
Set-Content (Join-Path $serverDir 'loginserver.json') ($loginConfig | ConvertTo-Json) -Encoding utf8
Set-Content (Join-Path $serverDir 'worldserver.json') ($worldConfig | ConvertTo-Json) -Encoding utf8
Push-Location $serverDir
try { $saved = $ErrorActionPreference; $ErrorActionPreference = 'Continue'; & $world --self-test 2>&1 | Out-Null; $ErrorActionPreference = $saved }
finally { Pop-Location }

Write-Output '[3/6] starting servers'
$worldProc = $null; $loginProc = $null; $clientProc = $null
$probeExit = 1
try {
	$worldProc = Start-Process -FilePath $world -ArgumentList '--run-seconds', '60' -WorkingDirectory $serverDir -PassThru -WindowStyle Hidden
	$loginProc = Start-Process -FilePath $login -ArgumentList '--run-seconds', '60' -WorkingDirectory $serverDir -PassThru -WindowStyle Hidden
	Start-Sleep -Seconds 2

	Write-Output '[4/6] seeding account + character via handoff_probe'
	Push-Location $serverDir
	try { $saved = $ErrorActionPreference; $ErrorActionPreference = 'Continue'; & $probe 2>&1 | Out-Null; $probeExit = $LASTEXITCODE; $ErrorActionPreference = $saved }
	finally { Pop-Location }

	Write-Output "[5/6] running the client through enter + auto-move (real time, ${RunSeconds}s)"
	$spec = "automove+charselect-test:enter,$account,$password,$character"
	$clientProc = Start-Process -FilePath $client -ArgumentList '--start-screen', $spec `
		-WorkingDirectory $runClient -PassThru -WindowStyle Hidden
	Start-Sleep -Seconds $RunSeconds
}
finally {
	foreach ($proc in @($clientProc, $loginProc, $worldProc)) {
		if ($null -ne $proc) { try { Stop-Process -Id $proc.Id -Force -ErrorAction Stop } catch {} }
	}
}

Write-Output '[6/6] checking results'
if ($probeExit -ne 0) { Fail "handoff_probe failed to seed the account/character (exit $probeExit)" }

$clientLog = Get-Content (Join-Path $runClient 'client.log') -Raw -ErrorAction SilentlyContinue
$worldLog = Get-Content (Join-Path $serverDir 'worldserver.log') -Raw -ErrorAction SilentlyContinue
if ([string]::IsNullOrEmpty($clientLog)) { Fail 'no client log produced' }
if ([string]::IsNullOrEmpty($worldLog)) { Fail 'no world server log produced' }

if ($clientLog -notmatch 'entered world') { Fail 'client did not enter the world' }

$serverOk = ([regex]::Matches($worldLog, 'move ok:')).Count
$serverReject = ([regex]::Matches($worldLog, 'move reject:')).Count
$clientReject = ([regex]::Matches($clientLog, 'move rejected by server')).Count

Write-Output "  server accepted moves : $serverOk"
Write-Output "  server rejected moves : $serverReject"
Write-Output "  client snap-backs     : $clientReject"

if ($serverOk -lt 3) { Fail "expected several accepted steps, saw $serverOk" }
if ($serverReject -ne 0) { Fail "server rejected $serverReject step(s) - movement model disagrees" }
if ($clientReject -ne 0) { Fail "client was snapped back $clientReject time(s)" }

Write-Output "PASS: client entered and walked $serverOk server-validated tiles with no rejects"
exit 0
