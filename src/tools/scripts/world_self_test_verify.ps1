# world_self_test_verify.ps1 - Phase D auto-test for spawn validation + reservations.
#
# Runs the world server's in-process self-test (--self-test, debug/testing only), which
# exercises the spawn-validation logic (initial-point resolves and is walkable; unknown
# map, out-of-bounds, and blocked tiles are rejected) and the reservation table (reserve,
# per-account supersede, single-use claim, cancel, TTL sweep) without networking. Reads the
# server log and asserts every check passed. Exits non-zero on failure.
#
#   world_self_test_verify.ps1 [-Configuration Debug]

param(
	[ValidateSet('Debug')][string]$Configuration = 'Debug',
	[string]$MSBuild = 'C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe'
)

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$platform = 'x64'
$exe = Join-Path $repoRoot ("build\bin\{0}\{1}\worldserver.exe" -f $platform, $Configuration.ToLower())
$assets = Join-Path $repoRoot 'stage'
$testDir = Join-Path $repoRoot 'build\worldselftest'

function Fail([string]$message) {
	Write-Output "FAIL: $message"
	exit 1
}

if (-not (Test-Path (Join-Path $assets 'shared\maps\default.map'))) {
	Fail 'stage/shared/maps/default.map missing - run map_convert_verify.ps1 first'
}

Write-Output "[1/3] building worldserver ($Configuration)"
& $MSBuild (Join-Path $repoRoot 'src\server\server.vcxproj') `
	/p:Configuration=$Configuration /p:Platform=$platform "/p:SolutionDir=$repoRoot\" /m /v:minimal /nologo
if ($LASTEXITCODE -ne 0) { Fail 'worldserver build failed' }

Write-Output '[2/3] running world self-test'
if (Test-Path $testDir) { Remove-Item $testDir -Recurse -Force }
New-Item -ItemType Directory -Force $testDir | Out-Null
# stage the server's OWN assets (db migrations + its own .map copy) into the throwaway run dir,
# exactly as the real bin/server deploy does - the server reads db + maps from here (assets_dir).
& (Join-Path $PSScriptRoot 'deploy_assets.ps1') -Side server -Dest $testDir | Out-Null

$config = [ordered]@{
	bind_address = '127.0.0.1'
	# a port that misses the dev pair (18201): the self-test binds nothing today, but a copy of this config must not collide
	port         = 18293
	max_players  = 50
	databases    = [ordered]@{
		player   = 'data/player.db'
		gamedata = 'data/gamedata.db'
		world    = 'data/world.db'
	}
	assets_dir   = $testDir
}
Set-Content -Path (Join-Path $testDir 'worldserver.json') -Value ($config | ConvertTo-Json) -Encoding utf8

Push-Location $testDir
try {
	$saved = $ErrorActionPreference
	$ErrorActionPreference = 'Continue'
	& $exe --self-test 2>&1 | Out-Null
	$ErrorActionPreference = $saved
}
finally {
	Pop-Location
}

Write-Output '[3/3] checking self-test results'
$logPath = Join-Path $testDir 'worldserver.log'
if (-not (Test-Path $logPath)) { Fail "no worldserver.log produced at $logPath" }
$log = Get-Content $logPath -Raw

if ($log -match 'self-test FAIL') { Fail 'one or more self-test checks failed' }
if ($log -notmatch 'world self-test PASSED') { Fail 'self-test did not report PASSED' }

Write-Output 'PASS: world spawn-validation and reservation self-test passed'
exit 0
