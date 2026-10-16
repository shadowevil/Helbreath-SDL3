# handoff_verify.ps1 - Phase E integration test for the enter-game handshake.
#
# Stands up the login + world servers against a fresh, isolated set of MySQL schemas, then runs the
# headless handoff_probe through the full client->login flow: account create -> login -> character
# create -> enter game. Asserts the inter-server link verified both servers' hb_schema hash, the probe
# reports a successful handoff (a ticket + world endpoint), the world server reserved a slot, and the
# login server granted entry. Exits non-zero on failure. Debug/testing build only.
#
# ON MYSQL (plan sect. 7). The run owns hb_verify_handoff_<UTC stamp>_{world,player,gamedata}. There is no
# one-shot "migrate first" boot any more: the login server ensures player and the world server ensures
# world + gamedata, each waiting (bounded) for the other's, so the two start TOGETHER and this script
# waits for both "listening" lines - a cold seed takes longer than any fixed sleep. Every hb_verify_ schema
# older than 24 h is swept first and this run's are dropped at the end, on failure too.
#
#   handoff_verify.ps1 [-Configuration Debug] [-NoBuild]

param(
	[ValidateSet('Debug')][string]$Configuration = 'Debug',
	[string]$MSBuild = 'C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe',
	# use the existing build output (a build of helbreath.slnx is a critical section - one at a time)
	[switch]$NoBuild
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'verify_servers.ps1')
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$platform = 'x64'
$binDir = Join-Path $repoRoot ("build\bin\{0}\{1}" -f $platform, $Configuration.ToLower())
$assets = Join-Path $repoRoot 'stage'
$testDir = Join-Path $repoRoot 'build\handofftest'
$world = Join-Path $binDir 'worldserver.exe'
$login = Join-Path $binDir 'loginserver.exe'
$probe = Join-Path $binDir 'handoff_probe.exe'

# PORTS THAT MISS THE DEV PAIR (12100 / 12201 / 12301). This script used to configure exactly those,
# so it could not run beside the running dev servers - bug 0011, filed 2026-09-05. It did not fail
# cleanly either: on 2026-09-09 its own servers died with winsock 10048 and the probe then connected
# to the LIVE login server, created 'probehero' and entered the real world. A verification script
# that silently retargets production is worse than one that refuses to start.
#
# The probe's port used to be a COMPILE-TIME CONSTANT (hb::shared::net::login_server_port), which is
# why fixing the config alone was not enough - handoff_probe now takes it as argv[5], defaulting to
# that same constant so every other caller is unchanged.
$loginPort = 12194
$worldGamePort = 12294
$worldInterserverPort = 12394
# The servers' own backstop, so a crashed script never leaves them up; they are stopped explicitly.
$serverBackstopSeconds = 900
# The login server dials the world once both listen; the hello round trip is immediate.
$linkTimeoutSeconds = 30

function Fail([string]$message) {
	throw $message
}

