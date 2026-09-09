# handoff_verify.ps1 - Phase E integration test for the enter-game handshake.
#
# Stands up the login + world servers against a fresh, isolated, shared database set under
# build/, then runs the headless handoff_probe through the full client->login flow:
# account create -> login -> character create -> enter game. Asserts the probe reports a
# successful handoff (a ticket + world endpoint), the world server reserved a slot, and the
# login server granted entry. Exits non-zero on failure. Debug/testing build only.
#
#   handoff_verify.ps1 [-Configuration Debug]

param(
	[ValidateSet('Debug')][string]$Configuration = 'Debug',
	[string]$MSBuild = 'C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe'
)

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$platform = 'x64'
$binDir = Join-Path $repoRoot ("build\bin\{0}\{1}" -f $platform, $Configuration.ToLower())
$assets = Join-Path $repoRoot 'stage'
$testDir = Join-Path $repoRoot 'build\handofftest'
$world = Join-Path $binDir 'worldserver.exe'
$login = Join-Path $binDir 'loginserver.exe'
$probe = Join-Path $binDir 'handoff_probe.exe'

function Fail([string]$message) {
	Write-Output "FAIL: $message"
	exit 1
}

if (-not (Test-Path (Join-Path $assets 'shared\maps\default.map'))) {
	Fail 'stage/shared/maps/default.map missing - run map_convert_verify.ps1 first'
}

Write-Output "[1/5] building servers + probe ($Configuration)"
foreach ($proj in @('server\server.vcxproj', 'loginserver\loginserver.vcxproj', 'tools\handoff_probe\handoff_probe.vcxproj')) {
	& $MSBuild (Join-Path $repoRoot "src\$proj") `
		/p:Configuration=$Configuration /p:Platform=$platform "/p:SolutionDir=$repoRoot\" /m /v:minimal /nologo
	if ($LASTEXITCODE -ne 0) { Fail "build failed: $proj" }
}

Write-Output '[2/5] preparing isolated run directory'
if (Test-Path $testDir) { Remove-Item $testDir -Recurse -Force }
New-Item -ItemType Directory -Force $testDir | Out-Null
# stage the server's OWN assets (db migrations + its own .map copy) into the throwaway run dir,
# exactly as the real bin/server deploy does - the server reads db + maps from here (assets_dir).
& (Join-Path $PSScriptRoot 'deploy_assets.ps1') -Side server -Dest $testDir | Out-Null

# PORTS THAT MISS THE DEV PAIR (18100 / 18201 / 18301). This script used to configure exactly those,
# so it could not run beside the running dev servers - bug 0011, filed 2026-09-05. It did not fail
# cleanly either: on 2026-09-09 its own servers died with winsock 10048 and the probe then connected
# to the LIVE login server, created 'probehero' and entered the real world. A verification script
# that silently retargets production is worse than one that refuses to start.
#
# The probe's port used to be a COMPILE-TIME CONSTANT (hb::shared::net::login_server_port), which is
# why fixing the config alone was not enough - handoff_probe now takes it as argv[5], defaulting to
# that same constant so every other caller is unchanged.
$loginPort = 18194
$worldGamePort = 18294
$worldInterserverPort = 18394

$loginConfig = [ordered]@{
	bind_address           = '127.0.0.1'
	port                   = $loginPort
	max_connections        = 10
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
	max_players      = 50
	databases        = [ordered]@{ player = 'data/player.db'; gamedata = 'data/gamedata.db'; world = 'data/world.db' }
	assets_dir       = $testDir
}
Set-Content (Join-Path $testDir 'loginserver.json') ($loginConfig | ConvertTo-Json) -Encoding utf8
Set-Content (Join-Path $testDir 'worldserver.json') ($worldConfig | ConvertTo-Json) -Encoding utf8

# Migrate the shared databases once up front so the two servers never race to create them.
Write-Output '[3/5] migrating databases (one-shot)'
Push-Location $testDir
try {
	$saved = $ErrorActionPreference
	$ErrorActionPreference = 'Continue'
	& $world --self-test 2>&1 | Out-Null
	$ErrorActionPreference = $saved
}
finally {
	Pop-Location
}
if (-not (Test-Path (Join-Path $testDir 'data\player.db'))) { Fail 'one-shot migrate did not create player.db' }

Write-Output '[4/5] starting servers + running probe'
$worldProc = $null
$loginProc = $null
try {
	$worldProc = Start-Process -FilePath $world -ArgumentList '--run-seconds', '25' `
		-WorkingDirectory $testDir -PassThru -WindowStyle Hidden
	$loginProc = Start-Process -FilePath $login -ArgumentList '--run-seconds', '25' `
		-WorkingDirectory $testDir -PassThru -WindowStyle Hidden
	# wait for both to bind their listeners before the probe connects
	Start-Sleep -Seconds 2

	Push-Location $testDir
	try {
		$saved = $ErrorActionPreference
		$ErrorActionPreference = 'Continue'
		& $probe '127.0.0.1' 'probe' 'probe123' 'probehero' $loginPort 2>&1 | Out-Null
		$probeExit = $LASTEXITCODE
		$ErrorActionPreference = $saved
	}
	finally {
		Pop-Location
	}
}
finally {
	foreach ($proc in @($loginProc, $worldProc)) {
		if ($null -ne $proc) {
			try { Stop-Process -Id $proc.Id -Force -ErrorAction Stop } catch {}
		}
	}
}

Write-Output '[5/5] checking results'
if ($probeExit -ne 0) { Fail "handoff_probe exited $probeExit (handshake did not complete)" }

$probeLog = Get-Content (Join-Path $testDir 'handoff_probe.log') -Raw -ErrorAction SilentlyContinue
$worldLog = Get-Content (Join-Path $testDir 'worldserver.log') -Raw -ErrorAction SilentlyContinue
$loginLog = Get-Content (Join-Path $testDir 'loginserver.log') -Raw -ErrorAction SilentlyContinue

if ($probeLog -notmatch 'HANDOFF OK') { Fail 'probe did not report HANDOFF OK' }
if ($worldLog -notmatch 'preload reserved') { Fail 'world server did not reserve a slot' }
if ($loginLog -notmatch 'enter-game granted') { Fail 'login server did not grant entry' }
if ($probeLog -notmatch 'SPAWNED') { Fail 'probe did not get spawned into the world' }
if ($worldLog -notmatch 'player entered') { Fail 'world server did not admit the player' }

Write-Output 'PASS: full enter-game handshake (login authorized -> world reserved -> ticket issued -> client connected -> player spawned)'
exit 0
