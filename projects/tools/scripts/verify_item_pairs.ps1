# Audits every combined item pak in assets/client/sprites/items: compares the male side
# (sprite 0, stand_peace) against the female side (sprite 12) and rates how confident
# we are that both show the SAME item with gender-appropriate shaping.
#
# Signals: average color distance (a faction/color mismatch screams here), opaque
# pixel mass ratio, and placeholder detection (single-sex items are expected for
# some entries). Outputs build/itemreview/report.txt plus contact sheets
# (build/itemreview/pairs_N.png) showing male|female front-facing stand frames.

$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.Drawing
$repo = Resolve-Path (Join-Path $PSScriptRoot "..\..\..")
$paktool = Join-Path $repo "build\bin\x64\debug\paktool.exe"
$itemsDir = Join-Path $repo "assets\client\sprites\items"
$reviewDir = Join-Path $repo "build\itemreview"
New-Item -ItemType Directory -Force $reviewDir | Out-Null

function Get-FrontFrame($manifest, $sheetDir, $pakName, $spriteIndex) {
	# returns @{bitmap; isPlaceholder} for the front-facing (direction 4) first frame
	$sprite = $manifest.sprites[$spriteIndex]
	$sheet = Join-Path $sheetDir ("{0}_{1:d3}.png" -f $pakName, $spriteIndex)
	if (-not (Test-Path $sheet)) { return $null }
	$img = [System.Drawing.Bitmap]::FromFile($sheet)
	$frames = $sprite.frames
	if ($frames.Count -eq 1 -and $frames[0].width -eq 56 -and $frames[0].height -eq 14) {
		$img.Dispose()
		return @{ placeholder = $true }
	}
	$fpd = [Math]::Max(1, [int]($frames.Count / 8))
	$f = $frames[[Math]::Min(4 * $fpd, $frames.Count - 1)]
	if ($f.width -lt 1 -or $f.height -lt 1) { $img.Dispose(); return $null }
	$crop = $img.Clone((New-Object System.Drawing.Rectangle $f.x, $f.y, $f.width, $f.height), $img.PixelFormat)
	$img.Dispose()
	return @{ placeholder = $false; bitmap = $crop }
}

function Get-Stats($bitmap) {
	[long]$sr = 0; [long]$sg = 0; [long]$sb = 0; $n = 0
	for ($x = 0; $x -lt $bitmap.Width; $x++) {
		for ($y = 0; $y -lt $bitmap.Height; $y++) {
			$p = $bitmap.GetPixel($x, $y)
			if ($p.A -lt 200) { continue }
			$sr += $p.R; $sg += $p.G; $sb += $p.B; $n++
		}
	}
	if ($n -eq 0) { return $null }
	return @{ r = $sr / $n; g = $sg / $n; b = $sb / $n; mass = $n }
}

$paks = Get-ChildItem $itemsDir -Filter "*.pak" | Sort-Object Name
$report = @()
$cells = @()

