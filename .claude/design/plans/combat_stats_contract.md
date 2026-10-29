# Combat stats: the three contracts (HB-0770)

Status: CONTRACT, BUILT 2026-10-28 (HB-0770, in review) - ready to implement when written. Written by the server agent and revised to every answer in sect.
4a; nothing is implemented yet. Every ruling in `combat_stats.md` and every answer in sect. 4a is binding. Where
they differ, the LATER line in 4a wins: "ARMOR MODEL REVISED" supersedes Q1, Q2, Q5 and Q8, and shields keep
today's defense rather than value1 / 4. No open question blocks implementation; the minor choices are marked
**PM default** in sect. 4. Evidence marks: **measured** = read from the live `hb_world` / source on 2026-10-28;
**derived** = computed from measured values by a stated rule; **unverified** = a balance guess nobody has played.

Contents: 0 findings - 1 server <-> sql - 2 server - 3 client <-> server - 4a user answers - 4 PM defaults -
5 differences from 1999 - 6 work split.

## 0. Findings the contracts rest on (measured)

- `items.defense` holds the 1999 Item.cfg value1 on every armor piece, shield and cape (dark_knights_chestplate 53,
  helms 5-18, shields 8-35, capes 2 / 5); 4a keeps these as the flat base defense.
- `creatures.defense_min = defense_max` on all 106 rows, and equals 1999 NPC.cfg **DR** (the dodge ratio, case 4)
  on 98 of the 100 twinned rows (dummy and attack_dummy are 5, 1999 has 15). 4a moves it to dodge.
- 1999 creatures had no physical armor in config: NPC.cfg's absorb column (case 24) is MAGIC absorb; physical
  absorb came only from the rolled special ability 3, which we ship as the `armored` entity modifier.
- 1999 hit roll: `chance = HR / DR x 50`, clamped 15..99, `d100 <= chance` (`Game.cpp:53939-53978`); DR halved when
  attacker facing == target facing (`:53936`); DEX above 50 adds to HR (`:53858`); critical +100 HR, dash +20 HR.
- **The Shield skill exists**: hb_world `masteries` id **9** `shield` (mastery_group 3 defense, gain_type 1 block,
  start_mastery 0, top_step_cost 5000). All nine shields (ids 8, 80-87) carry `mastery_id` 9. `note_blow_on_shield`
  (`world_runtime_masteries.cpp:291`) gives +1 per blow through a worn shield and reserves +2 for "a blocked blow,
  which needs a block roll". The block in sect. 2.1 is that roll.
- `chain_hose` (id 103) is `equip_position 2` (body) with `item_sub_type 6` (leggings); 1999 ChainHose is pants.
- Statuses with `defense_bonus`: defense_shield (id 2) 15, greater_defense_shield (id 3) 30.
- No creature wears equipment, so no creature has a shield. Creature hooks live in
  `src/server/scripts/creature_hooks.h`, with ids in `hook_id.h`.
- Player data migrations exist; the last is `stage/server/db/player/data/0006_old_fish_to_raw_fish.sql`. World data
  migrations end at `0157_fishing_description.sql`. The highest client-facing message id is 0x0239.

## 1. SERVER <-> SQL

Structure lives in the Schemata models (`src/schema/models/*.cpp`, sql-owned); seeds are data migrations in
`stage/server/db/<schema>/data/`. Column order = model order; every new column sits in its purpose group.

### 1.1 `hb_world.items`

| column | type | change | meaning |
|---|---|---|---|
| `damage_min`, `damage_max` | int | none | |
| `defense` | int, default 0 | values kept; meaning widens | FLAT damage cut of the piece when its location is struck |
| `block_chance` | int, default 0, CHECK 0..100 | **new, directly after `defense`** | a shield's block %, AT SHIELD MASTERY 100, before bonuses |

There is no `armor` column and no absorb column: every percent cut is an EFFECT. `block_chance` is a chance to stop
a blow outright, not an absorb, and 4a BLOCK names it a column.

Where `defense` counts:
- **Armor or clothing in a location slot** (head 1, body 2, under_armor 3, pants 4, feet 5, full_body 15): at its
  location (sect. 1.6).
- **A shield** (left_hand 7, item_sub_type 2): at the shield location, and 50% of it at every other location.
- **Anything else** (capes in back 12, necklaces, rings): nowhere. It is reported once at boot and ignored (PM
  default D6).

Boot validation (server, `item_service`) replaces "only armor/clothing carries defense":
- `defense` on an item with no location is reported once and ignored.
- `block_chance` on a non-shield is reported once and ignored.
- No DB CHECK pins either rule (PM default: the boot check is the rule). A CHECK could not be ensured over today's
  rows anyway.

### 1.2 `hb_world.creatures`

| column | type | change |
|---|---|---|
| `damage_min`, `damage_max` | int | none |
| `hit_ratio` | int, default 0, CHECK >= 0 | **new**, directly after `damage_max` |
| `dodge_min`, `dodge_max` | int, default 0 | **renamed** from `defense_min` / `defense_max` (`renamed_from`), values kept (4a) |
| `defense` | int, default 0, CHECK >= 0 | **new**, flat cut on every blow, directly after `dodge_max`; 0 on every row (4a) |

- **No creature armor % and no block column (4a).** A creature blocks only through a script (sect. 2.1, hook
  `creature_before_block`).
- **The dodge RANGE stays**, because three paths read it and a rename keeps every path and every number:
  - the per-instance roll (`world_runtime_spawns.cpp:608`);
  - its persistence;
  - the experience award (`world_runtime_leveling.cpp:33-39`).
- **Companion rename:** `hb_gamedata.spawned_creatures.defense` -> `dodge` (`renamed_from`).

### 1.3 `hb_world.item_effects`

New `game::item_effect` kinds, APPENDED (values stable). All use `trigger_type` 4 `on_equip` and a fixed value
(`value_min = value_max >= 1`), and are read from worn, unbroken items:

