# world_boot_verify.ps1 - Phase C auto-test for the map registry + spawn validation.
#
# Boots the world server against a fresh, isolated set of databases under build/, with an
# explicit config whose assets_dir points at a staged server run dir. Confirms the world.db
# map registry seeds, the active map ('default') loads from its compiled .map, and the starting
# map's initial spawn point resolves to a valid (walkable, in-bounds) tile. Reads the
# server's log file rather than stdout. Exits non-zero on failure.
#
#   world_boot_verify.ps1 [-Configuration Debug|Release]

param(
	[ValidateSet('Debug', 'Release')][string]$Configuration = 'Debug',
	[string]$MSBuild = 'C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe'
)

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$platform = 'x64'
$exe = Join-Path $repoRoot ("build\bin\{0}\{1}\worldserver.exe" -f $platform, $Configuration.ToLower())
$assets = Join-Path $repoRoot 'assets'
$testDir = Join-Path $repoRoot 'build\worldtest'

function Fail([string]$message) {
	Write-Output "FAIL: $message"
	exit 1
}

# The world server reads the compiled map; make sure it exists (Phase A output).
if (-not (Test-Path (Join-Path $assets 'shared\maps\default.map'))) {
	Fail 'assets/shared/maps/default.map missing - run map_convert_verify.ps1 first'
}

Write-Output "[1/3] building worldserver ($Configuration)"
& $MSBuild (Join-Path $repoRoot 'projects\server\server.vcxproj') `
	/p:Configuration=$Configuration /p:Platform=$platform "/p:SolutionDir=$repoRoot\" /m /v:minimal /nologo
if ($LASTEXITCODE -ne 0) { Fail 'worldserver build failed' }
if (-not (Test-Path $exe)) { Fail "worldserver.exe not found at $exe" }

Write-Output '[2/3] booting against fresh databases'
if (Test-Path $testDir) { Remove-Item $testDir -Recurse -Force }
New-Item -ItemType Directory -Force $testDir | Out-Null
# stage the server's OWN assets (db migrations + its own .map copy) into the throwaway run dir,
# exactly as the real run/server deploy does - the server reads db + maps from here (assets_dir).
& (Join-Path $PSScriptRoot 'deploy_assets.ps1') -Side server -Dest $testDir | Out-Null

$config = [ordered]@{
	bind_address = '127.0.0.1'
	port         = 18201
	max_players  = 50
	databases    = [ordered]@{
		player   = 'data/player.db'
		gamedata = 'data/gamedata.db'
		world    = 'data/world.db'
	}
	assets_dir   = $testDir
}
Set-Content -Path (Join-Path $testDir 'worldserver.json') `
	-Value ($config | ConvertTo-Json) -Encoding utf8

Push-Location $testDir
try {
	# The server logs warnings to stderr (e.g. gamedata has no migrations yet); under
	# PowerShell those surface as NativeCommandError, so relax error handling around the
	# call and discard its console output - assertions read the log file instead.
	$saved = $ErrorActionPreference
	$ErrorActionPreference = 'Continue'
	& $exe 2>&1 | Out-Null
	$ErrorActionPreference = $saved
}
finally {
	Pop-Location
}

Write-Output '[3/3] checking registry + spawn validation'
$logPath = Join-Path $testDir 'worldserver.log'
if (-not (Test-Path $logPath)) { Fail "no worldserver.log produced at $logPath" }
$log = Get-Content $logPath -Raw

if ($log -notmatch "active map 'default' loaded") { Fail "active map 'default' not loaded from registry" }
if ($log -notmatch 'initial spawn \(134,37\) dir 4 is valid') { Fail 'starting spawn did not validate at (134,37)' }
if (-not (Test-Path (Join-Path $testDir 'data\world.db'))) { Fail 'world.db was not created' }

Write-Output "PASS: world registry seeded, 'default' active and loaded, initial spawn (134,37) valid"
exit 0
