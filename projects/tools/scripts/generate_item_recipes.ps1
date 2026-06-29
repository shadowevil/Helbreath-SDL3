# Generates assetc recipes for every wearable item art block, combining male and
# female art into one pak per item (sprites 0-11 male actions, 12-23 female), plus
# the item -> art mapping seed for the gamedata item table.
#
# Ground truth: the original client's sprite load tables (appearance index -> source
# pak block) and the original server's Item.cfg/Item2.cfg/Item3.cfg (items ->
# appearance + color). Items sharing an appearance share one art pak; their color
# field becomes data. Layout rules per item type follow the HBPakEditor SpritePacker
# system (melee / bow / shield / armor).
#
# Usage: powershell -File generate_item_recipes.ps1   (from anywhere; repo-rooted)

$ErrorActionPreference = "Stop"
$repo = Resolve-Path (Join-Path $PSScriptRoot "..\..\..")
$paktool = Join-Path $repo "build\bin\x64\debug\paktool.exe"
$recipeDir = Join-Path $repo "projects\tools\assetc\recipes\items"
New-Item -ItemType Directory -Force $recipeDir | Out-Null

# ---------------------------------------------------------------- load tables ---
$gameCpp = Get-Content (Join-Path $repo "original\Client\Game.cpp")
$tables = @{}   # define -> @{ index -> @{pak; block; per_block} }

foreach ($line in $gameCpp) {
	# for-loop form: m_pSprite[DEF_SPRID_X + i + STRIDE*INDEX] = new ... CSprite(..., "Pak", i + PER*BLOCK, ...)
	if ($line -match 'm_pSprite\[DEF_SPRID_(\w+?)(?:_PIVOTPOINT)? \+ i \+ (\d+)\*(\d+)\]\s*=\s*new class CSprite\(m_hPakFile, &m_DDraw,\s*"([\w-]+)",\s*i \+ (\d+)\*(\d+)') {
		$define = $Matches[1]; $index = [int]$Matches[3]; $pak = $Matches[4]
		$per = [int]$Matches[5]; $block = [int]$Matches[6]
		if (-not $tables.ContainsKey($define)) { $tables[$define] = @{} }
		$tables[$define][$index] = @{ pak = $pak; offset = ($per * $block); per = $per }
		continue
	}
	# MakeSprite form: MakeSprite("Pak", DEF_SPRID_X + STRIDE*INDEX, COUNT, ...)
	if ($line -match 'MakeSprite\(\s*"([\w-]+)",\s*DEF_SPRID_(\w+?)(?:_PIVOTPOINT)?\s*\+\s*(\d+)\*(\d+),\s*(\d+)') {
		$pak = $Matches[1]; $define = $Matches[2]; $index = [int]$Matches[4]; $count = [int]$Matches[5]
		if (-not $tables.ContainsKey($define)) { $tables[$define] = @{} }
		$tables[$define][$index] = @{ pak = $pak; offset = 0; per = $count }
		continue
	}
}

Write-Host "load tables:"
foreach ($k in $tables.Keys | Sort-Object) { Write-Host ("  {0}: {1} entries" -f $k, $tables[$k].Count) }

# ------------------------------------------------------------------ pak counts ---
$countCache = @{}
function Get-Counts($pak) {
	if (-not $countCache.ContainsKey($pak)) {
		$path = Join-Path $repo "build\png_sprites\$pak.pak"
		if (-not (Test-Path $path)) { $countCache[$pak] = $null }
		else {
			$out = & $paktool list $path
			$countCache[$pak] = @($out | ForEach-Object { if ($_ -match "\]\s+(\d+) frames") { [int]$Matches[1] } })
		}
	}
	return $countCache[$pak]
}

