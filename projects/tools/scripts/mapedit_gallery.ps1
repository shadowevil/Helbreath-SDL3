# mapedit_gallery.ps1 - generation quality gallery: runs curated mapedit scenarios,
# collects screenshots and solver metrics under build\gallery\<run-label>\.
# Usage: powershell -File projects\tools\scripts\mapedit_gallery.ps1 [-Label baseline]
param(
	[string]$Label = "baseline"
)

$ErrorActionPreference = "Stop"
$repoRoot = Resolve-Path (Join-Path $PSScriptRoot "..\..\..")
Set-Location $repoRoot
$exe = Join-Path $repoRoot "build\bin\x64\debug\mapedit.exe"
if (-not (Test-Path $exe)) { throw "build mapedit first: $exe" }
$outDir = Join-Path $repoRoot "build\gallery\$Label"
New-Item -ItemType Directory -Force $outDir | Out-Null
Add-Type -AssemblyName System.Drawing

# name, args (without shot), view
$scenarios = @(
	@{ name = "classic_south_world";  args = @("--autotest-place", "middleland:0,0;aresden:111,524") },
	@{ name = "classic_south_close";  args = @("--autotest-place", "middleland:0,0;aresden:111,524", "--autotest-view", "190,524,1.0") },
	@{ name = "towns_world";          args = @("--autotest-place", "aresden:0,0;elvine:300,0") },
	@{ name = "towns_close";          args = @("--autotest-place", "aresden:0,0;elvine:300,0", "--autotest-view", "300,150,1.0") },
	@{ name = "elvine_hunt_close";    args = @("--autotest-place", "elvine:0,0;huntzone1:51,300", "--autotest-view", "150,300,1.0") },
	@{ name = "biome_clash_close";    args = @("--autotest-place", "middleland:0,0;icebound:525,112", "--autotest-view", "525,260,1.0") },
	@{ name = "shoreline_world";      args = @("--autotest-place", "aresden:0,0", "--autotest-bounds", "-48,-32,396,364", "--autotest-fill", "19:-8,-8") },
	@{ name = "shoreline_close";      args = @("--autotest-place", "aresden:0,0", "--autotest-bounds", "-48,-32,396,364", "--autotest-fill", "19:-8,-8", "--autotest-view", "0,150,1.0") },
	@{ name = "rect_edge_close";      args = @("--autotest-place", "aresden:0,0", "--autotest-rect", "270,60,90,60", "--autotest-view", "300,90,1.0") },
	@{ name = "brush_water_close";    args = @("--autotest-place", "aresden:0,0", "--autotest-paint", "19:20,40:8", "--autotest-view", "66,82,1.0") }
)

$summary = @()
foreach ($scenario in $scenarios)
{
	$name = $scenario.name
	Write-Host "scenario: $name"
	$bmp = Join-Path $outDir "$name.bmp"
	$runArgs = $scenario.args + @("--autotest-frames", "240", "--autotest-shot", $bmp)
	& $exe @runArgs | Out-Null

	if (Test-Path $bmp)
	{
		$png = Join-Path $outDir "$name.png"
		$image = [System.Drawing.Image]::FromFile($bmp)
		$image.Save($png, [System.Drawing.Imaging.ImageFormat]::Png)
		$image.Dispose()
		Remove-Item $bmp -Confirm:$false
	}

	# pull this run's solver lines from the log (log truncates per run)
	$log = Join-Path $repoRoot "mapedit.log"
	$lines = Select-String -Path $log -Pattern "solved in|no canonical|unsatisfiable|fill id|dropped|band " |
		ForEach-Object { $_.Line }
	foreach ($line in $lines) { $summary += "[$name] $line" }
}

$summaryPath = Join-Path $outDir "summary.txt"
$summary | Out-File -Encoding ascii $summaryPath
Write-Host "gallery written to $outDir"
Get-Content $summaryPath | Select-String "solved in|no canonical|unsatisfiable" | Select-Object -First 30