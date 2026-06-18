# gen_creatures_seed.ps1 - translates the original HGServer NPC.cfg into the world.db creatures
# seed (assets/server/db/world/0009_seed_creatures.sql), plus a few test spawns on 'default'.
#
# NPC.cfg columns (after the name): Type HitDice DR HR MinBrvy GoldMin GoldMax ExpMin ExpMax ADT ADR
# Size Side ActionLmt ATime RstM Magic DayWeek Chat Search RegenTime Attr AbsM MaxMana MagicR
# AttkRange AreaSize. Translation (verified against HGServer Game.cpp):
#   display_id  = Type - 10                       (entity_registry handle; Orc + Orc-Mage share one)
#   hp_min/max  = 2*HitDice .. 9*HitDice           (server: iDice(HitDice,8) + HitDice, per instance)
#   damage_*    = ADT .. ADT*ADR                   (server: iDice(AttackDiceThrow, AttackDiceRange))
#   defense_*   = DR                               (single value -> degenerate range, widen later)
#   experience_*/gold_* = the cfg's own min/max ranges
#   mp_*        = MaxMana ; sight_range = Search ; regen_time = RegenTime
#   attack_range = clamp(AttkRange, 1, 30)        (how far it can hit: 1 = melee, more = reach/ranged)
#   chase_distance = clamp(sight*2, 8, 30) ; wander_distance = clamp(sight, 3, chase)  (our additions)
#   attack_delay_ms = ATime ; move_delay_ms = clamp(ATime, 400, 8000)  (per-tile action cadence = ATime)
# crit + regen percent/tick have no source data -> sensible defaults (tunable). Values are placeholder-
# faithful and may be hand-tuned afterwards. Rows whose display_id has no converted entity pak
# (energy-sphere, gates) or whose column count is malformed are skipped and reported.

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$cfg = Join-Path $repo 'original\Files\GameConfigs\NPC.cfg'
$catalog = Get-Content (Join-Path $repo 'docs\analysis\map_data\entity_catalog.json') -Raw | ConvertFrom-Json
$entitiesDir = Join-Path $repo 'assets\client\sprites\entities'

# display_id -> internal_name (to confirm a converted pak exists) + category (npc_humanoid stand still)
$nameOf = @{}
$categoryOf = @{}
foreach ($e in $catalog.entities) { $nameOf[[int]$e.display_id] = $e.internal_name; $categoryOf[[int]$e.display_id] = $e.category }

function Clamp([int]$v, [int]$lo, [int]$hi) { if ($v -lt $lo) { return $lo }; if ($v -gt $hi) { return $hi }; return $v }