# ------------------------------------------------------------------ item table ---
$items = @()
foreach ($cfg in @("Item.cfg", "Item2.cfg", "Item3.cfg")) {
	foreach ($line in Get-Content (Join-Path $repo "original\Files\GameConfigs\$cfg")) {
		if ($line -notmatch '^\s*Item\s*=\s*(.+)$') { continue }
		$tokens = -split $Matches[1]
		if ($tokens.Count -lt 26) { continue }
		$items += [pscustomobject]@{
			id = [int]$tokens[0]; name = $tokens[1]; type = [int]$tokens[2]
			equip_pos = [int]$tokens[3]; ground_sprite = [int]$tokens[13]
			ground_frame = [int]$tokens[14]; appr = [int]$tokens[17]
			gender = [int]$tokens[20]; skill = [int]$tokens[23]
			category = [int]$tokens[24]; color = [int]$tokens[25]
		}
	}
}
Write-Host ("items parsed: {0}" -f $items.Count)

# equip position -> (male table, female table, rule)
$posMap = @{
	1 = @("HEAD_M", "HEAD_W", "armor")
	2 = @("BODYARMOR_M", "BODYARMOR_W", "armor")
	3 = @("BERK_M", "BERK_W", "armor")  # arms: shirts and hauberks
	4 = @("LEGG_M", "LEGG_W", "armor")
	5 = @("BOOT_M", "BOOT_W", "armor")
	7 = @("SHIELD_M", "SHIELD_W", "shield")
	8 = @("WEAPON_M", "WEAPON_W", "weapon")
	9 = @("WEAPON_M", "WEAPON_W", "weapon")
	12 = @("MANTLE_M", "MANTLE_W", "armor")
	13 = @("BODYARMOR_M", "BODYARMOR_W", "armor") # fullbody costumes (santa)
}

# mantle/cape sheets carry the black alignment mannequin: clear NEUTRAL dark pixels
# (the gray mannequin + its anti-aliasing) while the tinted fabric survives
$keyNeutralMax = @{ 12 = 70 }

$actions = @("stand_peace","stand_combat","walk_peace","walk_combat","run","attack_peace","attack_combat","bow_attack","spell_charge","pickup","hit","dying")
$placeholder = "projects/tools/assetc/unused_placeholder.png"
$meleeMap = @(0,1,2,3,6,-1,4,-1,-1,-1,-1,-1)
$bowMap = @(0,1,2,3,6,-1,-1,4,-1,-1,-1,-1)
$shieldMap = @(0,1,2,3,6,-1,4,-1,-1,-1,5,-1)

function New-Name($raw) {
	$n = $raw.ToLower() -replace '\(.*\)', '' -replace '\+\d+', '' -replace '[^a-z0-9]', ''
	if ($n.Length -eq 0) { $n = "item" }
	return $n
}

function New-SlotSet($rule, $counts, $entry, $tolerance) {
	$slots = @()
	if ($rule -eq "armor") {
		for ($s = 0; $s -lt 12; $s++) {
			$idx = $entry.offset + $s
			if ($idx -ge $counts.Count -or $counts[$idx] -eq 0) {
				$slots += [ordered]@{ name = $actions[$s]; notes = "no art in source"; frames = @([ordered]@{ source_image = $placeholder }) }
				continue
			}
			$count = $counts[$idx]
			$slot = [ordered]@{ name = $actions[$s]; colorkey = "first_pixel"; row_group = [int]($count / 8); frames = @([ordered]@{ source_pak = "build/png_sprites/$($entry.pak).pak"; sprite = $idx; first = 0; last = ($count - 1) }) }
			if ($tolerance -gt 0) { $slot["colorkey_neutral_max"] = $tolerance }
			$slots += $slot
		}
		return $slots
	}
	$map = if ($rule -eq "bow") { $bowMap } elseif ($rule -eq "shield") { $shieldMap } else { $meleeMap }
	for ($s = 0; $s -lt 12; $s++) {
		$g = $map[$s]
		if ($g -lt 0) {
			$slots += [ordered]@{ name = $actions[$s]; notes = "unused for this item type"; frames = @([ordered]@{ source_image = $placeholder }) }
			continue
		}
		if ($rule -eq "shield") {
			$idx = $entry.offset + $g
			$count = $counts[$idx]
			$slots += [ordered]@{ name = $actions[$s]; colorkey = "first_pixel"; row_group = [int]($count / 8); frames = @([ordered]@{ source_pak = "build/png_sprites/$($entry.pak).pak"; sprite = $idx; first = 0; last = ($count - 1) }) }
		}
		else {
			$frames = @()
			$fpd = $counts[$entry.offset + $g * 8]
			for ($d = 0; $d -lt 8; $d++) {
				$idx = $entry.offset + $g * 8 + $d
				$frames += [ordered]@{ source_pak = "build/png_sprites/$($entry.pak).pak"; sprite = $idx; first = 0; last = ($counts[$idx] - 1) }
			}
			$slots += [ordered]@{ name = $actions[$s]; colorkey = "first_pixel"; row_group = $fpd; frames = $frames }
		}
	}
	return $slots
}

