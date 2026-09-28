# gen_creature_spawns_seed.ps1 - translates the original per-map spawn directives from
# working/reference/original/Files/MAPDATA/*.txt into world.db creature_spawns (+ creature_spawn_members) ->
# stage/server/db/world/0010_seed_creature_spawns.sql. Two directives are handled:
#
#   spot-mob-generator = <idx> <type> <x1> <y1> <x2> <y2> <MobType> <MaxMobs>   (Type 1 = rect roam zone)
#       -> a SIMPLE spawn: one creature (display_id = MobType-10), its rectangle, MaxMobs cap.
#       (Type 2 = waypoint patrol, used by fightzones, is skipped.)
#
#   random-mob-generator = 1 <tier>                                            (a map-wide random pool)
#       -> a MULTI spawn (multi_creature = 1) over a large area, whose creature is rolled per instance
#       from creature_spawn_members. We IGNORE the original's runtime tier SYSTEM and instead author an
#       explicit, level-appropriate pool per tier (data, not a tier switch) - using the original's tier
#       as a hint. <tier> is the map's level index (1-21) from the file.
#
#   npc = <Name> <MoveType> <wp1..wp10> <NamePrefix>                           (a named singleton NPC)
#       -> a SIMPLE spawn with spawn_limit 1 (one respawning keeper), pinned to the NPC's first
#       waypoint (waypoint = <Num> <X> <Y>, defined in the same map). Resolved by display_name (each
#       named NPC - Howard/Tom/ShopKeeper-W/... - is a unique roster entry). These are mostly interior
#       maps (shops, halls, warehouses); humanoid NPCs carry wander 0 so they hold their post.
#
# Resolution happens at APPLY time via INSERT..SELECT joining maps x creatures, so a spawn on a map we
# have not activated, or a creature missing from our roster, simply inserts nothing - no errors, no
# orphans (members are guarded by EXISTS the parent spawn). Spot-mob rows auto-number their ids; multi
# spawns use explicit ids from a high base so the members can reference them.

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$mapDataDir = Join-Path $repo 'original\Files\MAPDATA'

$respawnMs = 2000           # base respawn delay; the server adds 0..~3s jitter -> ~2-5s (the original feel)
$npcRespawnMs = 30000       # named-NPC respawn delay: a missing shop/hall keeper returns within 30s
$multiLimit = 25            # population cap per random-mob zone (the original's object cap is far higher)
# a large roam rectangle approximating "anywhere walkable" for a map-wide random pool; the server places
# instances on passable tiles within it, so over-reach past a small map's edge is harmless.
$multiRect = @{ px = 128; py = 128; rx = 15; ry = 15; rw = 210; rh = 210 }

# Hand-authored, level-appropriate creature pools per original tier level (creature display_name -> weight).
# Names are our roster's (the NPC.cfg names). Keyed by the map's random-mob-generator tier.
$tierPools = @{
	1  = @( @('Slime',30), @('Giant-Ant',25), @('Rabbit',25), @('Cat',10), @('Orc',10) )
	4  = @( @('Orc',25), @('Zombie',25), @('Scorpion',20), @('Amphis',20), @('Giant-Ant',10) )
	5  = @( @('Zombie',25), @('Skeleton',25), @('Stone-Golem',20), @('Clay-Golem',20), @('Orc-Mage',10) )
	6  = @( @('Skeleton',25), @('Orc-Mage',20), @('Cyclops',20), @('Troll',20), @('Stone-Golem',15) )
	7  = @( @('Orc-Mage',25), @('Amphis',20), @('Troll',20), @('Cannibal-Plant',20), @('Cyclops',15) )
	8  = @( @('Skeleton',25), @('Zombie',20), @('Stone-Golem',20), @('Clay-Golem',20), @('Scorpion',15) )
	9  = @( @('Skeleton',20), @('Clay-Golem',20), @('Orge',20), @('Hellbound',20), @('Troll',20) )
	10 = @( @('Skeleton',20), @('Stone-Golem',20), @('Orge',20), @('Hellbound',20), @('Liche',20) )
	12 = @( @('Zombie',25), @('Skeleton',25), @('Stone-Golem',20), @('Clay-Golem',20), @('Amphis',10) )
	13 = @( @('Clay-Golem',20), @('Orge',20), @('Hellbound',20), @('Dark-Elf',20), @('Beholder',20) )
	14 = @( @('Dark-Elf',25), @('Ice-Golem',25), @('Beholder',20), @('DireBoar',15), @('Frost',15) )
	15 = @( @('Dark-Elf',25), @('Beholder',25), @('Hellbound',20), @('Gagoyle',15), @('Liche',15) )
	16 = @( @('Skeleton',25), @('Scorpion',20), @('Amphis',20), @('Zombie',20), @('Stone-Golem',15) )
	18 = @( @('Claw-Turtle',20), @('Nizie',20), @('Giant-Crayfish',20), @('Stalker',20), @('Giant-Frog',20) )
	19 = @( @('Claw-Turtle',20), @('Gagoyle',20), @('Dark-Elf',20), @('Beholder',20), @('Tentocle',20) )
	20 = @( @('Giant-Lizard',20), @('Centaurus',15), @('Ettin',20), @('Tentocle',15), @('Beholder',15), @('Gagoyle',15) )
}