$exitCode = 1
$connection = $null
$names = $null
try {
	if (-not (Test-Path (Join-Path $assets 'shared\maps\default.map'))) {
		Fail 'stage/shared/maps/default.map missing - run map_convert_verify.ps1 first'
	}

	if ($NoBuild) {
		Write-Output "[1/5] using the existing servers + probe build ($Configuration)"
	}
	else {
		Write-Output "[1/5] building servers + probe ($Configuration)"
		foreach ($proj in @('server\server.vcxproj', 'loginserver\loginserver.vcxproj', 'tools\handoff_probe\handoff_probe.vcxproj')) {
			& $MSBuild (Join-Path $repoRoot "src\$proj") `
				/p:Configuration=$Configuration /p:Platform=$platform "/p:SolutionDir=$repoRoot\" /m /v:minimal /nologo /nodeReuse:false
			if ($LASTEXITCODE -ne 0) { Fail "build failed: $proj" }
		}
	}
	foreach ($exe in @($world, $login, $probe)) {
		if (-not (Test-Path $exe)) { Fail "$exe not found" }
	}

	Write-Output '[2/5] preparing isolated run directory + hb_verify_ schema names'
	$connection = Get-HbDbConnection
	Remove-StaleVerifySchemas -OlderThanHours 24 -Connection $connection | ForEach-Object { Write-Output "      $_" }
	$names = New-VerifySchemaNames -Script handoff
	Write-Output "      schemas $($names.world), _player, _gamedata"
	if (Test-Path $testDir) { Remove-Item $testDir -Recurse -Force }
	New-Item -ItemType Directory -Force $testDir | Out-Null
	# stage the server's OWN assets (db migrations + its own .map copy + the MySQL DLLs) into the
	# throwaway run dir, exactly as the real bin/server deploy does - the servers read db + maps from here.
	& (Join-Path $PSScriptRoot 'deploy_assets.ps1') -Side server -Dest $testDir | Out-Null

	$loginSettings = [ordered]@{
		bind_address           = '127.0.0.1'
		port                   = $loginPort
		max_connections        = 10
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
		max_players      = 50
		assets_dir       = $testDir
	}
	Write-VerifyServerConfig -Path (Join-Path $testDir 'loginserver.json') -Settings $loginSettings -Names $names -Connection $connection
	Write-VerifyServerConfig -Path (Join-Path $testDir 'worldserver.json') -Settings $worldSettings -Names $names -Connection $connection

	Write-Output '[3/5] starting both servers (cold schemas) and waiting for them to serve'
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
			Fail "the $($wait[0]) server did not serve ($state); first ERROR: $(Get-VerifyFirstError (Read-VerifyLog $wait[1]))"
		}
	}
	Write-Output ("      both listening after {0:N1} s" -f ((Get-Date) - $started).TotalSeconds)

	# The login -> world link exchanges interserver_hello both ways and compares the hb_schema hashes.
	$state = Wait-VerifyLogLine -LogFile $worldLogFile -Pattern ([regex]::Escape($script:verify_link_verified)) -Processes $both -TimeoutSeconds $linkTimeoutSeconds
	if ($state -ne 'found') {
		$mismatch = @(Select-String -LiteralPath $worldLogFile, $loginLogFile -Pattern ([regex]::Escape($script:verify_link_mismatch)) -ErrorAction SilentlyContinue)
		if ($mismatch.Count -gt 0) { Fail "the inter-server link was refused: $($mismatch[0].Line.Trim())" }
		Fail "the inter-server link never verified ($state within $linkTimeoutSeconds s)"
	}
	$verified = @(Select-String -LiteralPath $worldLogFile -Pattern ([regex]::Escape($script:verify_link_verified)))[0].Line.Trim()
	Write-Output "      world: $($verified -replace '^.*?(login link verified)', '$1')"
	# ...and the login server's half of the same exchange.
	$state = Wait-VerifyLogLine -LogFile $loginLogFile -Pattern ([regex]::Escape($script:verify_link_agreed)) -Processes $both -TimeoutSeconds $linkTimeoutSeconds
	if ($state -ne 'found') { Fail "the login server never logged its hb_schema agreement ($state within $linkTimeoutSeconds s)" }
	Write-Output '      login: hb_schema agreed with the world server'

	Write-Output '[4/5] running the probe'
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
	Stop-VerifyServers

	Write-Output '[5/5] checking results'
	if ($probeExit -ne 0) { Fail "handoff_probe exited $probeExit (handshake did not complete)" }

	$probeLog = Read-VerifyLog (Join-Path $testDir 'handoff_probe.log')
	$worldLog = Read-VerifyLog $worldLogFile
	$loginLog = Read-VerifyLog $loginLogFile

	if ($probeLog -notmatch 'HANDOFF OK') { Fail 'probe did not report HANDOFF OK' }
	if ($worldLog -notmatch 'preload reserved') { Fail 'world server did not reserve a slot' }
	if ($loginLog -notmatch 'enter-game granted') { Fail 'login server did not grant entry' }
	if ($probeLog -notmatch 'SPAWNED') { Fail 'probe did not get spawned into the world' }
	if ($worldLog -notmatch 'player entered') { Fail 'world server did not admit the player' }
	if (($worldLog + $loginLog) -match [regex]::Escape($script:verify_link_mismatch)) { Fail 'an hb_schema mismatch was logged' }

	# The character landed in this run's player schema, not anywhere else.
	$character = Invoke-VerifyScalar -Connection $connection -Schema $names.player -Query "SELECT COUNT(*) FROM characters WHERE name = 'probehero'"
	if ([int]$character -ne 1) { Fail "probehero is not in $($names.player) ($character row(s))" }

	Write-Output 'PASS: full enter-game handshake (link verified -> login authorized -> world reserved -> ticket issued -> client connected -> player spawned)'
	$exitCode = 0
}
catch {
	Write-Output "FAIL: $($_.Exception.Message)"
}
finally {
	Stop-VerifyServers
	if ($null -ne $names) {
		try {
			Remove-VerifySchemas -Names $names.logistics, $names.gamedata, $names.player, $names.world -Connection $connection | ForEach-Object { Write-Output "      $_" }
		}
		catch {
			Write-Output "FAIL: could not drop this run's schemas: $($_.Exception.Message)"
			$exitCode = 1
		}
	}
}
exit $exitCode