| kind | name (`item_effect_key`) | counts on | value_min means |
|---|---|---|---|
| 15 | `hit_ratio_bonus` | any equippable | + hit ratio points |
| 16 | `dodge_bonus` | any equippable except a shield | + dodge points |
| 17 | `defense_bonus` | any equippable | + flat defense (scope: sect. 2.1) |
| 18 | `defense_percent_bonus` | any equippable | + % on base piece defense (scope: sect. 2.1) |
| 19 | `physical_absorb` | any equippable | % of a landed physical blow absorbed |
| 20 | `critical_damage_bonus` | any equippable | + % on a player critical's damage |
| 21 | `block_chance_bonus` | a shield only | + block chance points, added after the % bonus |
| 22 | `block_chance_percent_bonus` | a shield only | + % on the mastery-scaled base block chance |

- An effect on an item where it does not count is reported once at boot and never applied (kinds 16, 21, 22).
- The shield-absorb kind (4a Q6) is not added now; it will be appended as 23.
- **Model:** widen `CK kind BETWEEN 1 AND 22` and `retire_check` the 1..14 range (the pattern at
  `world_model.cpp:456`). Table check `ck_item_effects_fixed_stat_bonus`: `kind NOT BETWEEN 15 AND 22 OR
  (value_min = value_max AND value_min >= 1)`.
- **Seeds:** none. No item carries one of these effects yet.
- **Localization rows** (hb_world `localization`, enUS, keyed by kind like the 14 existing ones; wording is a PM
  default):

| key | text |
|---|---|
| `effect.hit_ratio_bonus.description` | Hit ratio +{value_min}. |
| `effect.dodge_bonus.description` | Dodge +{value_min}. |
| `effect.defense_bonus.description` | Defense +{value_min}. |
| `effect.defense_percent_bonus.description` | Defense +{value_min}%. |
| `effect.physical_absorb.description` | Absorbs {value_min}% of physical damage. |
| `effect.critical_damage_bonus.description` | Critical damage +{value_min}%. |
| `effect.block_chance_bonus.description` | Block chance +{value_min}. |
| `effect.block_chance_percent_bonus.description` | Block chance +{value_min}%. |

### 1.4 `hb_world.status_effects`

- `defense_bonus` -> `physical_absorb_pct` (`renamed_from`, same position), CHECK 0..100: the % of a landed
  physical blow the status absorbs.
- Values: defense_shield 15 -> **10**, greater_defense_shield 30 -> **20** (4a).
- It SHARES the one 80% cap with `physical_absorb` item effects (4a order).
- Not `status_effect_damage_modifiers` rows: that table is the spell-protection path (`catalog_protection_scale`).
  A `physical` row there would also cut physical spells, and would apply twice to a shot (arrows pass {arrow,
  physical}).

### 1.5 Seeds

