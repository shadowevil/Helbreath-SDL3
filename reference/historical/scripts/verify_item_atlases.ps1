# Verifies the item atlases end to end:
#   A. STRUCTURE - every atlas frame traces back to its recipe source frame with
#      matching dimensions, pivots and sampled pixels (catches merge/order errors).
#   B. COVERAGE - every item's ground/pack/equip views resolve or fail for a stated
#      reason (sheet absent from this pak generation / frame beyond the sheet /
#      slot beyond the pak) - catches silent truncation.
#   C. MAP CONSISTENCY - recomputed view frames match assets/client/items.json exactly.
# Output: console summary + build/itemreview/atlas_audit.txt

$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.Drawing
$repo = Resolve-Path (Join-Path $PSScriptRoot "..\..\..")
$paktool = Join-Path $repo "build\bin\x64\debug\paktool.exe"
$work = Join-Path $repo "build\itemreview\atlasverify"
New-Item -ItemType Directory -Force $work | Out-Null
$report = @()

# ------------------------------------------------------------- extract sources ---
$atlasDir = Join-Path $work "atlas"
if (-not (Test-Path (Join-Path $atlasDir "item_atlases\manifest.json"))) {
	& $paktool extract (Join-Path $repo "assets\client\sprites\item_atlases.pak") -o $atlasDir | Out-Null
}
$atlasManifest = Get-Content (Join-Path $atlasDir "item_atlases\manifest.json") -Raw | ConvertFrom-Json
$sourceCache = @{}
function Get-Source($pak) {
	if (-not $sourceCache.ContainsKey($pak)) {
		$dir = Join-Path $work $pak
		if (-not (Test-Path (Join-Path $dir "$pak\manifest.json"))) {
			& $paktool extract (Join-Path $repo "build\png_sprites\$pak.pak") -o $dir | Out-Null
		}
		$sourceCache[$pak] = @{
			manifest = Get-Content (Join-Path $dir "$pak\manifest.json") -Raw | ConvertFrom-Json
			dir = Join-Path $dir $pak
			bitmaps = @{}
		}
	}
	return $sourceCache[$pak]
}
function Get-SheetBitmap($entry, $spriteIndex) {
	if (-not $entry.bitmaps.ContainsKey($spriteIndex)) {
		$name = Split-Path $entry.dir -Leaf
		$file = @("png", "bmp") | ForEach-Object { Join-Path $entry.dir ("{0}_{1:d3}.{2}" -f $name, $spriteIndex, $_) } | Where-Object { Test-Path $_ } | Select-Object -First 1
		$entry.bitmaps[$spriteIndex] = [System.Drawing.Bitmap]::FromFile($file)
	}
	return $entry.bitmaps[$spriteIndex]
}

# --------------------------------------------------- A: structural verification ---
$recipe = Get-Content (Join-Path $repo "projects\tools\assetc\recipes\item_atlases.json") -Raw | ConvertFrom-Json
$atlasBitmaps = @{}
$structureBad = 0
$structureChecked = 0
for ($s = 0; $s -lt $recipe.sprites.Count; $s++) {
	$atlasSprite = $atlasManifest.sprites[$s]
	$trimmed = [bool]$recipe.sprites[$s].trim_to_content
	$atlasBitmaps[$s] = [System.Drawing.Bitmap]::FromFile((Join-Path $atlasDir ("item_atlases\item_atlases_{0:d3}.png" -f $s)))
	$atlasIndex = 0
	foreach ($chunk in $recipe.sprites[$s].frames) {
		$pak = [System.IO.Path]::GetFileNameWithoutExtension($chunk.source_pak)
		$src = Get-Source $pak
		for ($f = $chunk.first; $f -le $chunk.last; $f++) {
			$sourceFrame = $src.manifest.sprites[$chunk.sprite].frames[$f]
			$atlasFrame = $atlasSprite.frames[$atlasIndex]
			$problems = @()
			# trim_to_content sprites (item icons) crop each frame to its content and roll the removed
			# top-left padding into the pivot: atlas size <= source, pivot offset by the crop. Recover the
			# crop offset from the pivot delta; untrimmed sprites keep (0,0) and the exact size/pivot checks.
			$ox = $atlasFrame.pivot_x - $sourceFrame.pivot_x
			$oy = $atlasFrame.pivot_y - $sourceFrame.pivot_y
			if ($trimmed) {
				if ($ox -lt 0 -or $oy -lt 0 -or ($ox + $atlasFrame.width) -gt $sourceFrame.width -or ($oy + $atlasFrame.height) -gt $sourceFrame.height) { $problems += "trim-offset" }
			}
			else {
				if ($atlasFrame.width -ne $sourceFrame.width -or $atlasFrame.height -ne $sourceFrame.height) { $problems += "size" }
				if ($ox -ne 0 -or $oy -ne 0) { $problems += "pivot" }
			}
			if ($problems.Count -eq 0 -and $atlasFrame.width -gt 2 -and $atlasFrame.height -gt 2) {
				# sample a 3x3 grid of pixels; colorkeyed source pixels may differ in
				# alpha only, so compare RGB where the atlas pixel is opaque
				$sheet = Get-SheetBitmap $src $chunk.sprite
				$mismatch = 0
				foreach ($fx in @(0.2, 0.5, 0.8)) {
					foreach ($fy in @(0.2, 0.5, 0.8)) {
						$px = [int]($atlasFrame.width * $fx); $py = [int]($atlasFrame.height * $fy)
						$ap = $atlasBitmaps[$s].GetPixel($atlasFrame.x + $px, $atlasFrame.y + $py)
						$sp = $sheet.GetPixel($sourceFrame.x + $ox + $px, $sourceFrame.y + $oy + $py)
						if ($ap.A -gt 0 -and ($ap.R -ne $sp.R -or $ap.G -ne $sp.G -or $ap.B -ne $sp.B)) { $mismatch++ }
					}
				}
				if ($mismatch -gt 0) { $problems += "pixels($mismatch/9)" }
			}
			if ($problems.Count -gt 0) {
				$structureBad++
				$report += "STRUCTURE: atlas '$($recipe.sprites[$s].name)' frame $atlasIndex vs $pak s$($chunk.sprite) f$f : $($problems -join ',')"
			}
			$structureChecked++
			$atlasIndex++
		}
	}
	if ($atlasIndex -ne $atlasSprite.frames.Count) {
		$structureBad++
		$report += "STRUCTURE: atlas '$($recipe.sprites[$s].name)' frame count $($atlasSprite.frames.Count) != recipe total $atlasIndex"
	}
}
$report += "A. structure: $structureChecked frames traced, $structureBad problems"

