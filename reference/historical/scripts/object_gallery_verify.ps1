# object_gallery_verify.ps1 - O2 screenshot test for the runtime object art (objects.pak).
#
# Builds the client, deploys objects.pak + object_registry.json into run/client, then renders the
# DEF_CLAUDE_TESTING object gallery (--start-screen objects-test:<category>) once per object class
# to a screenshot. The gallery draws every object on a MAGENTA backdrop so the keyed (colorkey->alpha)
# transparency is obvious - it confirms objects.pak decodes and that the bake + pivots render.
# Screenshots land in build/screenshots/objects_<category>.png. Exits non-zero on any failure.
#
#   object_gallery_verify.ps1 [-Configuration Debug|Release] [-Frames N]

param(
	[ValidateSet('Debug', 'Release')][string]$Configuration = 'Debug',
	[int]$Frames = 4,
	[string]$MSBuild = 'C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe'
)

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$platform = 'x64'
$binDir = Join-Path $repoRoot ("build\bin\{0}\{1}" -f $platform, $Configuration.ToLower())
$client = Join-Path $binDir 'client.exe'
$runClient = Join-Path $repoRoot 'run\client'
$shotDir = Join-Path $repoRoot 'build\screenshots'

function Fail([string]$message) { Write-Output "FAIL: $message"; exit 1 }

if (-not (Test-Path (Join-Path $repoRoot 'assets\client\sprites\objects.pak'))) { Fail 'assets/client/sprites/objects.pak missing - run "assetc objects" first' }
if (-not (Test-Path (Join-Path $repoRoot 'docs\analysis\map_data\object_registry.json'))) { Fail 'docs/analysis/map_data/object_registry.json missing - run "assetc objreg" first' }

Write-Output "[1/3] building client ($Configuration)"
& $MSBuild (Join-Path $repoRoot 'projects\client\client.vcxproj') `
	/p:Configuration=$Configuration /p:Platform=$platform "/p:SolutionDir=$repoRoot\" /m /v:minimal /nologo
if ($LASTEXITCODE -ne 0) { Fail 'client build failed' }
if (-not (Test-Path $client)) { Fail "client.exe not found at $client" }

# objects.pak is part of the client deploy (run/client/sprites/objects.pak). The object registry is
# pipeline data that is NEVER deployed - the dev gallery needs it only to enumerate ids/categories,
# so stage it into run/client/maps TRANSIENTLY for the test and remove it after, leaving the client
# run free of pipeline data.
Write-Output '[2/3] rendering the gallery per object category (registry staged transiently)'
$registryDst = Join-Path $runClient 'maps\object_registry.json'
New-Item -ItemType Directory -Force $shotDir | Out-Null
$categories = @('decal', 'tree', 'building', 'object')
$allOk = $true
try {
	# stage the registry only for the duration of the render, INSIDE the try so the finally always
	# removes it even on an interrupt - pipeline data must never persist in the client run.
	Copy-Item (Join-Path $repoRoot 'docs\analysis\map_data\object_registry.json') $registryDst -Force
	foreach ($category in $categories) {
		$shot = Join-Path $shotDir ("objects_{0}.png" -f $category)
		if (Test-Path $shot) { Remove-Item $shot -Force }
		Push-Location $runClient
		try {
			$ErrorActionPreference = 'Continue'
			& $client --start-screen "objects-test:$category" --frames $Frames --screenshot $shot 2>&1 | Out-Null
		}
		finally { Pop-Location }
		if (Test-Path $shot) { Write-Output ("  {0,-9} {1:N0} bytes" -f $category, (Get-Item $shot).Length) }
		else { Write-Output "  $category : NO SCREENSHOT"; $allOk = $false }
	}
}
finally {
	# keep the client run clean: the registry is pipeline data, never a deployed client asset
	if (Test-Path $registryDst) { Remove-Item $registryDst -Force }
}

if (-not $allOk) { Fail 'one or more gallery screenshots were not produced' }
Write-Output 'PASS: object gallery rendered for every category (see build/screenshots/objects_*.png)'
exit 0
