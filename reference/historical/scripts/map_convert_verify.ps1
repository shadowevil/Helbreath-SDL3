# map_convert_verify.ps1 - Phase A auto-test for the .amd -> .map pipeline.
#
# Builds assetc, converts original/Files/MAPDATA/default.amd into assets/shared/maps/default.map
# plus its sidecars, and asserts the converter's built-in round-trip verification passes
# (the .map + sidecars reproduce the source under the intended transforms). Exits non-zero
# on any failure so it can gate CI / unattended runs.
#
#   map_convert_verify.ps1 [-Map <name>] [-Configuration Debug|Release]
#
# -Map defaults to "default"; the source is <repo>\original\Files\MAPDATA\<Map>.amd and the
# output is <repo>\assets\shared\maps\<Map>.map.

param(
	[string]$Map = 'default',
	[ValidateSet('Debug', 'Release')][string]$Configuration = 'Debug',
	[string]$MSBuild = 'C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe'
)

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$platform = 'x64'
$assetc = Join-Path $repoRoot ("build\bin\{0}\{1}\assetc.exe" -f $platform, $Configuration.ToLower())
$inputAmd = Join-Path $repoRoot ("original\Files\MAPDATA\{0}.amd" -f $Map)
$outputMap = Join-Path $repoRoot ("assets\shared\maps\{0}.map" -f $Map)
$registry = Join-Path $repoRoot 'docs\analysis\map_data\tile_registry.json'
$tilesDir = Join-Path $repoRoot 'build\png_sprites'

function Fail([string]$message) {
	Write-Output "FAIL: $message"
	exit 1
}

if (-not (Test-Path $inputAmd)) { Fail "source map not found: $inputAmd" }
if (-not (Test-Path $tilesDir)) { Fail "tile pak source not found: $tilesDir" }

Write-Output "[1/3] building assetc ($Configuration)"
& $MSBuild (Join-Path $repoRoot 'projects\tools\assetc\assetc.vcxproj') `
	/p:Configuration=$Configuration /p:Platform=$platform "/p:SolutionDir=$repoRoot\" /m /v:minimal /nologo
if ($LASTEXITCODE -ne 0) { Fail "assetc build failed" }
if (-not (Test-Path $assetc)) { Fail "assetc.exe not found at $assetc" }

Write-Output "[2/3] converting + verifying $Map.amd (registry + tile_id encoding)"
& $assetc map $inputAmd $Map $outputMap $registry $tilesDir
if ($LASTEXITCODE -ne 0) { Fail "conversion / round-trip verification failed for $Map" }

Write-Output "[3/3] checking outputs"
$expected = @(
	$outputMap,
	$registry,
	(Join-Path $repoRoot ("docs\analysis\map_data\{0}.mapobj.json" -f $Map)),
	(Join-Path $repoRoot ("docs\analysis\map_data\{0}.maptele.json" -f $Map))
)
foreach ($file in $expected) {
	if (-not (Test-Path $file)) { Fail "expected output missing: $file" }
}

$amdSize = (Get-Item $inputAmd).Length
$mapSize = (Get-Item $outputMap).Length
if ($mapSize -ge $amdSize) { Fail "compiled map ($mapSize B) not smaller than source ($amdSize B)" }

$ratio = [math]::Round((1 - ($mapSize / $amdSize)) * 100, 1)
Write-Output ("PASS: {0}.map round-trips; {1} B -> {2} B ({3}% smaller)" -f $Map, $amdSize, $mapSize, $ratio)
exit 0
