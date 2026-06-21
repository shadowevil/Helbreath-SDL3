# bake_holiday_tiles.ps1 - bake the seasonal building-interior tile overlays.
#
# The building interiors (warehouses, shops, blacksmiths, wizard tower) share the Tile406-421 ground
# set. Each holiday is a re-skin of just those tiles, shipped as a small sparse overlay
# (sprites/tiles_<tag>.pak pixels + data/tiles_<tag>.json index, under assets/client) baked by 'assetc tiles-variant' from the
# matching <Prefix>_Tile406-421.pak source pak. The client overlays the active holiday's tiles at
# runtime (see shared/game/holiday.h). This is the seasonal counterpart of map_convert_all's tiles.pak
# rebuild; run it whenever the holiday source art changes.
#
#   bake_holiday_tiles.ps1 [-Configuration Debug|Release] [-SkipBuild]

param(
	[ValidateSet('Debug', 'Release')][string]$Configuration = 'Release',
	[switch]$SkipBuild,
	[string]$MSBuild = 'C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe'
)

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$platform = 'x64'
$assetc = Join-Path $repoRoot ("build\bin\{0}\{1}\assetc.exe" -f $platform, $Configuration.ToLower())
$registry = Join-Path $repoRoot 'docs\analysis\map_data\tile_registry.json'
$refDir = Join-Path $repoRoot 'reference\PNG_SPRITES'
$tilesDir = Join-Path $repoRoot 'build\png_sprites'
$spritesOut = Join-Path $repoRoot 'assets\client\sprites' # the .pak pixels live here
$dataOut = Join-Path $repoRoot 'assets\client\data'       # the sidecar .json (data) lives here
$origPak = 'Tile406-421' # the normal ground these overlays re-skin

# holiday tag (lowercase, matches shared/game/holiday.h holiday_tag) -> source pak prefix in reference.
$holidays = @(
	@{ tag = 'christmas';   prefix = 'Christmas' },
	@{ tag = 'easter';      prefix = 'Easter' },
	@{ tag = 'halloween';   prefix = 'Halloween' },
	@{ tag = 'carnival';    prefix = 'Carnival' },
	@{ tag = 'day_of_dead'; prefix = 'DayOfDead' }
)

function Fail([string]$message) { Write-Output "FAIL: $message"; exit 1 }

if (-not $SkipBuild) {
	Write-Output "[build] assetc ($Configuration)"
	& $MSBuild (Join-Path $repoRoot 'projects\tools\assetc\assetc.vcxproj') `
		/p:Configuration=$Configuration /p:Platform=$platform "/p:SolutionDir=$repoRoot\" /m /v:minimal /nologo
	if ($LASTEXITCODE -ne 0) { Fail 'assetc build failed' }
}
if (-not (Test-Path $assetc)) { Fail "assetc.exe not found at $assetc" }
if (-not (Test-Path $registry)) { Fail "tile registry not found at $registry" }

foreach ($h in $holidays) {
	$srcName = "$($h.prefix)_Tile406-421.pak"
	$src = Join-Path $refDir $srcName
	if (-not (Test-Path $src)) { Fail "source pak not found: $src" }
	Copy-Item $src (Join-Path $tilesDir $srcName) -Force

	$outPak = Join-Path $spritesOut ("tiles_{0}.pak" -f $h.tag)
	$outJson = Join-Path $dataOut ("tiles_{0}.json" -f $h.tag)
	Write-Output ("[bake] {0,-12} <- {1}" -f $h.tag, $srcName)
	& $assetc tiles-variant $registry $origPak "$($h.prefix)_Tile406-421" $outPak $outJson $tilesDir
	if ($LASTEXITCODE -ne 0) { Fail "bake failed for $($h.tag)" }
}

# retire the obsolete single-holiday overlay (superseded by tiles_christmas.*)
foreach ($p in @((Join-Path $spritesOut 'tiles_holiday.pak'), (Join-Path $spritesOut 'tiles_holiday.json'),
		(Join-Path $dataOut 'tiles_holiday.json'))) {
	if (Test-Path $p) { Remove-Item $p -Force; Write-Output ("[clean] removed " + (Split-Path $p -Leaf)) }
}

Write-Output ("PASS: baked {0} holiday overlays into {1}" -f $holidays.Count, $spritesOut)
exit 0