foreach ($pak in $paks) {
	$name = $pak.BaseName
	$outDir = Join-Path $reviewDir "x_$name"
	if (Test-Path $outDir) { Remove-Item $outDir -Recurse -Force }
	& $paktool extract $pak.FullName -o $outDir | Out-Null
	$inner = Join-Path $outDir $name
	$manifest = Get-Content (Join-Path $inner "manifest.json") -Raw | ConvertFrom-Json

	$male = Get-FrontFrame $manifest $inner $name 0
	$female = Get-FrontFrame $manifest $inner $name 12

	$verdict = ""; $confidence = ""; $detail = ""
	$mBmp = $null; $fBmp = $null

	if ($null -eq $male -or $null -eq $female) {
		$verdict = "unreadable"; $confidence = "LOW"; $detail = "missing sheet"
	}
	elseif ($male.placeholder -and $female.placeholder) {
		$verdict = "both placeholder"; $confidence = "LOW"; $detail = "no art either side"
	}
	elseif ($male.placeholder -or $female.placeholder) {
		$side = if ($male.placeholder) { "female-only" } else { "male-only" }
		$verdict = "single-sex ($side)"; $confidence = "HIGH"
		$detail = "gender-limited item by design"
		if (-not $male.placeholder) { $mBmp = $male.bitmap }
		if (-not $female.placeholder) { $fBmp = $female.bitmap }
	}
	else {
		$mBmp = $male.bitmap; $fBmp = $female.bitmap
		$ms = Get-Stats $mBmp; $fs = Get-Stats $fBmp
		if ($null -eq $ms -or $null -eq $fs) {
			$verdict = "empty frame"; $confidence = "LOW"; $detail = "no opaque pixels in stand frame"
		}
		else {
			$dist = [Math]::Sqrt([Math]::Pow($ms.r - $fs.r, 2) + [Math]::Pow($ms.g - $fs.g, 2) + [Math]::Pow($ms.b - $fs.b, 2))
			$ratio = [Math]::Max($ms.mass, $fs.mass) / [Math]::Max(1, [Math]::Min($ms.mass, $fs.mass))
			$detail = "color dist {0:N0}, mass ratio {1:N1}" -f $dist, $ratio
			if ($dist -lt 35 -and $ratio -lt 3.5) { $verdict = "pair matches"; $confidence = "HIGH" }
			elseif ($dist -lt 75 -and $ratio -lt 6) { $verdict = "plausible pair"; $confidence = "MEDIUM" }
			else { $verdict = "MISMATCH?"; $confidence = "LOW" }
		}
	}

	$report += [pscustomobject]@{ name = $name; verdict = $verdict; confidence = $confidence; detail = $detail }
	$cells += ,@($name, $mBmp, $fBmp, $confidence)
	Remove-Item $outDir -Recurse -Force
}

# ------------------------------------------------------------- contact sheets ---
$cellW = 150; $cellH = 130; $perRow = 6; $perSheet = 24
$font = New-Object System.Drawing.Font "Tahoma", 8
$sheetIndex = 0
for ($start = 0; $start -lt $cells.Count; $start += $perSheet) {
	$batch = $cells[$start..([Math]::Min($start + $perSheet - 1, $cells.Count - 1))]
	$rows = [Math]::Ceiling($batch.Count / $perRow)
	$sheetBmp = New-Object System.Drawing.Bitmap ($cellW * $perRow), ($cellH * $rows)
	$gfx = [System.Drawing.Graphics]::FromImage($sheetBmp)
	$gfx.Clear([System.Drawing.Color]::FromArgb(255, 124, 124, 124))
	for ($i = 0; $i -lt $batch.Count; $i++) {
		$cell = $batch[$i]
		$cx = ($i % $perRow) * $cellW; $cy = [Math]::Floor($i / $perRow) * $cellH
		$label = "$($cell[0]) [$($cell[3])]"
		$gfx.DrawString($label, $font, [System.Drawing.Brushes]::Black, $cx + 2, $cy + 2)
		if ($cell[1]) { $gfx.DrawImage($cell[1], $cx + 14, $cy + 22, $cell[1].Width * 1.4, $cell[1].Height * 1.4) }
		if ($cell[2]) { $gfx.DrawImage($cell[2], $cx + 80, $cy + 22, $cell[2].Width * 1.4, $cell[2].Height * 1.4) }
	}
	$gfx.Dispose()
	$sheetBmp.Save((Join-Path $reviewDir ("pairs_{0}.png" -f $sheetIndex)))
	$sheetBmp.Dispose()
	$sheetIndex++
}
foreach ($cell in $cells) { if ($cell[1]) { $cell[1].Dispose() }; if ($cell[2]) { $cell[2].Dispose() } }

$report | Sort-Object @{ Expression = { switch ($_.confidence) { "LOW" { 0 } "MEDIUM" { 1 } default { 2 } } } }, name |
	Format-Table -AutoSize | Out-String | Set-Content (Join-Path $reviewDir "report.txt") -Encoding utf8

$low = @($report | Where-Object { $_.confidence -eq "LOW" }).Count
$med = @($report | Where-Object { $_.confidence -eq "MEDIUM" }).Count
$high = @($report | Where-Object { $_.confidence -eq "HIGH" }).Count
Write-Host ("audited {0} paks: HIGH {1}, MEDIUM {2}, LOW {3}; {4} contact sheet(s) + report.txt in build/itemreview" -f $report.Count, $high, $med, $low, $sheetIndex)
$report | Where-Object { $_.confidence -ne "HIGH" } | Sort-Object confidence, name | Format-Table -AutoSize