$rows = @()        # creature rows (ordered objects)
$skipped = @()
$id = 0
foreach ($line in Get-Content $cfg) {
	if ($line -notmatch '^\s*Npc\s*=\s*(.+)$') { continue }
	$tok = ($matches[1] -split '\s+') | Where-Object { $_ -ne '' }
	$name = $tok[0]
	if ($tok.Count -ne 28) { $skipped += "$name (malformed: $($tok.Count - 1) columns, expected 27)"; continue }

	$type = [int]$tok[1]
	$displayId = $type - 10
	if (-not $nameOf.ContainsKey($displayId)) { $skipped += "$name (type $type -> display_id $displayId not in catalog)"; continue }
	$internal = $nameOf[$displayId]
	if (-not (Test-Path (Join-Path $entitiesDir "$internal.pak"))) { $skipped += "$name (no entity pak '$internal' - not renderable)"; continue }

	$hitDice = [int]$tok[2]
	$dr      = [int]$tok[3]
	$goldMin = [int]$tok[6]; $goldMax = [int]$tok[7]
	$expMin  = [int]$tok[8]; $expMax  = [int]$tok[9]
	$adt     = [int]$tok[10]; $adr    = [int]$tok[11]
	$aTime   = [int]$tok[15]
	$search  = [int]$tok[20]
	$regen   = [int]$tok[21]
	$maxMana = [int]$tok[24]
	$attkRange = [int]$tok[26]

	# guard against malformed source rows: Fire-Wyvern carries a stray extra column that shifts its
	# attack dice into the millions. No real NPC has attack dice above ~20, so treat that as malformed.
	if ($adt -gt 50 -or $adr -gt 50) { $skipped += "$name (malformed attack dice $adt/$adr - source typo)"; continue }
	# a few source rows have a min/max reversed (e.g. Demon's exp 10500>1200); keep ranges ordered
	if ($expMin -gt $expMax) { $tmp = $expMin; $expMin = $expMax; $expMax = $tmp }
	if ($goldMin -gt $goldMax) { $tmp = $goldMin; $goldMin = $goldMax; $goldMax = $tmp }

	$id++
	$sight = Clamp $search 1 40
	$chase = Clamp ($sight * 2) 8 30
	# humanoid NPCs (shop/hall/warehouse keepers, guards) hold their post at the spawn tile - wander 0
	# pins them there; every other creature roams within wander..chase of its home.
	# training dummies hold still too (a stationary practice target), like the humanoid keepers/guards
	$wander = if (($categoryOf[$displayId] -eq 'npc_humanoid') -or ($name -eq 'Dummy') -or
	              ($name -eq 'Attack-Dummy')) { 0 } else { Clamp $sight 3 $chase }
	# attack_range = how far it can hit (NPC.cfg AttkRange): 1 = melee/adjacent, more = reach/ranged
	$attackRange = Clamp $attkRange 1 30
	$atkDelay = if ($aTime -gt 0) { $aTime } else { 1000 }
	# move_delay_ms is the per-tile ACTION CADENCE, taken straight from the original: NPC.cfg ATime is the
	# server's m_dwActionTime - the time from one tile-step to the next (the original moves a creature once
	# per ATime). The server slides for the short walk animation, then rests the remainder of this, so the
	# total time per tile == ATime. Clamped only to fence off junk values (400ms floor, 8s ceiling).
	$moveDelay = Clamp $aTime 400 8000
	# passive: timid critters, and anything with no real attack (shopkeepers, named npcs, crops, dummies)
	$aggressive = 1
	if (($name -eq 'Rabbit') -or ($name -eq 'Cat')) { $aggressive = 0 }
	elseif (($adt * $adr) -le 1) { $aggressive = 0 }
	# NOTE: guards are aggressive again (no blanket pacify). The server's relationship() now governs WHOM
	# they engage - they only acquire opposing-faction/criminal players, so they ignore travelers + their
	# own citizens. This keeps them peaceful in practice until factions/PvP land, but correctly so.
	# combat identity. invulnerable = the humanoid shop/quest keepers (NOT the guards), who can be talked to
	# but never damaged. faction: town guards take their side; other humanoid keepers are neutral; aggressive
	# monsters are enemy (2); everything else is neutral (1).
	$isHumanoid = $categoryOf[$displayId] -eq 'npc_humanoid'
	$invulnerable = if ($isHumanoid -and -not $name.StartsWith('Guard')) { 1 } else { 0 }
	$faction = if ($name -eq 'Guard-Aresden') { 3 } elseif ($name -eq 'Guard-Elvine') { 4 }
	           elseif ($name.StartsWith('Guard')) { 1 } elseif ($invulnerable -eq 1) { 1 }
	           elseif ($aggressive -eq 1) { 2 } else { 1 }

	# training dummies wear no armour, so true damage (and the dash/critical bonuses) shows on the practice
	# target instead of every hit flooring to 1 against their original defense
	$defense = if (($name -eq 'Dummy') -or ($name -eq 'Attack-Dummy')) { 0 } else { $dr }
	$rows += [ordered]@{
		id = $id; display_id = $displayId; display_name = $name
		hp_min = 2 * $hitDice; hp_max = 9 * $hitDice
		mp_min = $maxMana; mp_max = $maxMana
		damage_min = $adt; damage_max = $adt * $adr
		defense_min = $defense; defense_max = $defense
		base_crit_chance = 0.0; base_crit_damage = 1.0
		experience_min = $expMin; experience_max = $expMax
		gold_min = $goldMin; gold_max = $goldMax
		sight_range = $sight; attack_range = $attackRange; chase_distance = $chase; wander_distance = $wander
		is_aggressive = $aggressive; faction = $faction; invulnerable = $invulnerable
		move_delay_ms = $moveDelay; attack_delay_ms = $atkDelay
		regen_time = $regen; regen_percent = 0.01; regen_tick = 1000
	}
}