# ------------------------------------------------------- B+C: coverage and map ---
function Get-Counts($pak) { @((Get-Source $pak).manifest.sprites | ForEach-Object { $_.frames.Count }) }
$groundCounts = Get-Counts "item-ground"
$packCounts = Get-Counts "item-pack"
$equipCountsM = Get-Counts "item-equipM"
$equipCountsW = Get-Counts "item-equipW"
function Get-Offsets($counts) { $o = @(); $run = 0; foreach ($c in $counts) { $o += $run; $run += $c }; return $o }
$groundOffsets = Get-Offsets $groundCounts
$packOffsets = Get-Offsets $packCounts
# Mirror the generator deletion remap (generate_item_recipes.ps1): orphan frames removed from our
# edited item-ground/item-pack source paks shift every later original frame number down. Resolve item
# views through the same map so this independent check matches items.json. sprite index is 0-based.
$deletedSourceFrames = @{ 15 = @(16, 17, 18, 19, 20) }
function Remap-DeletedFrame($sprite0, $origFrame) {
	$removed = $deletedSourceFrames[$sprite0]
	if ($null -eq $removed) { return $origFrame }
	if ($removed -contains $origFrame) { return $null }
	return $origFrame - @($removed | Where-Object { $_ -lt $origFrame }).Count
}
$equipAtlasOrder = @(1, 2, 3, 4, 5, 6, 7, 8, 11, 12, 13, 14)
$slotToSpriteM = @{ 1 = 1; 2 = 2; 3 = 3; 4 = 4; 5 = 5; 7 = 6; 8 = 7; 9 = 8; 15 = 11; 17 = 12; 20 = 13; 21 = 14 }
$slotToSpriteW = @{ 41 = 1; 42 = 2; 43 = 3; 45 = 4; 50 = 5; 51 = 6; 52 = 7; 53 = 8; 55 = 11; 57 = 12; 60 = 13; 61 = 14 }
function Get-EquipOffset($pakSprite, $female) {
	$off = 0
	if ($female) { foreach ($x in $equipAtlasOrder) { $off += $equipCountsM[$x] } }
	$counts = if ($female) { $equipCountsW } else { $equipCountsM }
	foreach ($x in $equipAtlasOrder) { if ($x -eq $pakSprite) { return $off }; $off += $counts[$x] }
	return $null
}

$items = @()
foreach ($cfg in @("Item.cfg", "Item2.cfg", "Item3.cfg")) {
	foreach ($line in Get-Content (Join-Path $repo "original\Files\GameConfigs\$cfg")) {
		if ($line -notmatch '^\s*Item\s*=\s*(.+)$') { continue }
		$tokens = -split $Matches[1]
		if ($tokens.Count -lt 26) { continue }
		$items += [pscustomobject]@{ id = [int]$tokens[0]; name = $tokens[1]; slot = [int]$tokens[13]; frame = [int]$tokens[14]; gender = [int]$tokens[20] }
	}
}
$map = @{}
# the per-item view data moved out of items.json (now the deduped display map) into the raw sidecar.
foreach ($row in ((Get-Content (Join-Path $repo "docs\analysis\item_views_raw.json") -Raw | ConvertFrom-Json).items)) { $map[[int]$row.id] = $row }
$overridesFile = Join-Path $repo "projects\tools\assetc\items_overrides.json"
$handOverrides = if (Test-Path $overridesFile) { (Get-Content $overridesFile -Raw | ConvertFrom-Json).overrides } else { $null }

