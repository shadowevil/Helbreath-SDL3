## Combat stats: hit ratio, dodge, block, location defense, critical damage (HB-0770)

Design and every user ruling: `.claude/design/plans/combat_stats.md`, contract `combat_stats_contract.md` (sect. 4a binding, sect. 4 PM defaults).

### Server

**Added**
- One physical resolver (`combat_resolve.h/.cpp`) runs every melee, bow and creature blow in a fixed order: refusals (reach, zone, permission, god mode, arrival grace, invulnerable, leash) before any roll; hit roll (hit ratio vs dodge x 50, clamped 15-99, dodge halved from behind); shield block roll; critical; hit location; percent absorb (shared 80 cap); flat cut; floor 1.
- Hit ratio = weapon mastery + 50 + max(0, DEX - 50) + gear; dodge = AGI x 2 + gear (VIT only feeds life).
- Hit location for players: body 35 / legs 20 / arms 15 / head 10 / shield 20 (the shield share is handed back when none is worn); the struck piece's flat defense cuts, plus 50% of a shield not struck.
- Shield block: `items.block_chance` (the shield's own value at Shield skill 0) plus up to `combat.block.skill_bonus_pct` (50) of itself at full Shield skill, then the % and flat block effects, hard cap 50 (no base cap); shields only, never from behind, bows blockable; a block wears the shield and trains Shield +2. Creatures block only through the new `creature_before_block` hook (none yet).
- Flat defense rolls (user ruling 2026-10-29): each landed blow removes a roll in [max(1, ceil(cut x 33%)), cut], capped at 75% of the blow, then the floor of 1; the shield share rolls inside the cut. Live settings `combat.defense.roll_min_pct` (33) and `combat.defense.flat_cap_pct` (75); the floor helper `game::defense_roll_floor` lives in `shared/game/item.h` so the client's tooltip ranges match the server.
- Player critical: flat max(10, level / 10) plus the worn critical-damage %; creature criticals add no damage (range only). Bow criticals get no hit bonus by default (setting).
- Dodged / blocked outcomes: `swing_outcome` and `ranged_impact.hit` 4 and 5. A dodged or blocked PvP blow still records the aggression mark, and a dodged or blocked blow still provokes the creature (`consider_retaliation`).
- `combat_stats` 0x023A (owner only, 24 bytes): hit ratio, dodge, defense per location (top of the roll), absorb %, block %, critical flat and %, the location-weighted average cut per hit, and the roll-min and cap %; sent at world entry and on change, at most once per tick.
- Item effect kinds 15-22 (on_equip): hit_ratio, dodge, defense, defense %, physical absorb %, critical damage %, block chance, block chance %; boot checks report misplaced combat effects (block on a non-shield, dodge on a shield, a wrong trigger, defense with no hit location).
- `worldserver.json` gains the `combat.hit / location / absorb / block / critical` blocks. The world self-test passes 3444/3444, with a new `combat_resolve` (scripted rolls) and `combat_stats` suite.

**Changed**
- Defense Shield / Greater Defense Shield absorb 10% / 20% of physical damage instead of a flat cut.
- Creature `defense_min/max` became `dodge_min/max` (the 1999 DR they always held); creatures gain `hit_ratio` and a flat `defense` (0).

**Removed**
- `mitigated_damage`, `player_defense`, `creature_defense`, `landed_shot_damage`, the `combat.defense.*` and `critical_flat_bonus` settings, and the two `world_rules` defense fields.

### Client

**Added**
- Floating "Miss" (`world.combat.miss`, attacker and target only) and "Blocked" (`world.combat.blocked`, over the blocker, all observers) for melee and bow shots.
- The character sheet's combat column shows the server's `combat_stats`; the shield tooltip shows Block Chance (the shield's own value).
- One Defense row (the server's average cut per hit) replaces the five per-part rows; hovering it opens a tooltip of each part's lo-hi roll range (Shield only when worn, a single value when lo = hi) and the cap note. New `tooltip_style::draw_table` (memoised) and `cursor_anchor` (lifted from the item tooltip); keys `charsheet.defense`, `charsheet.defense_note`.
- Character window Attributes tab (`attribute_page`, HB-0771): seven -/+ rows, points to spend, Reset and Apply, DEX/AGI hit and dodge hints; the tab title carries the unspent badge and pulses (`tab_strip::set_pulse`, `dialog::set_tab_pulse`); the HUD Character button opens on it while points are unspent.

**Changed**
- Character tab: the stat columns extend into the freed footer (rows 15 -> 18 px); the right- and left-hand slots swap screen positions (layout only). Bridge: `level_up` replaced by the Attributes tab's `*_plus`, `*_minus`, `apply`, `reset`.

**Removed**
- The client-side defense / damage-reduction math and the `charsheet.defense` / `charsheet.damage_reduction` keys.
- `stat_allocate_dialog` (+ `dialog_id::stat_allocate`), the Character footer Level-Up button, the Attributes column category, and the keys `charsheet.attributes`, `charsheet.level_up`, `levelup.title`.

### SQL

**Added**
- `items.block_chance` (shields, 5-20 from 1999 value1 x 20 / 35), `creatures.hit_ratio` (1999 NPC.cfg, all 106), `creatures.defense`, the eight effect descriptions; migrations 0158-0161, the world baseline 0162 (a fresh schema builds in the new column shape), and player 0007 (worn Chain Hose to the bag).

**Changed**
- `chain_hose` (103) moved to the pants slot; `status_effects.defense_bonus` -> `physical_absorb_pct`; `spawned_creatures.defense` -> `dodge`; the item-effect kind CHECK widened to 1-22. `db_migrate_verify.py` passes all 10 steps; the DEV upgrade needed the one-launch `--allow-destructive-schema` (a CHECK on a renamed column).

### Tools

**Changed**
- `extract_world_seed.py` TABLE_ORDER lists the tile-flag and rock-tier tables (the 0162 extraction had put a child before its parent); `forge_drift.py` checks `block_chance`.