# Fire-Wyvern's source row is malformed (skipped above); inject a sane clone of Wyvern's stats so the
# converted fire_wyvern art still has a creature template.
$wyvern = $rows | Where-Object { $_.display_name -eq 'Wyvern' } | Select-Object -First 1
if (($null -ne $wyvern) -and -not ($rows | Where-Object { $_.display_name -eq 'Fire-Wyvern' })) {
	$id++
	$fw = [ordered]@{}
	foreach ($k in $wyvern.Keys) { $fw[$k] = $wyvern[$k] }
	$fw.id = $id
	$fw.display_id = 63
	$fw.display_name = 'Fire-Wyvern'
	$rows += $fw
}

# emit the seed migration
$cols = 'id, display_id, display_name, hp_min, hp_max, mp_min, mp_max, damage_min, damage_max, ' +
	'defense_min, defense_max, base_crit_chance, base_crit_damage, experience_min, experience_max, ' +
	'gold_min, gold_max, sight_range, attack_range, chase_distance, wander_distance, is_aggressive, ' +
	'faction, invulnerable, move_delay_ms, ' +
	'attack_delay_ms, regen_time, regen_percent, regen_tick'

$sb = [System.Text.StringBuilder]::new()
[void]$sb.AppendLine('-- world.db schema v9: the creature/npc ROSTER (static templates), translated from the')
[void]$sb.AppendLine('-- original HGServer NPC.cfg by gen_creatures_seed.ps1 (do not hand-edit; re-run the')
[void]$sb.AppendLine('-- generator). Where each creature SPAWNS is seeded separately in 0010 (per-map MAPDATA).')
[void]$sb.AppendLine("INSERT INTO creatures ($cols) VALUES")
for ($i = 0; $i -lt $rows.Count; $i++) {
	$r = $rows[$i]
	$vals = "($($r.id), $($r.display_id), '$($r.display_name)', $($r.hp_min), $($r.hp_max), $($r.mp_min), $($r.mp_max), " +
		"$($r.damage_min), $($r.damage_max), $($r.defense_min), $($r.defense_max), $($r.base_crit_chance), " +
		"$($r.base_crit_damage), $($r.experience_min), $($r.experience_max), $($r.gold_min), $($r.gold_max), " +
		"$($r.sight_range), $($r.attack_range), $($r.chase_distance), $($r.wander_distance), $($r.is_aggressive), " +
		"$($r.faction), $($r.invulnerable), $($r.move_delay_ms), " +
		"$($r.attack_delay_ms), $($r.regen_time), $($r.regen_percent), $($r.regen_tick))"
	$sep = if ($i -eq $rows.Count - 1) { ';' } else { ',' }
	[void]$sb.AppendLine("`t$vals$sep")
}

# (the creature_spawns are seeded separately, from the original per-map MAPDATA, by
# gen_creature_spawns_seed.ps1 -> 0010_seed_creature_spawns.sql. This file is the roster only.)

$out = Join-Path $repo 'assets\server\db\world\0009_seed_creatures.sql'
[System.IO.File]::WriteAllText($out, $sb.ToString(), [System.Text.UTF8Encoding]::new($false))

Write-Output "wrote $($rows.Count) creatures -> $out"
Write-Output ("skipped ({0}): {1}" -f $skipped.Count, ($skipped -join '; '))