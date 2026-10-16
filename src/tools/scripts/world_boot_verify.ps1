# world_boot_verify.ps1 - auto-test for the map registry, spawn validation, the three schemas'
# migration history and the world seed's content.
#
# Boots the world server against a fresh, isolated set of MySQL schemas, with an explicit config whose
# assets_dir points at a staged server run dir. Confirms the world map registry seeds, the active map
# ('default') loads from its compiled .map, the starting map's initial spawn point resolves to a valid
# (walkable, in-bounds) tile, every schema is built from the model with its stamp and data
# migrations recorded, and the world schema's CONTENT hashes to the value its seed's header states.
# Reads the servers' log files rather than stdout. Exits non-zero on failure.
#
# ON MYSQL (plan sect. 7). The run owns hb_verify_boot_<UTC stamp>_{world,player,gamedata}. The LOGIN server
# runs beside the world: the world waits (bounded) for player, which only the login server ensures, so
# a world alone never serves. Both start together. Every hb_verify_ schema older than 24 h is swept first and
# this run's are dropped at the end, on failure too.
#
# The servers MUST be given --run-seconds: run(0) never returns, so a bare launch hangs this script
# instead of failing. --run-seconds counts from each server's loop start, after its schema waits.
# Release compiles --run-seconds out (DEF_CLAUDE_TESTING), so there the script waits for both listening
# lines, holds 2 s, and stops the pair itself (HB-0140).
#
# THIS SCRIPT REPORTED PASS ON A SERVER THAT NEVER SERVED, from whenever it was written until
# 2026-09-08. Two defects combined:
#
#   * It configured port 12201 and let interserver_port default to 12301 - the two ports the dev pair
#     holds. Beside the running dev servers the test server could not bind (bug 0011).
#   * EVERY LINE IT ASSERTED ON IS LOGGED DURING CONSTRUCTION, before run() binds anything. So the
#     bind failed, run() returned 1, and every assertion still passed.
#
# Both halves stay fixed below - ports that miss the dev pair, and an assertion on a line that only
# exists AFTER both listeners bind, plus a blanket check for any ERROR line.
#
#   world_boot_verify.ps1 [-Configuration Debug|Release] [-NoBuild]

param(
	[ValidateSet('Debug', 'Release')][string]$Configuration = 'Debug',
	[string]$MSBuild = 'C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe',
	# use the existing build output (a build of helbreath.slnx is a critical section - one at a time)
	[switch]$NoBuild
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'verify_servers.ps1')
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$platform = 'x64'
$binDir = Join-Path $repoRoot ("build\bin\{0}\{1}" -f $platform, $Configuration.ToLower())
$worldExe = Join-Path $binDir 'worldserver.exe'
$loginExe = Join-Path $binDir 'loginserver.exe'
$assets = Join-Path $repoRoot 'stage'
$testDir = Join-Path $repoRoot 'build\worldtest'

# Ports chosen to miss the dev pair (12100 / 12201 / 12301) and every other verify script.
$loginPort = 12192
$gamePort = 12292
$interserverPort = 12392

function Fail([string]$message) {
	throw $message
}