# ------------------------------------------------- group items by art identity ---
# GENDER RULE (decoded from the original data): gender 0 items are unisex - their
# appearance indexes BOTH sex tables (weapons/shields/capes, whose tables align).
# Gender 1/2 items are male-/female-only with their OWN appearance in their own
# table (the armor tables deliberately do not align across sexes); the male and
# female counterpart ITEMS pair up by name into one combined pak.
$wearable = $items | Where-Object { $_.appr -gt 0 -and $posMap.ContainsKey($_.equip_pos) }

function Get-BaseName($raw) {
	# ChainMail(M) / ChainMail(W) -> chainmail; DarkMageChainMailW -> darkmagechainmail
	$base = $raw -replace '\((M|W)\)', ''
	$n = New-Name $base
	return $n
}

$unisexGroups = @{}
$maleGroups = @{}
$femaleGroups = @{}
foreach ($item in $wearable) {
	$family = $posMap[$item.equip_pos][0]
	$key = "$family|$($item.appr)"
	switch ($item.gender) {
		0 { if (-not $unisexGroups[$key]) { $unisexGroups[$key] = @() }; $unisexGroups[$key] += $item }
		1 { if (-not $maleGroups[$key]) { $maleGroups[$key] = @() }; $maleGroups[$key] += $item }
		2 { if (-not $femaleGroups[$key]) { $femaleGroups[$key] = @() }; $femaleGroups[$key] += $item }
		default { if (-not $unisexGroups[$key]) { $unisexGroups[$key] = @() }; $unisexGroups[$key] += $item }
	}
}

# pair male groups with female groups by base name within the same table family
$pairs = @()
$claimedFemale = @{}
# carry the resolved item arrays straight through (no re-lookup later)
foreach ($key in @($maleGroups.Keys)) {
	$mItems = @($maleGroups[$key])
	$family = ($key -split '\|')[0]
	$mBase = Get-BaseName ($mItems | Sort-Object color, id | Select-Object -First 1).name
	$match = $null
	foreach ($fKey in @($femaleGroups.Keys)) {
		if ($claimedFemale[$fKey]) { continue }
		if (($fKey -split '\|')[0] -ne $family) { continue }
		$fBase = Get-BaseName (@($femaleGroups[$fKey]) | Sort-Object color, id | Select-Object -First 1).name
		if ($fBase -eq $mBase -or $fBase -eq ($mBase + "w") -or ($fBase + "w") -eq $mBase) { $match = $fKey; break }
	}
	$fResolved = if ($match) { $claimedFemale[$match] = $true; @($femaleGroups[$match]) } else { @() }
	$pairs += ,@($mItems, $fResolved, $mBase)
}
foreach ($fKey in @($femaleGroups.Keys)) {
	if (-not $claimedFemale[$fKey]) {
		$fItems = @($femaleGroups[$fKey])
		$fBase = Get-BaseName ($fItems | Sort-Object color, id | Select-Object -First 1).name
		$pairs += ,@(@(), $fItems, $fBase)
	}
}

$usedNames = @{}
$artMap = @()
$generated = 0
$skipped = @()

function New-PlaceholderSet {
	$set = @()
	for ($s = 0; $s -lt 12; $s++) {
		$set += [ordered]@{ name = $actions[$s]; notes = "no art for this sex"; frames = @([ordered]@{ source_image = $placeholder }) }
	}
	return $set
}

