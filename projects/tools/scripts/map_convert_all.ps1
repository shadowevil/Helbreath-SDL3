# map_convert_all.ps1 - batch .amd -> .map conversion for every original map.
#
# Follows the SAME per-map path as the first default.amd -> default.map conversion (and
# map_convert_verify.ps1): for each map it runs
#   assetc map <input.amd> <internal_name> <output.map> <registry> <tiles_dir>
# which converts to the compiled .map (HBM1 v2, single tile_id plane) + the two server-owned
# sidecars, grows the APPEND-ONLY tile registry, and verifies the result round-trips against
# the source (exit 0 = converted + verified, non-zero = failure).
#
# Source set: original\Files\MAPDATA\*.amd (the complete canonical set). Maps are processed in
# deterministic case-insensitive order. internal_name = the .amd stem lower-cased (the original
# capitalisation is stylistic; the lowercase name is the in-file identity and the .map filename,
# honouring the repo lowercase rule). `default` is skipped by default (already converted); pass
# -IncludeDefault to re-run it (idempotent - its tile_ids are already registered).
#
#   map_convert_all.ps1 [-Configuration Debug|Release] [-SkipBuild] [-IncludeDefault]
#
# Exits non-zero if any map fails to convert or round-trip, so it can gate unattended runs.

param(
	[ValidateSet('Debug', 'Release')][string]$Configuration = 'Release',
	[switch]$SkipBuild,
	[switch]$IncludeDefault,
	[string]$MSBuild = 'C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe'
)

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$platform = 'x64'
$assetc = Join-Path $repoRoot ("build\bin\{0}\{1}\assetc.exe" -f $platform, $Configuration.ToLower())
$mapDir = Join-Path $repoRoot 'original\Files\MAPDATA'
$outDir = Join-Path $repoRoot 'assets\shared\maps'
$registry = Join-Path $repoRoot 'docs\analysis\map_data\tile_registry.json'
$tilesDir = Join-Path $repoRoot 'build\png_sprites'
$tilesPak = Join-Path $repoRoot 'assets\client\sprites\tiles.pak'

function Fail([string]$message) {
	Write-Output "FAIL: $message"
	exit 1
}

if (-not (Test-Path $mapDir)) { Fail "map source dir not found: $mapDir" }
if (-not (Test-Path $tilesDir)) { Fail "tile pak source not found: $tilesDir" }

if (-not $SkipBuild) {
	Write-Output "[build] assetc ($Configuration)"
	& $MSBuild (Join-Path $repoRoot 'projects\tools\assetc\assetc.vcxproj') `
		/p:Configuration=$Configuration /p:Platform=$platform "/p:SolutionDir=$repoRoot\" /m /v:minimal /nologo
	if ($LASTEXITCODE -ne 0) { Fail 'assetc build failed' }
}
if (-not (Test-Path $assetc)) { Fail "assetc.exe not found at $assetc" }

$amds = Get-ChildItem -Path $mapDir -Filter *.amd | Sort-Object { $_.BaseName.ToLowerInvariant() }

# Guard against two source files collapsing to the same lower-case internal name.
$seen = @{}
foreach ($amd in $amds) {
	$name = $amd.BaseName.ToLowerInvariant()
	if ($seen.ContainsKey($name)) { Fail "internal-name collision: '$($amd.Name)' and '$($seen[$name])' both -> '$name'" }
	$seen[$name] = $amd.Name
}

$pass = 0
$fail = 0
$skipped = 0
$failed = @()
$index = 0
$count = $amds.Count

foreach ($amd in $amds) {
	$name = $amd.BaseName.ToLowerInvariant()
	if ((-not $IncludeDefault) -and $name -eq 'default') {
		Write-Output "[skip] default (already converted)"
		$skipped++
		continue
	}
	$index++
	$out = Join-Path $outDir ("{0}.map" -f $name)
	Write-Output ("[{0}/{1}] {2} -> {3}.map" -f $index, $count, $amd.Name, $name)
	& $assetc map $amd.FullName $name $out $registry $tilesDir
	if ($LASTEXITCODE -eq 0) { $pass++ } else { $fail++; $failed += $name }
}

Write-Output ''
Write-Output ("=== batch complete: {0} converted+verified, {1} failed, {2} skipped ===" -f $pass, $fail, $skipped)
if ($fail -gt 0) {
	Write-Output ("FAILED MAPS: " + ($failed -join ', '))
	exit 1
}

# Always rebuild the runtime tile art from the now-grown registry so it covers every map's
# tiles (not just the first map's). The current tiles.pak holds only the tiles registered so
# far; without this, maps that introduced new tiles would have no art.
Write-Output ''
Write-Output '[tiles] rebuilding tiles.pak from the full registry'
& $assetc tiles $registry $tilesPak $tilesDir
if ($LASTEXITCODE -ne 0) { Fail 'tiles.pak rebuild failed' }

Write-Output 'PASS: every map converted and round-trips; tiles.pak rebuilt'
exit 0
