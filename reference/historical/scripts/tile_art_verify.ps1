# tile_art_verify.ps1 - Phase H2 auto-test for the runtime tile art pak.
#
# Builds assetc, then builds the runtime tile art (assets/client/sprites/tiles.pak) from the tile
# registry and asserts the converter's built-in verification passes (every tile_id round-trips
# to a 32x32, fully opaque, pixel-identical cell). Also checks the output exists and holds no
# more pixel data than the registered tiles need (i.e. it ships exactly the tiles, not whole
# source paks). Exits non-zero on any failure so it can gate CI / unattended runs.
#
#   tile_art_verify.ps1 [-Configuration Debug|Release]
#
# The tile registry (docs/analysis/map_data/tile_registry.json) must already exist; run
# map_convert_verify.ps1 first if it does not.

param(
	[ValidateSet('Debug', 'Release')][string]$Configuration = 'Debug',
	[string]$MSBuild = 'C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe'
)

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$platform = 'x64'
$assetc = Join-Path $repoRoot ("build\bin\{0}\{1}\assetc.exe" -f $platform, $Configuration.ToLower())
$registry = Join-Path $repoRoot 'docs\analysis\map_data\tile_registry.json'
$tilesDir = Join-Path $repoRoot 'build\png_sprites'
$outPak = Join-Path $repoRoot 'assets\client\sprites\tiles.pak'

# One ground tile is 32x32 RGBA; the output must not carry materially more pixel data than the
# registered tiles need (allowing packing padding + per-sheet PNG overhead).
$tilePixels = 32
$bytesPerPixel = 4
$slackFactor = 4

function Fail([string]$message) {
	Write-Output "FAIL: $message"
	exit 1
}

if (-not (Test-Path $registry)) { Fail "tile registry not found: $registry (run map_convert_verify.ps1 first)" }
if (-not (Test-Path $tilesDir)) { Fail "tile pak source not found: $tilesDir" }

Write-Output "[1/3] building assetc ($Configuration)"
& $MSBuild (Join-Path $repoRoot 'projects\tools\assetc\assetc.vcxproj') `
	/p:Configuration=$Configuration /p:Platform=$platform "/p:SolutionDir=$repoRoot\" /m /v:minimal /nologo
if ($LASTEXITCODE -ne 0) { Fail "assetc build failed" }
if (-not (Test-Path $assetc)) { Fail "assetc.exe not found at $assetc" }

Write-Output "[2/3] building + verifying tiles.pak from the registry"
& $assetc tiles $registry $outPak $tilesDir
if ($LASTEXITCODE -ne 0) { Fail "tile art build / verification failed" }
if (-not (Test-Path $outPak)) { Fail "expected output missing: $outPak" }

Write-Output "[3/3] checking the pak ships only the registered tiles"
$registered = (Get-Content $registry -Raw | ConvertFrom-Json).tile_count
if (-not $registered -or $registered -lt 1) { Fail "registry reports no tiles" }
$tileBytes = $registered * $tilePixels * $tilePixels * $bytesPerPixel
$pakSize = (Get-Item $outPak).Length
if ($pakSize -gt ($tileBytes * $slackFactor)) {
	Fail ("tiles.pak ({0} B) is far larger than the {1} registered tiles need ({2} B raw) - is it shipping whole source paks?" -f $pakSize, $registered, $tileBytes)
}

Write-Output ("PASS: tiles.pak verified; {0} tiles, {1} B ({2} B raw tile pixels)" -f $registered, $pakSize, $tileBytes)
exit 0