function Build-ItemPak($name, $members, $tableM, $tableW, $apprM, $apprW, $rule) {
	$entryM = if ($null -ne $apprM) { $tables[$tableM][$apprM] } else { $null }
	$entryW = if ($null -ne $apprW) { $tables[$tableW][$apprW] } else { $null }
	if ($null -eq $entryM -and $null -eq $entryW) { return "no load entry (apprM $apprM / apprW $apprW, $tableM)" }
	$countsM = if ($entryM) { Get-Counts $entryM.pak } else { $null }
	$countsW = if ($entryW) { Get-Counts $entryW.pak } else { $null }
	if ($entryM -and $null -eq $countsM) { return "source pak missing ($($entryM.pak))" }
	if ($entryW -and $null -eq $countsW) { return "source pak missing ($($entryW.pak))" }

	$sprites = @()
	$tolerance = if ($keyNeutralMax.ContainsKey($members[0].equip_pos)) { $keyNeutralMax[$members[0].equip_pos] } else { 0 }
	$maleSet = if ($entryM) { New-SlotSet $rule $countsM $entryM $tolerance } else { New-PlaceholderSet }
	$femaleSet = if ($entryW) { New-SlotSet $rule $countsW $entryW $tolerance } else { New-PlaceholderSet }
	foreach ($s in $maleSet) { $s.name = "male_" + $s.name; $sprites += $s }
	foreach ($s in $femaleSet) { $s.name = "female_" + $s.name; $sprites += $s }

	$memberList = ($members | ForEach-Object { "$($_.name) (id $($_.id), color $($_.color))" }) -join "; "
	$srcM = if ($entryM) { $entryM.pak } else { "none" }
	$srcW = if ($entryW) { $entryW.pak } else { "none" }
	$recipe = [ordered]@{
		output_pak = "assets/client/sprites/items/$name.pak"
		notes = "item art '$name' ($rule rule; sources $srcM/$srcW, appearance M=$apprM W=$apprW). Sprites 0-11 male actions, 12-23 female; unused actions carry the placeholder. Items sharing this art: $memberList"
		sprites = $sprites
	}
	Set-Content (Join-Path $recipeDir "$name.json") ($recipe | ConvertTo-Json -Depth 7) -Encoding utf8
	return $null
}

# Collect every art group as a job, then process in BASE ITEM ID ORDER so name
# collisions resolve deterministically: the lowest-id base item (e.g. AresdenHeroCape
# id 400) always claims the plain name; later colliders (AresdenHeroCape+1, different
# art) get the _appr suffix.
$jobs = @()

foreach ($key in @($unisexGroups.Keys)) {
	$members = @($unisexGroups[$key])
	$first = $members | Sort-Object color, { $_.name.Length }, id | Select-Object -First 1
	$rule = $posMap[$first.equip_pos][2]
	if ($rule -eq "weapon") { $rule = if (@($members | Where-Object { $_.skill -eq 6 }).Count -gt 0) { "bow" } else { "melee" } }
	$jobs += [pscustomobject]@{
		order = $first.id; base = (New-Name $first.name); members = $members; rule = $rule
		tableM = $posMap[$first.equip_pos][0]; tableW = $posMap[$first.equip_pos][1]
		apprM = $first.appr; apprW = $first.appr; suffix = $first.appr
	}
}

foreach ($pair in $pairs) {
	$mItems = @($pair[0]); $fItems = @($pair[1]); $base = $pair[2]
	$members = @($mItems) + @($fItems)
	$first = $members | Sort-Object color, { $_.name.Length }, id | Select-Object -First 1
	$rule = $posMap[$first.equip_pos][2]
	if ($rule -eq "weapon") { $rule = if (@($members | Where-Object { $_.skill -eq 6 }).Count -gt 0) { "bow" } else { "melee" } }
	$apprM = if ($mItems.Count -gt 0) { $mItems[0].appr } else { $null }
	$apprW = if ($fItems.Count -gt 0) { $fItems[0].appr } else { $null }
	$jobs += [pscustomobject]@{
		order = $first.id; base = $base; members = $members; rule = $rule
		tableM = $posMap[$first.equip_pos][0]; tableW = $posMap[$first.equip_pos][1]
		apprM = $apprM; apprW = $apprW
		suffix = $(if ($null -ne $apprM) { $apprM } else { $apprW })
	}
}