$coverage = @{ ok = 0; no_slot = 0; sheet_absent = 0; frame_beyond = 0; map_mismatch = 0 }
$failures = @()
foreach ($item in $items) {
	$row = $map[$item.id]
	$views = @{ ground = $null; pack = $null; equipM = $null; equipF = $null }
	$reasons = @()
	if ($item.slot -lt 1) { $coverage.no_slot++; $reasons += "no view sprite assigned" }
	else {
		$gi = $item.slot - 1
		$gpFrame = Remap-DeletedFrame $gi $item.frame
		if ($gi -lt $groundCounts.Count) {
			if ($null -ne $gpFrame -and $gpFrame -lt $groundCounts[$gi]) { $views.ground = $groundOffsets[$gi] + $gpFrame }
			else { $reasons += "ground: frame $($item.frame) beyond sheet s$gi ($($groundCounts[$gi]) frames)"; $coverage.frame_beyond++ }
		}
		else { $reasons += "ground: slot $($item.slot) beyond pak ($($groundCounts.Count) sprites)"; $coverage.sheet_absent++ }
		if ($gi -lt $packCounts.Count) {
			if ($null -ne $gpFrame -and $gpFrame -lt $packCounts[$gi]) { $views.pack = $packOffsets[$gi] + $gpFrame }
			else { $reasons += "pack: frame $($item.frame) beyond sheet s$gi ($($packCounts[$gi]) frames)"; $coverage.frame_beyond++ }
		}
		else { $reasons += "pack: slot $($item.slot) beyond pak"; $coverage.sheet_absent++ }
		if ($slotToSpriteM.ContainsKey($item.slot)) {
			$ps = $slotToSpriteM[$item.slot]
			if ($item.frame -lt $equipCountsM[$ps]) { $views.equipM = (Get-EquipOffset $ps $false) + $item.frame }
			else { $reasons += "equipM: frame $($item.frame) beyond sheet s$ps ($($equipCountsM[$ps]) frames)"; $coverage.frame_beyond++ }
		}
		elseif ($item.slot -in @(17, 20, 21)) { $reasons += "equipM: overlay sheet absent from this pak generation (slot $($item.slot))"; $coverage.sheet_absent++ }
		if ($slotToSpriteW.ContainsKey($item.slot + 40)) {
			$ps = $slotToSpriteW[$item.slot + 40]
			if ($item.frame -lt $equipCountsW[$ps]) { $views.equipF = (Get-EquipOffset $ps $true) + $item.frame }
			else { $reasons += "equipF: frame $($item.frame) beyond sheet s$ps ($($equipCountsW[$ps]) frames)"; $coverage.frame_beyond++ }
		}
	}
	if ($reasons.Count -eq 0) { $coverage.ok++ }
	else { $failures += "$($item.id) $($item.name) (slot $($item.slot) frame $($item.frame)): $($reasons -join '; ')" }

	# C: map consistency - views resolve mechanically from slot+frame; gendered
	# armor rows differ per sex naturally because their slot values differ. Hand
	# corrections (items_overrides.json) intentionally diverge - apply them to the
	# expectations first.
	if ($row -and $handOverrides) {
		$entry = $handOverrides.($item.id.ToString())
		if ($entry) {
			foreach ($pair in @(@("ground_frame", "ground"), @("pack_frame", "pack"), @("equip_frame_male", "equipM"), @("equip_frame_female", "equipF"))) {
				if ($entry.PSObject.Properties.Name -contains $pair[0]) { $views[$pair[1]] = $entry.($pair[0]) }
			}
		}
	}
	if ($row) {
		$pairs = @(@("ground_frame", $views.ground), @("pack_frame", $views.pack), @("equip_frame_male", $views.equipM), @("equip_frame_female", $views.equipF))
		foreach ($p in $pairs) {
			$mapVal = $row.($p[0])
			$expected = $p[1]
			if (($null -eq $mapVal) -ne ($null -eq $expected) -or ($null -ne $mapVal -and $mapVal -ne $expected)) {
				$coverage.map_mismatch++
				$report += "MAP: item $($item.id) $($item.name) $($p[0]): items.json=$mapVal expected=$expected"
			}
		}
	}
}
$report += "B. coverage: $($coverage.ok) items fully resolved; $($coverage.no_slot) without view sprite; $($coverage.sheet_absent) view-sheet-absent cases; $($coverage.frame_beyond) frame-beyond-sheet cases"
$report += "C. map consistency: $($coverage.map_mismatch) mismatches vs items.json"
$report += ""
$report += "--- items with unresolved views ---"
$report += $failures

foreach ($entry in $sourceCache.Values) { foreach ($bmp in $entry.bitmaps.Values) { $bmp.Dispose() } }
foreach ($bmp in $atlasBitmaps.Values) { $bmp.Dispose() }

$report -join "`n" | Set-Content (Join-Path $repo "build\itemreview\atlas_audit.txt") -Encoding utf8
$report | Select-Object -First 6 | ForEach-Object { Write-Host $_ }
Write-Host ("full report: build/itemreview/atlas_audit.txt ({0} unresolved-view items listed)" -f $failures.Count)