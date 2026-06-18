# move_npc_verify.ps1 - Phase P7 end-to-end test: server-driven NPC AI (spawn, wander, aggro, chase).
#
# Stands up login + world, seeds an account/character, then launches one real client that simply ENTERS
# and stands at the spawn point (no auto-move). The world spawns a few NPCs around that spawn: the near
# ones are inside aggro range and chase the standing player, the far ones wander near their own spawn.
# We assert the server spawned NPCs and acquired the player as a target (aggro -> chase), and that the
# client was streamed those NPCs (entity appeared) and saw them move (chase + wander steps).
# The client runs in REAL TIME (see move_protocol_verify for why). Debug/testing build only.

param(
	[ValidateSet('Debug')][string]$Configuration = 'Debug',
	[int]$RunSeconds = 9,
	[string]$MSBuild = 'C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe'
)

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$platform = 'x64'
$binDir = Join-Path $repoRoot ("build\bin\{0}\{1}" -f $platform, $Configuration.ToLower())
$assets = Join-Path $repoRoot 'assets'
$serverDir = Join-Path $repoRoot 'build\npctest\server'
$clientDir = Join-Path $repoRoot 'build\npctest\client'
$world = Join-Path $binDir 'worldserver.exe'
$login = Join-Path $binDir 'loginserver.exe'
$probe = Join-Path $binDir 'handoff_probe.exe'
$client = Join-Path $binDir 'client.exe'

function Fail([string]$message) { Write-Output "FAIL: $message"; exit 1 }

Write-Output "[1/6] building servers + probe + client ($Configuration)"
foreach ($proj in @('server\server.vcxproj', 'loginserver\loginserver.vcxproj',
		'tools\handoff_probe\handoff_probe.vcxproj', 'client\client.vcxproj')) {
	& $MSBuild (Join-Path $repoRoot "projects\$proj") `
		/p:Configuration=$Configuration /p:Platform=$platform "/p:SolutionDir=$repoRoot\" /m /v:minimal /nologo
	if ($LASTEXITCODE -ne 0) { Fail "build failed: $proj" }
}

Write-Output '[2/6] preparing run directories + databases'
foreach ($d in @($serverDir, $clientDir)) {
	if (Test-Path $d) { Remove-Item $d -Recurse -Force }
	New-Item -ItemType Directory -Force $d | Out-Null
}
# stage the server's OWN assets (db migrations + its own .map copy) into the throwaway run dir,
# exactly as the real run/server deploy does - the server reads db + maps from here (assets_dir).
& (Join-Path $PSScriptRoot 'deploy_assets.ps1') -Side server -Dest $serverDir | Out-Null
# stage the client's OWN merged asset root (sprites/fonts/sounds + its own .map copy) so it resolves
# assets from its own working dir via --asset-root and keeps its log out of the server's dir.
& (Join-Path $PSScriptRoot 'deploy_assets.ps1') -Side client -Dest $clientDir | Out-Null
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

	Write-Output '[4/6] seeding account + character'
	Push-Location $serverDir
	try { $saved = $ErrorActionPreference; $ErrorActionPreference = 'Continue'; & $probe 2>&1 | Out-Null; $probeExit = $LASTEXITCODE; $ErrorActionPreference = $saved }
	finally { Pop-Location }
	if ($probeExit -ne 0) { Fail "seeding failed (exit $probeExit)" }

	Write-Output "[5/6] launching one client (real time, ${RunSeconds}s) - enters and stands still"
	$spec = 'charselect-test:enter,probe,probe123,probehero'
	$clientProc = Start-Process -FilePath $client -ArgumentList '--asset-root', $clientDir, '--start-screen', $spec `
		-WorkingDirectory $clientDir -PassThru -WindowStyle Hidden
	Start-Sleep -Seconds $RunSeconds
}
finally {
	foreach ($proc in @($clientProc, $loginProc, $worldProc)) {
		if ($null -ne $proc) { try { Stop-Process -Id $proc.Id -Force -ErrorAction Stop } catch {} }
	}
}

Write-Output '[6/6] checking results'
$logC = Get-Content (Join-Path $clientDir 'client.log') -Raw -ErrorAction SilentlyContinue
$logW = Get-Content (Join-Path $serverDir 'worldserver.log') -Raw -ErrorAction SilentlyContinue
if ([string]::IsNullOrEmpty($logC)) { Fail 'no client log' }
if ([string]::IsNullOrEmpty($logW)) { Fail 'no world server log' }
if ($logC -notmatch 'entered world') { Fail 'client did not enter' }

# the live creature population is now data-driven from world.db creature_spawns; the server logs it as
# "creature population = N (...)". Creatures stream as "remote creature appeared" and idle via the
# entity_stopped signal ("remote entity stopped").
$spawned = ([regex]::Match($logW, 'creature population = (\d+)')).Groups[1].Value
$acquired = ([regex]::Matches($logW, 'acquired target')).Count
$appeared = ([regex]::Matches($logC, 'remote creature appeared')).Count
$moved = ([regex]::Matches($logC, 'remote entity moved')).Count
$stopped = ([regex]::Matches($logC, 'remote entity stopped')).Count

Write-Output "  creatures spawned (server) : $spawned"
Write-Output "  aggro acquisitions         : $acquired"
Write-Output "  creatures seen by client   : $appeared"
Write-Output "  creature movements seen    : $moved"
Write-Output "  creature stops seen        : $stopped"

if ([string]::IsNullOrEmpty($spawned) -or [int]$spawned -lt 2) { Fail "expected creatures to spawn, saw '$spawned'" }
if ($acquired -lt 1) { Fail 'no creature acquired the player (aggro/chase did not fire)' }
if ($appeared -lt 2) { Fail "client was streamed too few creatures ($appeared)" }
if ($moved -lt 1) { Fail 'client never saw a creature move (AI/broadcast broken)' }

Write-Output "PASS: $spawned creatures spawned; $acquired chased the player; client saw $appeared creatures make $moved moves and $stopped stops"
exit 0