foreach ($job in ($jobs | Sort-Object order)) {
	$name = $job.base
	while ($usedNames.ContainsKey($name)) { $name = "$($name)_$($job.suffix)" }
	$usedNames[$name] = $true

	$failure = Build-ItemPak $name $job.members $job.tableM $job.tableW $job.apprM $job.apprW $job.rule
	if ($failure) { $skipped += "$(@($job.members)[0].name): $failure"; continue }
	$generated++
	foreach ($member in $job.members) {
		$artMap += [pscustomobject]@{ id = $member.id; name = $member.name; art = $name; color = $member.color; equip_pos = $member.equip_pos; appearance = $member.appr; gender = $member.gender; ground_sprite = $member.ground_sprite; ground_frame = $member.ground_frame }
	}
}

# orphaned art (user-identified): Msw/Wsw block 4 (sprites 224-279) is the classic
# sword model whose load line the fork dropped when it rerouted weapon index 5 to
# the dedicated Mswx/Wswx Excaliber paks - recovered here as falchion.pak, assigned
# to items via hand corrections (items_overrides.json)
$tables["WEAPON_M"][1005] = @{ pak = "Msw"; offset = 224; per = 56 }
$tables["WEAPON_W"][1005] = @{ pak = "Wsw"; offset = 224; per = 56 }
$orphanMember = [pscustomobject]@{ name = "orphaned classic sword art (Msw block 4, load line dropped by the fork)"; id = 0; color = 0; equip_pos = 8; skill = 0 }
if (-not $usedNames.ContainsKey("falchion")) {
	$usedNames["falchion"] = $true
	$failure = Build-ItemPak "falchion" @($orphanMember) "WEAPON_M" "WEAPON_W" 1005 1005 "melee"
	if ($failure) { $skipped += "falchion (orphan recovery): $failure" } else { $generated++ }
}

# Some source sheets bake an EXACT-BLACK paper doll over a non-black colorkey
# (first-pixel keying spares it). The neutral-dark rule removes it, applied ONLY
# to the affected output sheets (model -> sprite indices, found by scanning all
# built models for black-dominant sheets) so legitimate black outlines elsewhere
# survive. Slot numbers: 0-11 male actions, 12-23 female.
$dollCleanup = @{
	"doubleaxe" = @(1); "goldenaxe" = @(1); "leatherarmor" = @(23)
	"magicwand_35" = @(1, 14); "pickaxe" = @(1, 14); "sexonaxe" = @(1, 14)
	"tomahoc" = @(1, 14); "waraxe" = @(1)
}
foreach ($model in $dollCleanup.Keys) {
	$recipePath = Join-Path $recipeDir "$model.json"
	if (-not (Test-Path $recipePath)) { continue }
	$recipe = Get-Content $recipePath -Raw | ConvertFrom-Json
	foreach ($slotIndex in $dollCleanup[$model]) {
		$recipe.sprites[$slotIndex] | Add-Member -NotePropertyName "colorkey_neutral_max" -NotePropertyValue 20 -Force
	}
	$recipe | ConvertTo-Json -Depth 7 | Set-Content $recipePath -Encoding utf8
}
Write-Host ("baked-doll cleanup applied to {0} recipes" -f $dollCleanup.Count)

# non-wearable items still get mapping rows (atlas references only)
foreach ($member in ($items | Where-Object { $_.appr -le 0 -or -not $posMap.ContainsKey($_.equip_pos) })) {
	$artMap += [pscustomobject]@{ id = $member.id; name = $member.name; art = $null; color = $member.color; equip_pos = $member.equip_pos; appearance = $member.appr; gender = $member.gender; ground_sprite = $member.ground_sprite; ground_frame = $member.ground_frame }
}

