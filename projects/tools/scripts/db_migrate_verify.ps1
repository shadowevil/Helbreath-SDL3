# db_migrate_verify.ps1 - Phase B auto-test for the versioned .sql migration system.
#
# Boots the login server briefly (--run-seconds, debug/testing only) against a fresh,
# isolated database under build/, with an explicit config whose assets_dir points at a
# staged server run dir. Confirms the server applies the versioned .sql player migrations
# (staged into the run dir as db/player) and reaches the expected schema version. Reads the
# server's log file (not stdout) so it never depends on console stream capture. Exits
# non-zero on failure.
#
#   db_migrate_verify.ps1 [-Configuration Debug|Release]
#
# Note: requires a debug/testing build (the --run-seconds flag is wrapped in
# DEF_CLAUDE_TESTING), so Release is rejected.

param(
	[ValidateSet('Debug')][string]$Configuration = 'Debug',
	[string]$MSBuild = 'C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe'
)

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$platform = 'x64'
$exe = Join-Path $repoRoot ("build\bin\{0}\{1}\loginserver.exe" -f $platform, $Configuration.ToLower())
$assets = Join-Path $repoRoot 'assets'
$testDir = Join-Path $repoRoot 'build\dbtest'

function Fail([string]$message) {
	Write-Output "FAIL: $message"
	exit 1
}

Write-Output "[1/3] building loginserver ($Configuration)"
& $MSBuild (Join-Path $repoRoot 'projects\loginserver\loginserver.vcxproj') `
	/p:Configuration=$Configuration /p:Platform=$platform "/p:SolutionDir=$repoRoot\" /m /v:minimal /nologo
if ($LASTEXITCODE -ne 0) { Fail 'loginserver build failed' }
if (-not (Test-Path $exe)) { Fail "loginserver.exe not found at $exe" }

Write-Output '[2/3] booting against a fresh database'
if (Test-Path $testDir) { Remove-Item $testDir -Recurse -Force }
New-Item -ItemType Directory -Force $testDir | Out-Null
# stage the server's OWN assets (db migrations + its own .map copy) into the throwaway run dir,
# exactly as the real run/server deploy does - the server reads its db migrations from here.
& (Join-Path $PSScriptRoot 'deploy_assets.ps1') -Side server -Dest $testDir | Out-Null

# Explicit config: assets_dir is absolute so the migrations resolve regardless of CWD,
# and the database is created inside the isolated test dir.
$config = [ordered]@{
	bind_address    = '127.0.0.1'
	port            = 18100
	max_connections = 10
	password_pepper = '00112233445566778899aabbccddeeff'
	databases       = [ordered]@{ player = 'data/player.db' }
	assets_dir      = $testDir
}
Set-Content -Path (Join-Path $testDir 'loginserver.json') `
	-Value ($config | ConvertTo-Json) -Encoding utf8

Push-Location $testDir
try {
	# Relax error handling around the native call: any stderr log line otherwise surfaces
	# as a NativeCommandError. Output is discarded; assertions read the log file.
	$saved = $ErrorActionPreference
	$ErrorActionPreference = 'Continue'
	& $exe --run-seconds 1 2>&1 | Out-Null
	$ErrorActionPreference = $saved
}
finally {
	Pop-Location
}

Write-Output '[3/3] checking migration results'
$logPath = Join-Path $testDir 'loginserver.log'
if (-not (Test-Path $logPath)) { Fail "no loginserver.log produced at $logPath" }
$log = Get-Content $logPath -Raw

if ($log -notmatch 'migrated to schema 1') { Fail 'schema 1 (accounts) migration not applied' }
if ($log -notmatch 'migrated to schema 2') { Fail 'schema 2 (characters) migration not applied' }
if ($log -notmatch 'open \(schema 2\)') { Fail 'database did not reach schema version 2' }
if (-not (Test-Path (Join-Path $testDir 'data\player.db'))) { Fail 'player.db was not created' }

Write-Output 'PASS: player.db migrated to schema 2 from versioned .sql files'
exit 0
