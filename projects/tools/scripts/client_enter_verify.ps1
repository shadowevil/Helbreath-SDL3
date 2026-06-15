# client_enter_verify.ps1 - Phase G end-to-end test: the real client enters the world.
#
# Builds the servers + probe + client, stands up the login and world servers against a
# fresh shared database, seeds an account + character with handoff_probe, then launches the
# actual game client driven by the autotest hook
#   --start-screen charselect-test:enter,<account>,<password>,<character>
# which fires the real enter-game flow (login -> world hand-off -> connect to world ->
# claim ticket -> spawn) and lands on the in-world screen. Captures a screenshot of the
# spawned character and asserts the client logged a successful world entry.
#
# This is the milestone you verify by eye: build/screenshots/enter_world.png should show the
# character standing in 'default'. Debug/testing build only.

param(
	[ValidateSet('Debug')][string]$Configuration = 'Debug',
	[int]$Frames = 300,
	[string]$MSBuild = 'C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe'
)

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$platform = 'x64'
$binDir = Join-Path $repoRoot ("build\bin\{0}\{1}" -f $platform, $Configuration.ToLower())
$assets = Join-Path $repoRoot 'assets'
$serverDir = Join-Path $repoRoot 'build\clienttest'
$runClient = Join-Path $repoRoot 'run\client'
$shot = Join-Path $repoRoot 'build\screenshots\enter_world.png'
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
$worldProc = $null; $loginProc = $null
$probeExit = 1; $clientExit = 1
try {
	$worldProc = Start-Process -FilePath $world -ArgumentList '--run-seconds', '60' -WorkingDirectory $serverDir -PassThru -WindowStyle Hidden
	$loginProc = Start-Process -FilePath $login -ArgumentList '--run-seconds', '60' -WorkingDirectory $serverDir -PassThru -WindowStyle Hidden
	Start-Sleep -Seconds 2

	Write-Output '[4/6] seeding account + character via handoff_probe'
	Push-Location $serverDir
	try { $saved = $ErrorActionPreference; $ErrorActionPreference = 'Continue'; & $probe 2>&1 | Out-Null; $probeExit = $LASTEXITCODE; $ErrorActionPreference = $saved }
	finally { Pop-Location }

	Write-Output '[5/6] running the client through enter-game (capturing screenshot)'
	New-Item -ItemType Directory -Force (Split-Path $shot) | Out-Null
	if (Test-Path $shot) { Remove-Item $shot -Force }
	$spec = "charselect-test:enter,$account,$password,$character"
	Push-Location $runClient
	try {
		$saved = $ErrorActionPreference; $ErrorActionPreference = 'Continue'
		& $client --start-screen $spec --frames $Frames --screenshot $shot 2>&1 | Out-Null
		$clientExit = $LASTEXITCODE
		$ErrorActionPreference = $saved
	}
	finally { Pop-Location }
}
finally {
	foreach ($proc in @($loginProc, $worldProc)) {
		if ($null -ne $proc) { try { Stop-Process -Id $proc.Id -Force -ErrorAction Stop } catch {} }
	}
}

Write-Output '[6/6] checking results'
if ($probeExit -ne 0) { Fail "handoff_probe failed to seed the account/character (exit $probeExit)" }
if (-not (Test-Path $shot)) { Fail "no screenshot produced at $shot" }
if ((Get-Item $shot).Length -lt 1024) { Fail 'screenshot is suspiciously small' }
$clientLog = Get-Content (Join-Path $runClient 'client.log') -Raw -ErrorAction SilentlyContinue
if ($clientLog -notmatch 'entered world') { Fail 'client did not log a successful world entry' }

Write-Output "PASS: client entered the world; screenshot at $shot"
exit 0