$exitCode = 1
$connection = $null
$names = $null
try {
	# The world server reads the compiled map; make sure it exists (Phase A output).
	if (-not (Test-Path (Join-Path $assets 'shared\maps\default.map'))) {
		Fail 'stage/shared/maps/default.map missing - run map_convert_verify.ps1 first'
	}

	if ($NoBuild) {
		Write-Output "[1/5] using the existing worldserver + loginserver build ($Configuration)"
	}
	else {
		Write-Output "[1/5] building worldserver + loginserver ($Configuration)"
		foreach ($project in @('server\server.vcxproj', 'loginserver\loginserver.vcxproj')) {
			& $MSBuild (Join-Path $repoRoot "src\$project") `
				/p:Configuration=$Configuration /p:Platform=$platform "/p:SolutionDir=$repoRoot\" /m /v:minimal /nologo /nodeReuse:false
			if ($LASTEXITCODE -ne 0) { Fail "build failed: $project" }
		}
	}
	foreach ($exe in @($worldExe, $loginExe)) {
		if (-not (Test-Path $exe)) { Fail "$exe not found" }
	}

	Write-Output '[2/5] booting the pair against fresh hb_verify_ schemas'
	$connection = Get-HbDbConnection
	Remove-StaleVerifySchemas -OlderThanHours 24 -Connection $connection | ForEach-Object { Write-Output "      $_" }
	$names = New-VerifySchemaNames -Script boot
	Write-Output "      schemas $($names.world), _player, _gamedata"

	if (Test-Path $testDir) { Remove-Item $testDir -Recurse -Force }
	New-Item -ItemType Directory -Force $testDir | Out-Null
	# stage the server's OWN assets (db migrations + its own .map copy + the MySQL DLLs) into the
	# throwaway run dir, exactly as the real bin/server deploy does - the servers read db + maps from here.
	& (Join-Path $PSScriptRoot 'deploy_assets.ps1') -Side server -Dest $testDir | Out-Null

	$world = [ordered]@{
		bind_address     = '127.0.0.1'
		port             = $gamePort
		interserver_port = $interserverPort
		max_players      = 50
		assets_dir       = $testDir
	}
	$login = [ordered]@{
		bind_address           = '127.0.0.1'
		port                   = $loginPort
		max_connections        = 10
		password_pepper        = '00112233445566778899aabbccddeeff'
		assets_dir             = $testDir
		world_address          = '127.0.0.1'
		world_interserver_port = $interserverPort
		world_game_port        = $gamePort
	}
	$worldConfig = Join-Path $testDir 'worldserver.json'
	Write-VerifyServerConfig -Path $worldConfig -Settings $world -Names $names -Connection $connection
	Write-VerifyServerConfig -Path (Join-Path $testDir 'loginserver.json') -Settings $login -Names $names -Connection $connection

	$started = Get-Date
	if ($Configuration -eq 'Release') {
		# Release has no --run-seconds (DEF_CLAUDE_TESTING), so the script stops the pair once both serve (HB-0140).
		$run = Invoke-VerifyServerPairUntilServing -Directory $testDir -WorldExe $worldExe -LoginExe $loginExe `
			-WorldPort $gamePort -LoginPort $loginPort -HoldSeconds 2
		if ($run.died) { Fail 'a server exited during the 2 s hold after both were serving' }
		if ($run.wait_state -eq 'exited') { Fail "a server exited before serving (first ERROR: $(Get-VerifyFirstError ($run.world_log + $run.login_log)))" }
	}
	else {
		$run = Invoke-VerifyServerPair -Directory $testDir -WorldExe $worldExe -LoginExe $loginExe -RunSeconds 2
	}
	Write-Output ("      cold boot to serving + 2 s hold: {0:N1} s" -f ((Get-Date) - $started).TotalSeconds)
	if ($run.timed_out) { Fail "the pair did not exit within $($script:verify_boot_timeout_seconds) s of a cold boot (stopped)" }

	Write-Output '[3/5] checking the pair served, registry + spawn validation'
	$log = $run.world_log
	if ($log -eq '') { Fail "no worldserver.log produced in $testDir" }
	# THE ASSERTION WHOSE ABSENCE PRODUCED THE FALSE PASS. This line is printed inside run(), after both
	# listeners bind; everything below it is logged during construction and cannot distinguish a serving
	# server from one that constructed and returned 1.
	if ($log -notmatch [regex]::Escape(($script:verify_world_listening -f $gamePort))) {
		Fail "world server never reached a SERVING state (exit $($run.world_exit); first ERROR: $(Get-VerifyFirstError $log))"
	}
	if ($run.login_log -notmatch [regex]::Escape(($script:verify_login_listening -f $loginPort))) {
		Fail "login server never reached a SERVING state (exit $($run.login_exit); first ERROR: $(Get-VerifyFirstError $run.login_log))"
	}
	foreach ($side in @(@('world', $log), @('login', $run.login_log))) {
		$firstError = Get-VerifyFirstError $side[1]
		if ($null -ne $firstError) { Fail "$($side[0]) server logged an ERROR: $firstError" }
	}
	# A login and world exe built from different source states refuse their link at WARN level, which the ERROR
	# scan above misses (2026-10-07: a stale loginserver passed here and broke the dev pair).
	foreach ($side in @(@('world', $log), @('login', $run.login_log))) {
		if ($side[1] -match 'hb_schema mismatch[^\r\n]*') { Fail "$($side[0]) server refused the world link: $($Matches[0])" }
	}
	# The per-map and spawn lines are DEBUG-level, so Release proves the load by the INFO total instead.
	if ($Configuration -eq 'Debug') {
		if ($log -notmatch "map 'default' loaded") { Fail "active map 'default' not loaded from registry" }
		if ($log -notmatch 'initial spawn \(134,37\) dir 4 is valid') { Fail 'starting spawn did not validate at (134,37)' }
	}
	elseif ($log -notmatch 'map service: (\d+) of \1 map\(s\) loaded') { Fail 'not every active map loaded from registry' }

	Write-Output '[4/5] checking world + gamedata + player + logistics: stamp, collation, no retired table, data migrations'
	# Schema is code-first (Schemata): a fresh schema is built from the C++ model with its environment
	# stamp and no retired schema_migrations table (HB-0227), then runs its data migrations from the
	# newest `-- baseline` file onward. Expected values are derived from
	# the files, never hardcoded.
	foreach ($kind in @('world', 'gamedata', 'player', 'logistics')) {
		$chain = Join-Path $repoRoot "stage\server\db\$kind"
		$dataDir = Join-Path $chain 'data'
		foreach ($step in @(Get-ChildItem $chain -Filter '*.sql') + @(Get-ChildItem $dataDir -Filter '*.sql' -ErrorAction SilentlyContinue)) {
			if ((Get-VerifyLeadingComments $step.FullName) -notmatch '(?m)^--\s*release:\s*\S') {
				Fail "$kind/$($step.Name) has no '-- release:' header in its LEADING comment block"
			}
		}
		$ids = Get-VerifyDataMigrationIds $dataDir
		$schema = $names.$kind
		$problem = Get-VerifySchemaProblem -Schema $schema -DataIds $ids -Connection $connection
		if ($null -ne $problem) { Fail $problem }
		Write-Output ("      {0,-9} built from the model, stamped {1}, {2} data migration(s) recorded" -f $kind, $script:verify_expected_channel, $ids.Count)
	}
	if (($log + $run.login_log) -match 'declares no') { Fail 'a migration was applied without a release declaration' }

	Write-Output "[5/5] world content hash == the newest data migration's header (baseline onward)"
	$seed = Get-VerifySeedHeader (Join-Path $repoRoot 'stage\server\db\world\data')
	if ($null -eq $seed) { Fail 'no -- baseline world seed under stage/server/db/world/data' }
	if (-not $seed.content_sha256) { Fail "$($seed.file.Name) states no '-- content sha256:' header" }
	$saved = $ErrorActionPreference
	$ErrorActionPreference = 'Continue'
	$hashOutput = & python (Join-Path $PSScriptRoot 'extract_world_seed.py') --hash --mysql $names.world --config $worldConfig 2>&1 | ForEach-Object { "$_" }
	$hashExit = $LASTEXITCODE
	$ErrorActionPreference = $saved
	$summary = @($hashOutput | Where-Object { $_ -match '^content sha256 ([0-9a-f]{64}) ' })
	if ($hashExit -ne 0 -or $summary.Count -ne 1) {
		Fail "extract_world_seed.py --hash --mysql $($names.world) failed (exit $hashExit): $(($hashOutput | Select-Object -Last 3) -join ' | ')"
	}
	$null = $summary[0] -match '^content sha256 ([0-9a-f]{64}) \((\d+ table\(s\), \d+ row\(s\))\)'
	$measured = $Matches[1]
	$counts = $Matches[2]
	if ($measured -ne $seed.content_sha256) {
		Fail "world content hash $measured != $($seed.id)'s header $($seed.content_sha256) - the seed did not land whole"
	}
	Write-Output "      $($seed.id): $measured ($counts)"

	$mapClaim = if ($Configuration -eq 'Debug') { "'default' active and loaded, initial spawn (134,37) valid" } else { 'every active map loaded (spawn check is Debug-only)' }
	Write-Output "PASS: world + login REACHED A SERVING STATE with no errors, registry seeded, $mapClaim, world/gamedata/player/logistics built from the model, stamped and with their data migrations recorded, world content hash equals $($seed.id)'s header"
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
