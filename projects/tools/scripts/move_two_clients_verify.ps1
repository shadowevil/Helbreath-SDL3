# move_two_clients_verify.ps1 - Phase P6 end-to-end test: remote entities + area-of-interest streaming.
#
# Stands up login + world, seeds TWO accounts/characters, then launches TWO real clients (each in its
# own working dir so their logs do not collide, assets resolved via --asset-root):
#   A: automove+charselect-test:enter,probe,probe123,probehero   (auto-walks a short path)
#   B: charselect-test:enter,probe2,probe123,probehero2          (enters and stands)
# Both spawn at the map's spawn point, so they are inside each other's interest area. We assert the
# server streamed each to the other (entity appeared) and that B - standing still - was sent A's steps
# (entity moved), i.e. it saw A walk away smoothly. Clients run in REAL TIME (see move_protocol_verify).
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
$serverDir = Join-Path $repoRoot 'build\movetest2\server'
$dirA = Join-Path $repoRoot 'build\movetest2\clientA'
$dirB = Join-Path $repoRoot 'build\movetest2\clientB'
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
foreach ($d in @($serverDir, $dirA, $dirB)) {
	if (Test-Path $d) { Remove-Item $d -Recurse -Force }
	New-Item -ItemType Directory -Force $d | Out-Null
}
# stage the server's OWN assets (db migrations + its own .map copy) into the throwaway run dir,
# exactly as the real run/server deploy does - the server reads db + maps from here (assets_dir).
& (Join-Path $PSScriptRoot 'deploy_assets.ps1') -Side server -Dest $serverDir | Out-Null
# stage each client's OWN merged asset root (sprites/fonts/sounds + its own .map copy) so the two
# clients resolve assets from their own working dir via --asset-root and their logs do not collide.
& (Join-Path $PSScriptRoot 'deploy_assets.ps1') -Side client -Dest $dirA | Out-Null
& (Join-Path $PSScriptRoot 'deploy_assets.ps1') -Side client -Dest $dirB | Out-Null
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
$worldProc = $null; $loginProc = $null; $a = $null; $b = $null
try {
	$worldProc = Start-Process -FilePath $world -ArgumentList '--run-seconds', '60' -WorkingDirectory $serverDir -PassThru -WindowStyle Hidden
	$loginProc = Start-Process -FilePath $login -ArgumentList '--run-seconds', '60' -WorkingDirectory $serverDir -PassThru -WindowStyle Hidden
	Start-Sleep -Seconds 2

	Write-Output '[4/6] seeding two accounts + characters'
	$saved = $ErrorActionPreference; $ErrorActionPreference = 'Continue'
	Push-Location $serverDir
	try {
		& $probe '127.0.0.1' 'probe' 'probe123' 'probehero' 2>&1 | Out-Null
		$seedA = $LASTEXITCODE
		& $probe '127.0.0.1' 'probe2' 'probe123' 'probehero2' 2>&1 | Out-Null
		$seedB = $LASTEXITCODE
	}
	finally { Pop-Location; $ErrorActionPreference = $saved }
	if ($seedA -ne 0 -or $seedB -ne 0) { Fail "seeding failed (A=$seedA B=$seedB)" }

	Write-Output "[5/6] launching two clients (real time, ${RunSeconds}s)"
	$specA = 'automove+charselect-test:enter,probe,probe123,probehero'
	$specB = 'charselect-test:enter,probe2,probe123,probehero2'
	$a = Start-Process -FilePath $client -ArgumentList '--asset-root', $dirA, '--start-screen', $specA `
		-WorkingDirectory $dirA -PassThru -WindowStyle Hidden
	$b = Start-Process -FilePath $client -ArgumentList '--asset-root', $dirB, '--start-screen', $specB `
		-WorkingDirectory $dirB -PassThru -WindowStyle Hidden
	Start-Sleep -Seconds $RunSeconds
}
finally {
	foreach ($proc in @($a, $b, $loginProc, $worldProc)) {
		if ($null -ne $proc) { try { Stop-Process -Id $proc.Id -Force -ErrorAction Stop } catch {} }
	}
}

Write-Output '[6/6] checking results'
$logA = Get-Content (Join-Path $dirA 'client.log') -Raw -ErrorAction SilentlyContinue
$logB = Get-Content (Join-Path $dirB 'client.log') -Raw -ErrorAction SilentlyContinue
$logW = Get-Content (Join-Path $serverDir 'worldserver.log') -Raw -ErrorAction SilentlyContinue
if ([string]::IsNullOrEmpty($logA)) { Fail 'no client A log' }
if ([string]::IsNullOrEmpty($logB)) { Fail 'no client B log' }

if ($logA -notmatch 'entered world') { Fail 'client A did not enter' }
if ($logB -notmatch 'entered world') { Fail 'client B did not enter' }

$aSawB = ([regex]::Matches($logA, 'remote entity appeared')).Count
$bSawA = ([regex]::Matches($logB, 'remote entity appeared')).Count
$bSawMoves = ([regex]::Matches($logB, 'remote entity moved')).Count
$serverOk = ([regex]::Matches($logW, 'move ok:')).Count

Write-Output "  A saw a remote appear  : $aSawB"
Write-Output "  B saw a remote appear  : $bSawA"
Write-Output "  B saw remote movements : $bSawMoves"
Write-Output "  server accepted moves  : $serverOk"

if ($aSawB -lt 1) { Fail 'client A never saw the other player appear' }
if ($bSawA -lt 1) { Fail 'client B never saw the other player appear' }
if ($bSawMoves -lt 1) { Fail 'client B never received the other player''s movement (broadcast/AOI broken)' }

Write-Output "PASS: both clients saw each other; B observed $bSawMoves streamed steps of A"
exit 0