# ---------------------------------------------- atlas frame index resolution ---
# The original item table's sprite/frame fields drive every 2D view: slot = sprite
# into the equip overlay table (+40 = female side; gendered items carry their own
# slot), slot-1 = the ground/pack pak sprite, frame shared by all three. Our
# item_atlases.pak concatenates those paks, so each view becomes one flat frame
# index: atlas sprite 0 = ground, 1 = pack, 2 = equip (male section, then female).
$groundCounts = Get-Counts "item-ground"
$packCounts = Get-Counts "item-pack"
$equipCountsM = Get-Counts "item-equipM"
$equipCountsW = Get-Counts "item-equipW"

function Get-CumulativeOffsets($counts) {
	$offsets = @(); $running = 0
	foreach ($c in $counts) { $offsets += $running; $running += $c }
	return @($offsets)
}
$groundOffsets = Get-CumulativeOffsets $groundCounts
$packOffsets = Get-CumulativeOffsets $packCounts

# Frames removed from our edited item-ground / item-pack source paks relative to the original 1999
# layout. The 1999 item table references ORIGINAL absolute frame numbers within each sprite; when we
# delete orphan frames from a source pak, every later frame slides down, so an item's stored frame
# number no longer lands on its own art. Remap the original number through the deletions before
# resolving. Sprite index is 0-based (ground_sprite - 1); ground and pack lost the same frames here
# (sprite 15 frames 16-20: orphan ring/gem art that no item references). Equip paks are untouched, so
# equip resolution keeps the raw frame number.
$deletedSourceFrames = @{ 15 = @(16, 17, 18, 19, 20) }
function Remap-DeletedFrame($sprite0, $origFrame) {
	$removed = $deletedSourceFrames[$sprite0]
	if ($null -eq $removed) { return $origFrame }
	if ($removed -contains $origFrame) { return $null }
	return $origFrame - @($removed | Where-Object { $_ -lt $origFrame }).Count
}

# equip atlas layout: male item-equipM sprites [1..8, 11..14], then female item-equipW
# same; slot -> pak sprite from the original load table (male slot N / female N+40).
# Sheets 12 (wands), 13 (capes) and 14 (helms) come from the fork's own client paks
# (original/Helbreath/SPRITES), which carry three more sheets than the older
# conversion source did.
$equipAtlasOrder = @(1, 2, 3, 4, 5, 6, 7, 8, 11, 12, 13, 14)
$slotToSpriteM = @{ 1 = 1; 2 = 2; 3 = 3; 4 = 4; 5 = 5; 7 = 6; 8 = 7; 9 = 8; 15 = 11; 17 = 12; 20 = 13; 21 = 14 }
$slotToSpriteW = @{ 41 = 1; 42 = 2; 43 = 3; 45 = 4; 50 = 5; 51 = 6; 52 = 7; 53 = 8; 55 = 11; 57 = 12; 60 = 13; 61 = 14 }
function Get-EquipAtlasOffset($pakSprite, $countsM, $countsW, $female) {
	$offset = 0
	if ($female) { foreach ($s in $equipAtlasOrder) { $offset += $countsM[$s] } }
	$counts = if ($female) { $countsW } else { $countsM }
	foreach ($s in $equipAtlasOrder) {
		if ($s -eq $pakSprite) { return $offset }
		$offset += $counts[$s]
	}
	return $null
}

