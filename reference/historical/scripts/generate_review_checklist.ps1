# Composes the item review checklist (docs/analysis/item_review_checklist.md) from:
#   - the pair audit (verify_item_pairs.ps1 report: build/itemreview/report.txt)
#   - view coverage in assets/client/items.json (missing equip overlays, late-sheet views)
# LOW and MEDIUM confidence entries and view-resolution risks are marked NEEDS REVIEW.
# Run verify_item_pairs.ps1 first.

$ErrorActionPreference = "Stop"
$repo = Resolve-Path (Join-Path $PSScriptRoot "..\..\..")
$reportPath = Join-Path $repo "build\itemreview\report.txt"
if (-not (Test-Path $reportPath)) { throw "run verify_item_pairs.ps1 first" }

# parse the audit report table
$audit = @{}
foreach ($line in Get-Content $reportPath) {
	if ($line -match '^(\S+)\s+(.+?)\s+(HIGH|MEDIUM|LOW)\s+(.*)$') {
		$audit[$Matches[1]] = @{ verdict = $Matches[2].Trim(); confidence = $Matches[3]; detail = $Matches[4].Trim() }
	}
}

# per-item view data now lives in the raw sidecar (items.json became the deduped display map).
$map = (Get-Content (Join-Path $repo "docs\analysis\item_views_raw.json") -Raw | ConvertFrom-Json).items
$byModel = @{}
foreach ($row in $map) { if ($row.model) { if (-not $byModel[$row.model]) { $byModel[$row.model] = @() }; $byModel[$row.model] += $row } }

$lines = @()
$lines += "# Item review checklist"
$lines += ""
$lines += "Generated from the pair audit (male vs female art comparison) and the runtime"
$lines += "item map's view coverage. Check off entries after manual review; regenerate via"
$lines += "verify_item_pairs.ps1 + generate_review_checklist.ps1 after any pak rebuild."
$lines += ""
$lines += "Known source limitations (flagged below where they apply):"
$lines += "- Equip-panel overlays for wands, capes and helms do not exist in our item-equip"
$lines += "  source paks (the original code expects sheets 12-14 that this pak version lacks)."
$lines += "- Ground/pack icons for slot-20+ items (hero capes and other late additions)"
$lines += "  resolve into an older 'late additions' sheet whose frames do not match the item"
$lines += "  table (a cape resolves to a bowl) - these views are unreliable until a newer"
$lines += "  item-ground/item-pack source surfaces."
$lines += ""

$needsReview = @()
$clean = @()

foreach ($model in ($byModel.Keys | Sort-Object)) {
	$rows = $byModel[$model]
	$flags = @()
	$entry = $audit[$model]
	if ($entry -and $entry.confidence -ne "HIGH") {
		$flags += "$($entry.confidence) pair confidence ($($entry.detail))"
	}
	$wearableRows = @($rows | Where-Object { $_.equip_pos -ge 1 })
	$noEquip = @($wearableRows | Where-Object { $null -eq $_.equip_frame_male -and $null -eq $_.equip_frame_female })
	if ($noEquip.Count -gt 0 -and $noEquip.Count -eq $wearableRows.Count) {
		$flags += "no equip-panel overlay in source"
	}
	$lateSheet = @($rows | Where-Object { $_.ground_frame -ge 353 -or $_.pack_frame -ge 353 })
	if ($lateSheet.Count -gt 0) {
		$flags += "ground/pack views resolve into the unreliable late-additions sheet"
	}
	$noIcons = @($rows | Where-Object { $null -eq $_.ground_frame -and $null -eq $_.pack_frame })
	if ($noIcons.Count -gt 0 -and $noIcons.Count -eq $rows.Count) {
		$flags += "no ground/pack icons in this pak generation (view sprite beyond the source paks)"
	}
	$memberNames = ($rows | Sort-Object id | ForEach-Object { "$($_.name) ($($_.id))" }) -join ", "
	if ($flags.Count -gt 0) {
		$needsReview += "- [ ] **$model** - NEEDS REVIEW: $($flags -join "; "). Items: $memberNames"
	}
	else {
		$verdictText = if ($entry) { $entry.verdict } else { "no audit entry" }
		$clean += "- [x] $model - $verdictText. Items: $memberNames"
	}
}

$lines += "## Needs review ($($needsReview.Count))"
$lines += ""
$lines += $needsReview
$lines += ""
$lines += "## Verified clean ($($clean.Count))"
$lines += ""
$lines += $clean
$lines -join "`n" | Set-Content (Join-Path $repo "docs\analysis\item_review_checklist.md") -Encoding utf8
Write-Host ("checklist: {0} need review, {1} clean -> docs/analysis/item_review_checklist.md" -f $needsReview.Count, $clean.Count)