function Sql-Str([string]$s) { return $s.Replace("'", "''") }

$sb = [System.Text.StringBuilder]::new()
[void]$sb.AppendLine('-- world.db schema v10: real per-map creature spawns, translated from the original HGServer')
[void]$sb.AppendLine('-- MAPDATA by gen_creature_spawns_seed.ps1 (do not hand-edit; re-run the generator). Simple')
[void]$sb.AppendLine('-- spawns from spot-mob-generator; multi (random-mob) spawns + their weighted member pools')
[void]$sb.AppendLine('-- below. Each row resolves its creature(s) + map at apply time, so unknown types/maps insert')
[void]$sb.AppendLine('-- nothing.')
[void]$sb.AppendLine('')

$simple = 0
$multi = 0
$npc = 0
$skippedType2 = 0
$skippedBadType = 0
$skippedNoTier = @()
$skippedNpcNoWp = @()
$spawnId = 0   # one explicit-id counter for ALL spawns (simple + multi + npc), so ids never collide

foreach ($file in Get-ChildItem $mapDataDir -Filter *.txt | Sort-Object Name) {
	$mapName = (Sql-Str $file.BaseName.ToLowerInvariant())
	$lines = Get-Content $file.FullName

	# collect this map's waypoint table first - npc directives place at a waypoint by index
	$waypoints = @{}
	foreach ($line in $lines) {
		if ($line -match '^\s*waypoint\s*=\s*(\d+)\s+(-?\d+)\s+(-?\d+)') {
			$waypoints[[int]$matches[1]] = @([int]$matches[2], [int]$matches[3])
		}
	}

	foreach ($line in $lines) {
		# --- simple spawns: spot-mob-generator ---
		if ($line -match '^\s*spot-mob-generator\s*=\s*(.+)$') {
			$tok = ($matches[1] -split '\s+') | Where-Object { $_ -ne '' }
			if ($tok.Count -lt 2) { continue }
			if ([int]$tok[1] -ne 1) { $skippedType2++; continue }
			if ($tok.Count -lt 8) { continue }
			$x1 = [int]$tok[2]; $y1 = [int]$tok[3]; $x2 = [int]$tok[4]; $y2 = [int]$tok[5]
			$mobType = [int]$tok[6]; $maxMobs = [int]$tok[7]
			$displayId = $mobType - 10
			if ($displayId -lt 0) { $skippedBadType++; continue }
			$rx = [Math]::Min($x1, $x2); $ry = [Math]::Min($y1, $y2)
			$rw = [Math]::Abs($x2 - $x1) + 1; $rh = [Math]::Abs($y2 - $y1) + 1
			$px = $rx + [int]($rw / 2); $py = $ry + [int]($rh / 2)
			$limit = if ($maxMobs -lt 1) { 1 } else { $maxMobs }
			# user request: town/default PATROL spot-mobs that the original drew with a keeper sprite should
			# wear the GUARD sprite instead. William (display_id 15, elvine town patrols) -> Guard-Elvine;
			# Kennedy (display_id 16, the default-map town-waypoint patrols) -> Guard-Neutral. Only these
			# ROAMING spot-mobs are swapped - the William/Kennedy npc-directive keepers inside the
			# cityhall/guildhall (resolved by NAME on the npc path below) are untouched.
			$creatureMatch =
				if ($displayId -eq 15) { "c.display_name = 'Guard-Elvine'" }
				elseif ($displayId -eq 16) { "c.display_name = 'Guard-Neutral'" }
				else { "c.display_id = $displayId" }
			$id = ++$spawnId
			[void]$sb.AppendLine('INSERT INTO creature_spawns')
			[void]$sb.AppendLine("`t(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)")
			[void]$sb.AppendLine("`tSELECT $id, c.id, m.id, $px, $py, $rx, $ry, $rw, $rh, $limit, $respawnMs, 1")
			[void]$sb.AppendLine("`tFROM maps m, creatures c WHERE m.internal_name = '$mapName' AND $creatureMatch ORDER BY c.id LIMIT 1;")
			$simple++
			continue
		}
		# --- multi spawns: random-mob-generator = 1 <tier> ---
		if ($line -match '^\s*random-mob-generator\s*=\s*(.+)$') {
			$tok = ($matches[1] -split '\s+') | Where-Object { $_ -ne '' }
			if ($tok.Count -lt 2) { continue }
			if ([int]$tok[0] -ne 1) { continue }   # disabled
			$tier = [int]$tok[1]
			if (-not $tierPools.ContainsKey($tier)) { $skippedNoTier += "$mapName (tier $tier)"; continue }
			$pool = $tierPools[$tier]
			$fallback = Sql-Str $pool[0][0]
			$id = ++$spawnId
			[void]$sb.AppendLine('INSERT INTO creature_spawns')
			[void]$sb.AppendLine("`t(id, creature_id, multi_creature, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, active)")
			[void]$sb.AppendLine("`tSELECT $id, c.id, 1, m.id, $($multiRect.px), $($multiRect.py), $($multiRect.rx), $($multiRect.ry), $($multiRect.rw), $($multiRect.rh), $multiLimit, $respawnMs, 1")
			[void]$sb.AppendLine("`tFROM maps m, creatures c WHERE m.internal_name = '$mapName' AND c.display_name = '$fallback' ORDER BY c.id LIMIT 1;")
			foreach ($entry in $pool) {
				$name = Sql-Str $entry[0]; $weight = [int]$entry[1]
				[void]$sb.AppendLine('INSERT INTO creature_spawn_members (spawn_id, creature_id, weight)')
				[void]$sb.AppendLine("`tSELECT $id, c.id, $weight FROM creatures c")
				[void]$sb.AppendLine("`tWHERE c.display_name = '$name' AND EXISTS (SELECT 1 FROM creature_spawns WHERE id = $id) ORDER BY c.id LIMIT 1;")
			}
			$multi++
			continue
		}
		# --- named NPC singletons: npc = <Name> <MoveType> <wp1..wp10> <NamePrefix> ---
		# guards / shop / hall / warehouse keepers. One respawning spawner (limit 1) pinned to the
		# NPC's first waypoint, so a missing keeper returns. The creature is resolved by name (each
		# named NPC has a unique roster entry); humanoid NPCs carry wander 0, so they hold the tile.
		if ($line -match '^\s*npc\s*=\s*(.+)$') {
			$tok = ($matches[1] -split '\s+') | Where-Object { $_ -ne '' }
			if ($tok.Count -lt 3) { continue }
			$name = Sql-Str $tok[0]
			$firstWp = [int]$tok[2]   # tok[1] = MoveType; tok[2] = first waypoint index in the list
			if (-not $waypoints.ContainsKey($firstWp)) { $skippedNpcNoWp += "$mapName/$($tok[0])"; continue }
			$px = $waypoints[$firstWp][0]; $py = $waypoints[$firstWp][1]
			# all shop/hall/warehouse keepers face SOUTH (4); the blacksmith (Tom) faces his forge, SOUTH-WEST (5)
			$npcFacing = if ($tok[0] -eq 'Tom') { 5 } else { 4 }
			$id = ++$spawnId
			[void]$sb.AppendLine('INSERT INTO creature_spawns')
			[void]$sb.AppendLine("`t(id, creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height, spawn_limit, respawn_delay_ms, facing, active)")
			[void]$sb.AppendLine("`tSELECT $id, c.id, m.id, $px, $py, $px, $py, 1, 1, 1, $npcRespawnMs, $npcFacing, 1")
			[void]$sb.AppendLine("`tFROM maps m, creatures c WHERE m.internal_name = '$mapName' AND c.display_name = '$name' ORDER BY c.id LIMIT 1;")
			$npc++
			continue
		}
	}
}

$out = Join-Path $repo 'stage\server\db\world\0010_seed_creature_spawns.sql'
[System.IO.File]::WriteAllText($out, $sb.ToString(), [System.Text.UTF8Encoding]::new($false))

Write-Output "wrote $simple simple spawn(s) + $multi multi spawn(s) + $npc named-npc spawn(s) -> $out"
Write-Output "skipped: $skippedType2 waypoint (type 2), $skippedBadType player-appearance/invalid type"
if ($skippedNoTier.Count -gt 0) { Write-Output ("random-mob with no authored tier pool: " + ($skippedNoTier -join ', ')) }
if ($skippedNpcNoWp.Count -gt 0) { Write-Output ("npc with no resolvable waypoint: " + ($skippedNpcNoWp -join ', ')) }