$runtimeItems = @()
foreach ($row in ($artMap | Sort-Object id)) {
	$slot = $row.ground_sprite; $frame = $row.ground_frame
	$ground = $null; $pack = $null; $equipMale = $null; $equipFemale = $null
	if ($slot -ge 1) {
		$gpFrame = Remap-DeletedFrame ($slot - 1) $frame
		if ($null -ne $gpFrame -and ($slot - 1) -lt $groundCounts.Count -and $gpFrame -lt $groundCounts[$slot - 1]) { $ground = $groundOffsets[$slot - 1] + $gpFrame }
		if ($null -ne $gpFrame -and ($slot - 1) -lt $packCounts.Count -and $gpFrame -lt $packCounts[$slot - 1]) { $pack = $packOffsets[$slot - 1] + $gpFrame }
		if ($slotToSpriteM.ContainsKey($slot)) {
			$ps = $slotToSpriteM[$slot]
			if ($frame -lt $equipCountsM[$ps]) { $equipMale = (Get-EquipAtlasOffset $ps $equipCountsM $equipCountsW $false) + $frame }
		}
		if ($slotToSpriteW.ContainsKey($slot + 40)) {
			$ps = $slotToSpriteW[$slot + 40]
			if ($frame -lt $equipCountsW[$ps]) { $equipFemale = (Get-EquipAtlasOffset $ps $equipCountsM $equipCountsW $true) + $frame }
		}
	}
	$runtimeItems += [ordered]@{
		id = $row.id; name = $row.name; model = $row.art; color = $row.color
		equip_pos = $row.equip_pos
		gender = $row.gender
		ground_frame = $ground; pack_frame = $pack
		equip_frame_male = $equipMale; equip_frame_female = $equipFemale
	}
}
# hand corrections from the review tool are applied last, so regeneration never
# loses them. The file lives with the tooling (NOT in assets/) because only this
# generator reads it - the game ships and consumes items.json alone.
$overridesPath = Join-Path $repo "projects\tools\assetc\items_overrides.json"
if (Test-Path $overridesPath) {
	$overrides = (Get-Content $overridesPath -Raw | ConvertFrom-Json).overrides
	$applied = 0
	foreach ($row in $runtimeItems) {
		$entry = $overrides.($row.id.ToString())
		if ($null -eq $entry) { continue }
		foreach ($field in @("ground_frame", "pack_frame", "equip_frame_male", "equip_frame_female", "model")) {
			if ($entry.PSObject.Properties.Name -contains $field) { $row[$field] = $entry.$field; $applied++ }
		}
	}
	Write-Host ("hand corrections applied: {0} field(s) from items_overrides.json" -f $applied)
}

# Emit the RAW per-item view list (one row per original item id, with name/color/equip_pos kept) as the
# source-of-record for both the deduped display map and the future gameplay item table, then collapse it into
# assets/client/data/items.json (the display_id system) via dedup_item_displays.py. The dedup lives in that one
# Python step so a full regen here and a standalone transform can never diverge; the display map drops
# name/color/equip_pos and merges every same-look variant (gendered armor -> one gender-aware entry).
$rawViews = [ordered]@{
	notes = "RAW per-item item views (one row per original item id), pre-dedup, name/color/equip_pos retained. The basis for the deduped display map (assets/client/data/items.json, built by dedup_item_displays.py) and the future gameplay item table. Generated by generate_item_recipes.ps1."
	items = $runtimeItems
}
$rawPath = Join-Path $repo "docs\analysis\item_views_raw.json"
$rawViews | ConvertTo-Json -Depth 4 | Set-Content $rawPath -Encoding utf8
$dedupScript = Join-Path $PSScriptRoot "dedup_item_displays.py"
$itemsPath = Join-Path $repo "assets\client\data\items.json"
& py $dedupScript $rawPath $itemsPath
if ($LASTEXITCODE -ne 0) { throw "dedup_item_displays.py failed (exit $LASTEXITCODE)" }
Write-Host ("raw item views: {0} items -> docs/analysis/item_views_raw.json -> deduped display map" -f $runtimeItems.Count)

$mapPath = Join-Path $repo "docs\analysis\item_art_map.json"
$artMap | Sort-Object id | ConvertTo-Json -Depth 3 | Set-Content $mapPath -Encoding utf8

Write-Host ("recipes generated: {0}" -f $generated)
Write-Host ("mapping rows: {0} -> {1}" -f $artMap.Count, $mapPath)
if ($skipped.Count -gt 0) {
	Write-Host "skipped:"
	$skipped | Select-Object -First 25 | ForEach-Object { Write-Host "  $_" }
}