**Items**
- `defense`: unchanged (today's values, 1999 value1).
- `chain_hose` (103): `equip_position` 2 -> 4 (pants, i.e. the legs location).
- `block_chance` on the nine shields = the value at mastery 100, by the rule round(value1 x 20 / 35), so the tower
  shield reaches the 20% base cap (PM default D4; derived; **unverified balance**):

| shield (id) | value1 | `block_chance` |
|---|---|---|
| wooden (8) | 8 | 5 |
| leather (80) | 10 | 6 |
| targe (81) | 13 | 7 |
| scooter (82) | 16 | 9 |
| blonde (83) | 18 | 10 |
| iron (84) | 22 | 13 |
| kite (85) | 26 | 15 |
| heater (86) | 30 | 17 |
| tower (87) | 35 | 20 |

**Creatures**
- `hit_ratio` = 1999 NPC.cfg HR (case 5), twin by name (measured, 100 rows):

| creatures | hit_ratio |
|---|---|
| crops | 10 |
| shopkeeper_weapon, gandalf, howard, tom, william, kennedy, gail | 20 |
| slime | 30 |
| rabbit | 35 |
| giant_ant | 40 |
| cat | 45 |
| amphis | 50 |
| orc | 70 |
| scorpion | 80 |
| zombie | 90 |
| skeleton, orc_mage | 100 |
| clay_golem, stone_golem | 150 |
| hellhound, giant_frog | 170 |
| rudolph, cyclops, ice_golem, tentocle | 180 |
| troll, giant_crayfish, giant_plant | 200 |
| cannibal_plant, ogre, mountain_giant, dire_boar, liche, frost, guard_aresden, guard_elvine, guard_neutral | 230 |
| claw_turtle | 280 |
| stalker, werewolf, master_mage_orc, nizie | 300 |
| ettin | 350 |
| giant_lizard | 400 |
| beholder, dark_elf | 450 |
| dragon (1999 Barlog), demon, unicorn, gargoyle, centaurus, minotaur | 500 |
| the 10 crusade structures (63-72), grand_magic_generator x2, mana_stone | 500 |
| light_war_beetle x2, gods_hand_knight, temple_knight, catapult x2 | 500 |
| elf_master x2, heavy_battle_tank x2, crossbow_turret x2, ancient_cannon x2 | 500 |
| dark_knight x2 | 600 |
| hellclaw, gods_hand_knight_mounted, battle_golem, sorceress x2, ancient_temple_knight x2, barbarian x2 | 1000 |
| tigerworm | 1200 |
| wyvern, fire_wyvern | 1300 |
| abaddon | 1600 |
| mcgaffin, perry, devlin | 2000 |

- No-1999-twin rule: take the HR of the 1999 row the creature was authored from. With none, `hit_ratio` =
  round(`dodge_max` x 5 / 3); the median 1999 HR:DR ratio over the 46 twinned monsters (ids 1-48 without the two
  dummies) is 1.67, derived. Applied:
  - black_cat 107 -> 45 (cat);
  - black_widow_spider 108 -> 100 (skeleton);
  - aresden_knight 102, elvine_knight 103, kestra 109 -> 20 (town NPCs);
  - training_dummy 101 -> 0 (deals no damage).
- `dodge_min/max`: unchanged. `defense`: 0.

**Statuses**
- `physical_absorb_pct`: 10 / 20.

### 1.6 `equip_position` -> hit location (`src/shared/game/item.h:17`)

New in `src/shared/game/item.h`:

```cpp
enum class hit_location : std::uint8_t { body = 0, legs = 1, arms = 2, head = 3, shield = 4 }; // stable
inline constexpr std::size_t hit_location_count = 5;
[[nodiscard]] constexpr std::optional<hit_location> hit_location_of(equip_position position, int item_sub_type);
```

| equip_position | location | its defense at that location |
|---|---|---|
| 2 body | body | |
| 4 pants, 5 feet | legs | pants + feet summed |
| 3 under_armor | arms | hauberks |
| 1 head | head | |
| 15 full_body | body, legs, arms, head | counts at all four (`hit_location_of` returns body; the profile spreads it) |
| 7 left_hand, sub_type shield | shield | full value here; 50% at every other location |
| 6, 8-14 (neck, weapon hands, fingers, back, bow, finger) | none | ignored |

### 1.7 Migrations (append-only; header `-- release: 0.4.5-alpha`, as world 0157)

Model changes ship in the same build:
- items `block_chance`;
- creatures `hit_ratio`, the two dodge renames and `defense`;
- item_effects kind range 1..22 with the 1..14 retire and the fixed-bonus check;
- spawned_creatures `defense` -> `dodge`;
- status_effects `defense_bonus` -> `physical_absorb_pct`.

World data (`stage/server/db/world/data/`):
1. `0158_shield_block_chance_and_chain_hose_slot.sql` - the nine shields' `block_chance`; `chain_hose` (103)
   `equip_position` 2 -> 4.
2. `0159_combat_stat_effect_descriptions.sql` - the eight `effect.<kind>.description` enUS rows (INSERT ... ON
   DUPLICATE KEY UPDATE, as 0157).
3. `0160_creature_hit_ratio.sql` - creatures `hit_ratio`, UPDATE by id.
4. `0161_defense_shields_absorb_percent.sql` - status_effects `physical_absorb_pct` 10 (id 2) / 20 (id 3).

Player data (`stage/server/db/player/data/`):
5. `0007_worn_chain_hose_to_bag.sql` - every `player_items` row with `item_id` 103 and `location` 1 (equipped) moves
   to `location` 0 (inventory), `worn_slot` 0. Ids are stated, as player 0006 does. `pos_x` / `pos_y` are kept (PM
   default; the bag layout is free placement). Re-running converges.

Server code requires world data **0161** and player data **0007**.

## 2. SERVER

### 2.1 The resolve (new `src/server/combat_resolve.h/.cpp`, pure, roll injected)

One resolve for every physical blow: melee swings and bow shots, players and creatures.

```cpp
struct attacker_profile { int hit_ratio = 0; int critical_flat = 0; int critical_damage_pct = 0; };
struct defender_profile
{
	int dodge = 1;
	std::array<int, hb::shared::game::hit_location_count> piece_defense{}; // base defense per location
	int shield_defense = 0;      // the worn shield's base defense (piece_defense[shield] too)
	bool shield_worn = false;    // worn and unbroken: the shield location joins the roll
	int block_chance_pct = 0;    // final, capped; a creature: what creature_before_block set (0 default)
	int defense_percent = 0;     // sum of defense_percent_bonus
	std::array<int, hb::shared::game::hit_location_count> flat_bonus{}; // defense_bonus per location
	int absorb_pct = 0;          // item physical_absorb + status physical_absorb_pct, capped
	int creature_defense = 0;    // a creature: its column
	bool has_locations = false;  // false = a creature: no location roll is drawn
};
struct physical_blow { int raw_damage = 0; bool critical = false; bool from_behind = false; };
enum class blow_result : std::uint8_t { dodged, blocked, landed };
struct physical_outcome
{
	blow_result result = blow_result::dodged;
	int chance_pct = 0;
	std::optional<hb::shared::game::hit_location> location;
	int damage = 0; // landed only: after every cut, at least 1
};
[[nodiscard]] physical_outcome resolve_physical_blow(const physical_rules& rules, const attacker_profile& attacker,
                                                     const defender_profile& defender, const physical_blow& blow,
                                                     hb::shared::util::rng& roll);
```

**The resolve order.** It runs after the unchanged refusals (reach, zone, permission, god mode, arrival grace, the
leash evade). 4a: "Block, %, flat, floor 1".

1. **Hit roll.**
   - dodge = max(1, from_behind ? dodge / behind_divisor : dodge).
   - chance = clamp(floor(HR / dodge x ratio_scale), chance_min, chance_max).
   - `roll.range(1, 100) > chance` -> `dodged`, damage 0.
2. **Block roll.** Applies to any target with block_chance_pct > 0: a player with a worn, unbroken shield, or a
   creature a script granted. Melee and bow shots alike (4a).
   - It is skipped when `from_behind`, unless `block.from_behind` is true (PM default D3).
   - `roll.range(1, 100) <= block_chance_pct` -> `blocked`, damage 0.
   - A chance of 0 draws no roll.
3. **Damage.**
   - raw arrives with STR (melee) or falloff (bow) and the dash flat bonus already in.
   - A PLAYER critical adds `critical_flat` = max(flat_min, floor(level / flat_level_divisor)), then multiplies by
     (100 + critical_damage_pct) / 100.
   - A creature critical adds nothing (4a O1).
   - Berserk scaling stays where it is today, before the resolve.
4. **Location** (player target only).
   - `roll.range(1, W)` over the weights of the locations present; W is their sum.
   - The shield's 20 joins only when `shield_worn`. With no shield the other four share the roll in proportion
     (35/80, 20/80, 15/80, 10/80).
   - A creature target draws no location roll.
5. **Percent.** damage = raw - floor(raw x absorb_pct / 100), where absorb_pct = min(absorb_cap, item
   `physical_absorb` + status `physical_absorb_pct`).
6. **Flat.**
   - Player: base = piece_defense[location] + (location != shield ? floor(shield_defense x off_location_pct /
     100) : 0); cut = floor(base x (100 + defense_percent) / 100) + flat_bonus[location].
   - Creature: cut = its column `defense`.
   - **Roll and cap** (user ruling 2026-10-29, "I think the roll and 75% cap is good. Lets go with that"; their
     idea: "if the defense is 53... We would take 1/3 and roll between 1/3 and 53 - and that is the damage
     mitigation"): rolled = uniform in [max(1, ceil(cut x `defense.roll_min_pct` / 100)), cut] (cut 0 stays 0);
     applied = min(rolled, floor(damage x `defense.flat_cap_pct` / 100)). Settings `combat.defense.roll_min_pct`
     33 and `combat.defense.flat_cap_pct` 75. The shield share rolls with the piece, as one cut.
   - damage -= applied.
7. **Floor** at 1. Then the health funnel runs as today (scripts, the `armored` modifier, the protection scale on
   arrows).

**Defense effect scope** (PM default D2): `defense_bonus` and `defense_percent_bonus` on a LOCATION piece count only
when that location is struck; on a shield they count fully at the shield location and 50% elsewhere, as its base
does. On a non-location item (ring, amulet, cape) they count at every location. `defense_percent` sums every worn
percent effect and applies to the struck base.

**Block chance** (4a caps; both are settings):
- base = floor(column + column x shield mastery x `block_skill_bonus_pct` / 10000). The column is the shield's own
  block chance at Shield skill 0 (mastery id 9, 0..100); full skill adds `block_skill_bonus_pct` (50) of it. No base
  cap (user ruling 2026-10-29: "The shield gives block chance, the shield skill increases block chance"; skill x 50%
  of the shield; only the 50 hard cap remains). Supersedes D5.
- total = floor(base x (100 + `block_chance_percent_bonus`) / 100) + `block_chance_bonus`. Both bonuses count only
  from effects ON THE WORN SHIELD.
- block_chance_pct = min(block_hard_cap, total).
- Worked example: a tower shield (20) blocks 20% at mastery 0, 25% at 50 and 30% at 100; a wooden shield (5) 5% and
  7%. Bonuses lift the total to 50 at most.

**Creature block (script only, 4a).** New hook `hook_creature_before_block`, declared in `scripts/creature_hooks.h`
and registered in `hook_id.h` as `creature_before_block`:
- fields: `context`, `attacker_id`, `delivery` (melee / arrow), `block_chance_pct` (in-out, starts 0).
- It fires once per blow that reached step 2 on a creature target; the result is clamped to the hard cap.
- No script listens today. With no listener it is not fired (the `has_listener` gate), so it costs nothing.

**Profiles.** These REPLACE `player_defense` and `creature_defense`; `mitigated_damage` is deleted.
- `player_attacker_profile(session, attack_type, mastery_id)`:
  - hit ratio = mastery of `mastery_id` (melee: `melee_mastery_of`, hand_to_hand when bare or broken; bow: the bow's
    `mastery_id`, archery 7) + `base_hit_ratio` + max(0, DEX - `dex_bonus_above`) x `dex_bonus_per_point` +
    `hit_ratio_bonus` effects;
  - plus the dash bonus, or the critical bonus (`critical_hit_ratio_bonus` for melee, `bow_critical_hit_ratio_bonus`
    for a bow);
  - `critical_flat`, and `critical_damage_bonus` effects.
- `creature_attacker_profile(npc, attack_type)`: the `hit_ratio` column + the dash / melee critical hit ratio bonus;
  `critical_flat` 0, crit % 0.
- `player_defender_profile(session)`: dodge = AGI x 2 (term map) + `dodge_bonus` effects; pieces, shield, block,
  absorb and effects as above.
- `creature_defender_profile(npc)`: instance dodge; `defense` column; absorb = status `physical_absorb_pct`
  (capped); no locations; block_chance_pct from the hook.

**Caching and mastery reading.**
- The player's profiles, minus the per-swing attack_type bonus, are cached on the session (`session.combat_profile`).
  They are rebuilt on the triggers of sect. 3.3, so a blow walks no inventory.
- Add `[[nodiscard]] int mastery_value(const client_session&, int mastery_id) const` (0 when not held).
  `held_mastery` is non-const and inserts, so it cannot serve here.

**Outcomes per call site** (`world_runtime_combat.cpp`, measured lines):
- **Melee:** `land_player_swing` :1069-1095, `creature_attack` / `creature_attack_creature` :1953-1982.
  - `dodged`: no wear, no health delta, `swing_outcome::dodged`; attacker weapon mastery +1; a creature is woken.
  - `blocked`:
    - attacker weapon wear; the blocker's shield takes `armor_wear_per_hit`, and no other piece does;
    - no health delta; `swing_outcome::blocked`;
    - a player blocker's shield mastery +2 (`mastery_units_success`), attacker mastery +1;
    - a creature is woken;
    - no harm-aggression mark (PM default D7).
  - `landed`: `outcome.damage` goes into `apply_health_delta` as today; wear as today; shield mastery +1 as today.
- **Raw damage:** `roll_swing_damage` :1368-1410, `roll_creature_damage` and `roll_shot_damage` :1438-1453 return
  raw, with no target-defense parameter; `critical_flat_bonus` is gone.
- **Bows:** `resolve_pending_arrows` :1552-1583. After the leash `strike_evaded` check, the shot is resolved.
  - `dodged` -> `ranged_impact.hit = attack_hit_dodged`, archery +1.
  - `blocked` -> `attack_hit_blocked`, shield wear, +2.
  - `landed` -> then the protection scale as today.
  - The arrow is consumed in every case.
- **Deleted:** `player_defense` :43, `creature_defense` :1937, `mitigated_damage` :27, `landed_shot_damage` :1455.
  `status_defense_bonus` becomes `status_physical_absorb_pct`.

`from_behind` = attacker facing == target facing, read at impact. For a bow, it is the shooter's facing at the shot.

### 2.2 Settings (`worldserver.json` "combat"; `physical_rules` in `combat_config.h`; keys in `world_config.cpp`)

| key | default | meaning |
|---|---|---|
| `combat.hit.chance_min_pct` | 15 | floor of the hit chance |
| `combat.hit.chance_max_pct` | 99 | ceiling |
| `combat.hit.ratio_scale` | 50 | chance = HR / dodge x this |
| `combat.hit.base_hit_ratio` | 50 | flat player hit ratio |
| `combat.hit.dex_bonus_above` | 50 | DEX above this adds to hit ratio |
| `combat.hit.dex_bonus_per_point` | 1.0 | hit ratio per DEX point above it |
| `combat.hit.dodge` | `{"agi": 2.0}` | stat term map for player dodge |
| `combat.hit.dash_hit_ratio_bonus` | 20 | |
| `combat.hit.critical_hit_ratio_bonus` | 100 | a melee critical |
| `combat.hit.bow_critical_hit_ratio_bonus` | 0 | a bow critical |
| `combat.hit.behind_dodge_divisor` | 2 | |
| `combat.location.weights` | `{"body":35,"legs":20,"arms":15,"head":10,"shield":20}` | boot refuses a negative weight or all four armor locations at 0 |
| `combat.location.shield_off_location_pct` | 50 | share of the shield's defense when another location is struck |
| `combat.absorb.cap_pct` | 80 | the one cap on item + status absorb % |
| `combat.block.skill_bonus_pct` | 50 | how much full Shield skill adds, as a % of the shield's own value |
| `combat.block.hard_cap_pct` | 50 | the most block chance ever reaches |
| `combat.block.from_behind` | false | whether a blow from behind can be blocked (PM default D3) |
| `combat.critical.flat_min` | 10 | a player critical's flat damage floor |
| `combat.critical.flat_level_divisor` | 10 | flat = max(flat_min, level / this) |

- (Retired 2026-10-29 with the base cap: the boot check of `block.base_cap_pct` against `block.hard_cap_pct`.)
- The dodge term map reuses `pool_formula`'s vocabulary without its "at least 1" clamp.
- **Retired keys:** `combat.defense.k`, `combat.defense.cap`, `combat.critical_flat_bonus`, with their
  `combat_config` fields. `dash_flat_bonus` stays.
- **Named constants:** `percent_dice_sides = 100`, `mastery_full = 100`, `landed_damage_floor = 1`.

### 2.3 Self-test cases (`DEF_CLAUDE_TESTING`, forced rolls)

1. **Chance:** HR 50 vs dodge 20 -> 99; 50 vs 85 -> 29; 1 vs 1000 -> 15; dodge 0 reads as 1.
2. **Behind:** same facing halves dodge (85 -> 42, chance 59); any other facing does not.
3. **Dodged:** damage 0, no wear, no health delta, attacker mastery +1, a creature woken; `dodged` sent (melee) or
   `attack_hit_dodged` (bow, arrow consumed).
4. **Block roll:**
   - chance 15: roll 15 blocks, 16 does not;
   - no shield or chance 0 -> no roll drawn; a broken shield never blocks;
   - from behind never blocks (default); a bow shot blocks like a swing;
   - a dodge draws no block roll (rng sequence).
5. **Blocked:** damage 0, no health delta, shield wear only, blocker shield mastery +2, attacker +1; `blocked` reaches
   the attacker, the target and an observer.
6. **Block chance:**
   - column 20: mastery 0 -> 0, 50 -> 10, 100 -> 20; column 40 at mastery 100 -> 20 (base cap);
   - base 20 + 50% -> 30, then + 5 flat -> 35; base 20 + 100% + 20 flat -> 60 -> 50 (hard cap);
   - a `block_chance` column or block effect on a helm is reported at boot and adds 0;
   - (Retired 2026-10-29: the base-cap ordering check.)
7. **Creature block hook:**
   - no listener -> no block roll for a creature;
   - a probe script setting 100 -> every front blow blocked;
   - setting 90 -> clamped to 50.
8. **Attacker profile:**
   - bare hand reads hand_to_hand; a weapon its mastery_id; a bow archery;
   - DEX 50 -> +0, DEX 80 -> +30;
   - dash +20; melee critical +100; bow critical +0;
   - `hit_ratio_bonus` sums; a bag copy adds 0.
9. **Critical:** level 1 -> flat 10, level 180 -> 18; raw 20 + 10 at crit 50% -> 45; crit % ignored on basic and
   dash; a creature critical adds 0.
10. **Location:**
    - with a shield, rolls over 1..100: body 1-35, legs 36-55, arms 56-70, head 71-80, shield 81-100;
    - with no shield, over 1..80, same bands;
    - a creature target draws no location roll.
11. **Flat:**
    - body 37 with a 35 shield worn -> 37 + 17 = 54; shield struck -> 35;
    - legs = pants + feet; full_body at all four;
    - `defense_percent_bonus` 10 on 54 -> 59; a helm's `defense_bonus` counts only at head, a ring's everywhere;
    - a broken piece adds 0.
12. **Order and %:**
    - item 30 + status 20 = 50; item 70 + status 20 -> 80;
    - raw 100, absorb 50, flat 20 -> 30 (the percent comes before the flat);
    - raw 7, absorb 40 -> 5; anything below 1 -> 1.
13. **Defense Shield / Greater:** 10% / 20%, from `physical_absorb_pct`, on a player and on a creature.
14. **Creature target:** cut by its `defense` column (0 when seeded); the `armored` modifier still cuts after.
15. **Refusals:** god mode, arrival grace and the leash evade still decide before the hit roll.
16. **Experience:** the award is identical before and after the rename for every creature.
17. **`combat_stats`:** equals the cached profiles after equip, unequip, a break, a weapon or shield mastery raise,
    allocation, level up, status on / off and a config reload; sent at most once per tick.
18. **Config:** the default "combat" block parses to the seeded `physical_rules`; retired keys are reported.
19. **Ignored effects:** `dodge_bonus` on a shield is reported and ignored; `defense` on a cape or ring is ignored.

## 3. CLIENT <-> SERVER

### 3.1 New outcome values (append-only, stable)

| wire | value | meaning | client draws |
|---|---|---|---|
| `swing_outcome::dodged` (protocol.h:2991) | 4 | the hit roll failed; damage 0, killed 0 | "Miss" over the TARGET |
| `swing_outcome::blocked` | 5 | the target's block held; damage 0, killed 0 | "Blocked" over the TARGET (the blocker) |
| `attack_hit_dodged` (protocol.h:2933), in `ranged_impact.hit` | 4 | a bow shot failed its hit roll | "Miss" over the target |
| `attack_hit_blocked`, in `ranged_impact.hit` | 5 | a bow shot was blocked | "Blocked" over the target |

- `swing_outcome_last` becomes `blocked`. The 15-byte `swing_resolution` entry and both bundles are unchanged;
  deserialize accepts 4 and 5.
- `attack_event.hit` never carries 4 or 5.
- `missed` keeps its meaning (found nothing at impact, draws nothing).

**Recipients.** `swing_resolutions` and `ranged_impact` already reach the attacker, the target and everyone
streaming either, so no new message is needed.

**Client handling.**
- Each word is queued at the blow's impact time, the way `evaded` is (`in_game_screen_interaction.cpp:820-828`,
  `:1142`): no flinch, no impact or pain sound.
- "Blocked" is drawn for every recipient (4a: over the blocker's head).
- "Miss" is drawn only when the local player is the attacker or the target (the damage-number rule; PM default
  D8).
- New lang keys in `lang.json`: `world.combat.miss` = "Miss", `world.combat.blocked` = "Blocked".

### 3.2 `combat_stats = 0x023A` (server -> the OWNER ONLY)

```cpp
struct combat_stats
{
	static constexpr message_id id = message_id::combat_stats;

	std::uint16_t hit_ratio = 0;           // a basic swing with the worn weapon (no dash / critical bonus)
	std::uint16_t dodge = 0;               // facing the attacker (halved from behind)
	// the flat cut when each location is struck: body, legs, arms, head, shield; base + shield share, effects applied
	std::array<std::uint16_t, hb::shared::game::hit_location_count> defense{};
	std::uint8_t physical_absorb_pct = 0;  // item + status, capped
	std::uint8_t block_chance_pct = 0;     // at the current shield mastery, bonuses applied, capped; 0 = no shield
	std::uint16_t critical_flat = 0;       // max(10, level / 10)
	std::uint16_t critical_damage_pct = 0; // worn critical_damage_bonus total
	[[nodiscard]] message serialize() const;
	[[nodiscard]] static std::optional<combat_stats> deserialize(const message& received);
};
```

- **Layout** (little-endian, 20 bytes): u16 hit_ratio, u16 dodge, u16 x5 defense, u8 physical_absorb_pct, u8
  block_chance_pct, u16 critical_flat, u16 critical_damage_pct. Deserialize refuses any short or trailing byte.
- **Sent** after `world_enter_response`, and when the profile changes: equip, unequip, a break, the swung weapon's
  or the shield mastery moving, stat allocation, level up, a status on or off, a config reload. Coalesced to one
  per tick per player. It is owner-only and event-driven, so it needs no bundle. It carries no tax and no hidden
  rate.

### 3.3 Other wire changes (same change set)

- `world_rules`: remove `defense_k` and `defense_cap_per_mille` (-8 bytes).
- `item_cache_row`: append `std::uint8_t block_chance` last, after `profession_id`; `item_columns` gains
  `"block_chance"`. `defense` keeps its slot and meaning.
- `status_effect_cache_row.defense_bonus` is renamed `physical_absorb_pct` (i32, bytes unchanged); the
  status_effects cache column list follows the rename.
- Eight new `item_effect` kind values (15-22) arrive in `item_effect_cache_row.kind` (bytes unchanged). Their text
  comes from the `effect.<kind>.description` cache rows.

## 4a. User answers (2026-10-28) - these override sections 1-3 where they differ

- Q4 DEX: "Restore 1999 term" - but split with Agility (we have 7 stats: str vit dex int mag spi agi):
  "DEX hit, AGI dodge". Hit ratio = weapon skill mastery + 50 + max(0, DEX - 50) + gear; dodge = AGI x 2 + gear.
- Q1 armor and dodge: "armor doesn't offer dodge, it offers damage mitigation. Agility, dex would offer dodge/hit
  ratio". Armor pieces give NO dodge; their base is the armor % (1999 value2). Today's `items.defense` on armor
  pieces is retired (not carried to dodge).
- Q2 Defense Shield / Greater Defense Shield: first "+40 / +100 dodge (1999)", then CORRECTED by the user: "Shields
  offer no dodge, only damage reduction." The shield spells stay a damage reduction (today's flat cut, 15 / 30),
  and no shield of any kind adds dodge.
- Absorb % (user, follow-up): "Absorb % is effect given only. Not an item field." Every absorb % (shield absorb, the
  physical-absorb %) is an item or status EFFECT, never an items column.
- Q3 a miss: "New word 'Miss'" - a floating Miss text, new lang key; so a miss needs its own client signal
  (not only `swing_outcome::missed` meaning "nothing").
- Q5 shield flat defense seed: "1999 value1 / 4 (2-8)".
- Q6 shields: "Shields get a flat defense value which is a flat cut of damage. Absorb % comes later as an optional
  effect" - no shield-absorb rows seeded now; the effect kind may wait for the later pass.
- Q7 arrows: "Full rules: hit roll too" - bow shots roll hit ratio vs dodge and take armor % + defense.
- Q8 jewellery: "Physical Absorb % is allowed, but not armor. Armor is for physical equippables" - the `armor`
  column only on body / head / arms / legs pieces; a separate physical-absorb % item effect may sit on any item.
- Q9 critical: "Flat MAX(10, cur_level/10) + crit damage % from gear. Offers a bit more at higher levels, but nothing
  overly crazy" - no 1999 level-% scaling; `critical_flat_bonus` replaced by that formula.
- Q10 creature armor cap: "80, same as players".

- O1 creature criticals: "Creatures don't get the bonus. Bonus is for player only. Creatures that have critical
  strike attacks are purely for added range effect. Any bonus is given through the scripting." No flat critical
  bonus and no crit damage % for creatures.
- O2 chain_hose: "Move to bag in migration".
- O3 physical absorb: "Shared 80%" with the location's armor %.
- O4 bow criticals: "No, because bows are good ranged options. So if we would add it would be +50 or +25" - a bow
  critical gets no +100; its hit bonus is a separate setting (see the follow-up).

- Bow critical hit bonus: "0 (setting, tunable)".
- ARMOR MODEL REVISED (user, 2026-10-28, supersedes the per-location armor % column of Q8 and section 1.1):
  "Equippable armor (shields included) get a base defense which is a flat damage reduction. Then we can have an
  effect to modify or add a flat or percentage bonus to armor."
  - There is NO `armor` column. Every armor piece AND shield carries a base flat `defense` (items.defense), seeded
    from today's values ("Today's values (1999 value1)": plate 37, helms 5-18, shields 8-35); the user retunes later.
  - Hit location roll includes the shield: "Shield is added as a hit location roll. If not selected in the roll, it
    only adds 50% of it's defense." Weights: "Body 35 legs 20 arms 15 head 10 shield 20"; with no shield worn its
    20 is shared back to the others (proportionally). The rolled location's piece defense cuts the hit; when the
    shield is not the rolled location, the shield adds 50% of its defense on top.
  - Effects may add a flat or a percentage bonus to armor (defense); physical absorb % is an effect (shared 80% cap
    as O3 - re-check the cap now that base armor is flat).
  - Defense Shield / Greater Defense Shield become a % damage reduction: "10% / 20%".

- BLOCK (user, 2026-10-28): "Shields should also get a block chance, which is a % chance to fully block an attack,
  which shows above the blockers head "blocked" this should be a column and a potential flat and % effect
  addition." A `block_chance` column (shields), effect kinds adding flat and % block chance, a full block = no
  damage, and a floating "Blocked" word over the BLOCKER's head (new lang key).
  Follow-up: "Only allowed on shields, ignored for any other authored item." Block chance (column and block effects)
  counts only on a shield; on any other item it is ignored (reported at boot, not applied).
  Caps: "Block cap of 20% at 100% mastery with no bonuses. Hard cap of 50%". Base block (the shield's column,
  scaled by shield skill mastery) reaches at most 20% at mastery 100; bonus effects add on top; the total never
  exceeds 50%. Both are settings. SUPERSEDED 2026-10-29: "The shield gives block chance, the shield skill increases
  block chance" - the column applies at skill 0, full skill adds 50% of it, no base cap, hard cap 50 stays.
- Order after a hit lands: "Block, %, flat, floor 1" - block roll; then % reductions (absorb effects + Defense
  Shield 10/20 %, sharing the 80% cap); then flat defense (location piece + 50% shield when not rolled + bonuses);
  floor at 1.
- Creatures: "Today's value -> dodge, defense 0" - today's creature defense moves to dodge; flat defense 0.
- Block scope: "Bows can be blocked"; "Creatures can block, but only with an authored script. None at this time."
  (no creature block column; a script hook may grant it).
- Overnight go-ahead (user): "Yes, build it, no merge" - implement, build, review, self-test, commit locally on
  dev-47-combat-stats; no push or merge; the in-game test is the user's.

## 4. PM defaults (no question blocks implementation)

Each item below is a minor choice the rulings leave open. Implementation proceeds with the default; the user may
overturn any of them later as a settings or data change.

- **D1 Block mastery shape:** linear, with the column as the value at mastery 100. A floor or a curve would need
  one more setting.
- **D2 Defense effect scope:** a defense effect on a location piece counts at that location (a shield's at full on
  the shield, 50% elsewhere); on a non-location item it counts everywhere.
- **D3 Block from behind:** off (`combat.block.from_behind` false); the shield faces forward.
- **D4 Block seed:** round(value1 x 20 / 35), giving 5-20% at mastery 100.
- **D5 (SUPERSEDED 2026-10-29, no base cap) Base cap applies to the scaled base:** the cap clamps the mastery-scaled base; bonuses go on top, as the 4a
  wording says.
- **D6 Capes:** their defense 2 / 5 is kept in data but counts nowhere; the server reports it once at boot.
- **D7 A blocked PvP blow:** ~~sets no mutual-combat mark~~ REVISED by the PM after review (2026-10-29): a dodged or
  blocked PvP swing DOES record the aggression mark. Otherwise an attacker whose every swing misses is never the
  first striker, and the defender who fights back is branded. User to confirm.
- **D11 Uniform cut:** a player whose every location cuts the same draws no location roll; the damage is identical
  (review finding 5, accepted).
- **D8 Who sees Miss:** the attacker and the target only; Blocked is seen by everyone (4a).
- **D9 chain_hose bag position:** `pos_x` / `pos_y` kept.
- **D10 Effect wording:** the eight descriptions in sect. 1.3.

Balance note (derived, not played): with today's defense values, a body hit on plate (37) plus half a tower shield
(17) cuts 54 flat, while the strongest player weapon rolls 5-26 before STR (about 52 at the STR cap). Most player
blows on a fully armored target will land for 1 until the user retunes the defense values, as 4a plans to.
Creatures hit hard enough that this matters mainly in PvP.

## 5. Differences from 1999

- **Stats:** dodge comes from Agility (AGI x 2), not DEX; DEX feeds only hit ratio (max(0, DEX - 50)). 1999 had no
  Agility.
- **Armor value:** armor pieces and shields give no dodge. 1999 added every defense item's value1 to DR; we use that
  same value1 as a FLAT cut at the struck location, which 1999 never had.
- **Hit locations:** a shield location (20%) is added, and is redistributed when no shield is worn. 1999 rolled body
  50 / legs 25 / arms 15 / head 10, applied a per-slot absorb % (value2, unused by us), and applied it to player
  targets only (so do we).
- **Shield share:** a worn shield adds 50% of its defense at every other location (new).
- **Absorb:** absorb % exists only as effects (items and statuses), under one 80 cap. 1999 kept absorbs in item
  values and capped armor and shield separately.
- **Defense Shield / Greater Defense Shield:** absorb 10% / 20%. 1999 Protect 3/4 added +40 / +100 DR.
- **Block is new:** a shield's block chance, scaled by the Shield skill (base cap 20%, hard cap 50%), fully stops a
  blow or a shot and shows "Blocked". Creatures block only by script. 1999 had no block; its shield absorbed
  v1 - v1/3 when a d100 fell at or under the shield skill.
- **VIT:** the 1999 VIT cut (`iDice(1, VIT/10) - 1`) is retired ("VIT only life").
- **Critical:**
  - ours: a player critical adds flat max(10, level / 10) + crit % from gear; creature criticals add nothing; a bow
    critical gets a 0 hit bonus by default (melee +100);
  - 1999: damage x level / 100, per-weapon-skill extras and +100 HR on every critical; its "Critical Hit Damage"
    was a flat add on combo hits.
- **Miss:** a miss draws a floating "Miss" word. In 1999 a miss drew nothing.
- **Bows:** they use the same hit roll and cuts as melee (as 1999), replacing the 2026-10-06 "arrows always hit"
  rule.
- **Creatures:** dodge rolls per instance from a range (all rows min = max today); 1999 DR was fixed per type.
  Creature flat `defense` is new and seeded 0 (1999 had none; physical absorb stays the `armored` modifier).
- **Not ported:** combo bonus, the 10% forced miss when hungry or at 0 SP, small / large target dice, fight-zone and
  Heldenian +33%, crusade duty bonuses, the hero-armour +100 HR set bonus, special abilities 50-52, lucky-effect
  survival, weather penalties on bows.
- **Shield wear:** 1999 wore the shield only when its absorb held. Ours wears the shield on a block, and one random
  worn piece on a landed blow.
- **full_body suits:** count at every armor location (no 1999 equivalent).

## 6. Work split

Order: sql and server start together, against this contract. Client starts together with them, against sect. 3.
Nothing boots until all three land in one change set; then the PM builds and deploys.

### 6.1 sql agent

Files:
- `src/schema/models/world_model.cpp`:
  - items `block_chance` (after `defense`, CHECK 0..100);
  - creatures `hit_ratio` (after `damage_max`), `dodge_min` / `dodge_max` (`renamed_from` defense_min / max),
    `defense` (after `dodge_max`, CHECK >= 0);
  - item_effects kind CHECK 1..22, retiring 1..14, plus `ck_item_effects_fixed_stat_bonus`;
  - status_effects `physical_absorb_pct` (`renamed_from` defense_bonus, CHECK 0..100).
- `src/schema/models/gamedata_model.cpp`: spawned_creatures `dodge` (`renamed_from` defense).
- `stage/server/db/world/data/`: 0158, 0159, 0160, 0161 (sect. 1.7), each with the `-- release: 0.4.5-alpha`
  header.
- `stage/server/db/player/data/0007_worn_chain_hose_to_bag.sql`.
- `src/shared/db/**`: only if a column list it owns names a renamed column.

Must match: the column names, types, positions and seed values in sect. 1; the kind numbers 15-22; the status ids
2 / 3; the item ids in sect. 1.5.

Wiki (to the PM for `hba-documentation`):
- the item_effects kinds 15-22;
- `items.block_chance`, the value at mastery 100;
- `creatures.hit_ratio`, `dodge_*` and `defense`;
- `status_effects.physical_absorb_pct`;
- the `hit_location` codes 0-4.

### 6.2 server agent

Files:
- `src/shared/game/item.h`:
  - `item_effect` 15-22, `item_effect_key` strings, `item_effect_kinds`;
  - `hit_location`, `hit_location_count`, `hit_location_of`.
- `src/shared/net/protocol.h` / `protocol.cpp`:
  - `swing_outcome::dodged` / `blocked`, `swing_outcome_last`, `attack_hit_dodged` / `attack_hit_blocked`;
  - `combat_stats` (0x023A) with serialize / deserialize;
  - the `world_rules` field removal;
  - `item_cache_row.block_chance` appended;
  - the `status_effect_cache_row` rename.
- `src/shared/net/cache_catalog_columns.h` and `cache_service.cpp`: `"block_chance"`, the status column rename.
- `src/server/combat_resolve.h/.cpp` (new): `physical_rules`, the profiles' data types, `resolve_physical_blow`.
- `src/server/combat_config.h/.cpp`, `src/server/world_config.cpp`: the sect. 2.2 keys; the retired keys removed.
- `src/server/world_runtime_combat.cpp`, `world_runtime_masteries.cpp`, `world_runtime_statuses.cpp`,
  `world_runtime.h`: the profiles, the call sites of sect. 2.1, `mastery_value`, the session profile cache and the
  `combat_stats` send.
- `src/server/item_service.cpp`, `creature_service.cpp/.h`, `world_runtime_spawns.cpp`,
  `world_runtime_persistence.cpp`, `world_runtime_leveling.cpp`, `world_runtime_content.cpp`: the column reads and
  renames; the boot checks of sect. 1.1 and 1.3.
- `src/server/spell_service.h/.cpp`: `defense_bonus` -> `physical_absorb_pct`.
- `src/server/scripts/creature_hooks.h`, `hook_id.h`: `hook_creature_before_block`; the probe script used in test 7.
- `src/server/world_runtime_self_test*.cpp`: sect. 2.3, plus updating the existing tests that read
  `critical_flat_bonus`, `player_defense`, `creature_defense` or `mitigated_damage`.

Must match: sect. 1 (the sql agent's columns; requires world 0161 and player 0007) and sect. 3 (the client's wire).

### 6.3 client agent

Files:
- `src/client/in_game_screen_interaction.cpp` / `in_game_screen.h`:
  - handle `swing_outcome::dodged` / `blocked` and `ranged_impact.hit` 4 / 5;
  - queue the Miss word (local attacker or target only) and the Blocked word (every recipient) over the target at
    impact; no flinch, no pain sound.
- `src/client/in_game_screen_network.cpp`: dispatch `combat_stats` (0x023A) and store it.
- `src/client/character_sheet_dialog.cpp/.h`, `in_game_screen.cpp` (the sheet feed at :1670-1698):
  - drop `compute_combat`'s defense, damage reduction and `defense_k` math;
  - show from `combat_stats`: Hit ratio, Dodge, Defense (body / legs / arms / head / shield), Physical absorb, Block
    chance, Critical damage;
  - Damage, Attack speed and DPS stay client-derived as today.
- `src/client/inventory_panel.cpp`, `item_text.cpp/.h`: the tooltip shows Block chance on a shield (the column, the
  value at full skill); Defense stays.
- `src/client/in_game_screen_agent.cpp`, `packet_journal.cpp`: names for the new outcomes and `combat_stats` in the
  journal (`DEF_CLAUDE_TESTING`).
- `stage/client/data/general.hba` (`data/lang.json`), via the Workbench:
  - `world.combat.miss` "Miss", `world.combat.blocked` "Blocked";
  - the new sheet labels (for example `charsheet.hit_ratio`, `charsheet.dodge`, `charsheet.defense_body` ... `_shield`,
    `charsheet.physical_absorb`, `charsheet.block_chance`, `charsheet.critical_damage`);
  - `item.tooltip.label.block_chance`;
  - the same change retires `charsheet.damage_reduction` if it becomes unused.

Must match: sect. 3 exactly (values 4 / 5, the 20-byte `combat_stats` layout and its field order, `world_rules`
without the two fields, `item_cache_row.block_chance` last).
