# world_self_test_verify.ps1 - Phase D auto-test for spawn validation + reservations.
#
# Runs the world server's in-process self-test (--self-test, debug/testing only), which
# exercises the spawn-validation logic (initial-point resolves and is walkable; unknown
# map, out-of-bounds, and blocked tiles are rejected) and the reservation table (reserve,
# per-account supersede, single-use claim, cancel, TTL sweep) without networking. Reads the
# server log and asserts every check passed. Exits non-zero on failure.
#
# ON MYSQL (plan sect. 7). The run gets its own hb_verify_wself_<UTC stamp>_{world,player,gamedata}
# names; a --self-test boot is WORLD-ONLY (c2_decisions.md): it ensures world and attaches nothing
# else, so it needs no login server and must leave player and gamedata uncreated - asserted below.
# Every hb_verify_ schema older than 24 h is swept first, and this run's are dropped at the end, on failure
# too.
#
#   world_self_test_verify.ps1 [-Configuration Debug] [-NoBuild]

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
$exe = Join-Path $repoRoot ("build\bin\{0}\{1}\worldserver.exe" -f $platform, $Configuration.ToLower())
$assets = Join-Path $repoRoot 'stage'
$testDir = Join-Path $repoRoot 'build\worldselftest'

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
		Write-Output "[1/3] using the existing worldserver build ($Configuration)"
	}
	else {
		Write-Output "[1/3] building worldserver ($Configuration)"
		& $MSBuild (Join-Path $repoRoot 'src\server\server.vcxproj') `
			/p:Configuration=$Configuration /p:Platform=$platform "/p:SolutionDir=$repoRoot\" /m /v:minimal /nologo /nodeReuse:false
		if ($LASTEXITCODE -ne 0) { Fail 'worldserver build failed' }
	}
	if (-not (Test-Path $exe)) { Fail "worldserver.exe not found at $exe" }

	Write-Output '[2/3] running world self-test on fresh hb_verify_ schemas'
	$connection = Get-HbDbConnection
	Remove-StaleVerifySchemas -OlderThanHours 24 -Connection $connection | ForEach-Object { Write-Output "      $_" }
	$names = New-VerifySchemaNames -Script wself
	Write-Output "      schemas $($names.world) (+ _player, _gamedata named, never created)"

	if (Test-Path $testDir) { Remove-Item $testDir -Recurse -Force }
	New-Item -ItemType Directory -Force $testDir | Out-Null
	# stage the server's OWN assets (db migrations + its own .map copy + the MySQL DLLs) into the
	# throwaway run dir, exactly as the real bin/server deploy does - the server reads db + maps from here.
	& (Join-Path $PSScriptRoot 'deploy_assets.ps1') -Side server -Dest $testDir | Out-Null

	$settings = [ordered]@{
		bind_address = '127.0.0.1'
		# a port that misses the dev pair (12201): the self-test binds nothing today, but a copy of this config must not collide
		port         = 12293
		max_players  = 50
		assets_dir   = $testDir
	}
	Write-VerifyServerConfig -Path (Join-Path $testDir 'worldserver.json') -Settings $settings -Names $names -Connection $connection

	$run = Invoke-VerifyServerAlone -Directory $testDir -Exe $exe -LogName 'worldserver.log' -Arguments @('--self-test')
	if ($run.timed_out) { Fail "the self-test did not finish within $($script:verify_boot_timeout_seconds) s (stopped)" }

	Write-Output '[3/3] checking self-test results'
	$log = $run.log
	if ($log -eq '') { Fail "no worldserver.log produced in $testDir" }
	if ($log -match 'self-test FAIL') { Fail 'one or more self-test checks failed' }
	if ($log -notmatch 'world self-test PASSED') {
		$firstError = Get-VerifyFirstError $log
		Fail "self-test did not report PASSED (exit $($run.exit)); first ERROR: $firstError"
	}
	if (-not (Test-VerifySchemaExists $names.world $connection)) { Fail "the self-test boot did not create $($names.world)" }
	foreach ($other in @($names.player, $names.gamedata, $names.logistics)) {
		if (Test-VerifySchemaExists $other $connection) { Fail "a world-only --self-test boot created $other - it must ensure world alone" }
	}

	Write-Output 'PASS: world spawn-validation and reservation self-test passed (world-only boot: world ensured, player, gamedata and logistics untouched)'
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
