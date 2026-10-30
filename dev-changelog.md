## Item requirements, full swing and AGI bow damage (HB-0775)

Contract: `.claude/design/plans/item_requirements_contract.md` (user rulings 2026-10-29).

### Server

**Added**
- One shared rule (`shared/game/item_requirements.h`): level and all seven stat requirements checked against full stats (`full_stats` = base + gear + status, never capped), in order level, STR, VIT, DEX, INT, MAG, SPI, AGI; a stat requirement of `net::character_stat_base` (10) or less never applies. Shared `equip_notice_of`, `is_magic_wand` (sub-type wand worn in the right hand: STR is a hard gate, never a full swing; two-handed battle staffs stay melee), and `swing_item_of` / `requirements_of` templates over any item row (server definition and client cache row).
- Equip refusals send notice 60-64 and 66-68 (`equip_requires_level` / `_str` / `_dex` / `_spi` / `_agi`, `_vit` / `_int` / `_mag`) with the item and the required value. Worn items that stop qualifying come off in `settle_worn_requirements()` (one per pass until stable, on the poll): to the bag, or at the owner's feet when the bag is over its limit (soulbound / account-bound or a full tile keep it in the bag), with notice 65 (`item_unequipped_requirements`). GM mode does not bypass requirements.
- Full swing: a melee weapon equips at max(ceil(R/2), 10) and swings up to `combat.full_swing.slowest_pct` (default 50, live) slower at that minimum, linear to full speed at R, all of it in the wind-up (`wind_up_timing`: total S(1+k), impact fS + kS). The swing floor, impact delay, movement hold, dash and staff bolt follow it; bows and resource strikes are never slowed.
- Bow shots scale with full AGI: `stat_ramp(AGI) x combat.agi_damage_bonus_max` (default 0.5, +50% at 200 AGI, live), after falloff and before Berserk (supersedes the 2026-10-06 "No stat scales a shot"). STR's melee bonus stays +100%.
- Wire: the items cache row appends eight u8 requirements (level, str, dex, spi, agi, vit, int, mag; the row is now 58 fixed bytes plus the name); `world_rules` (0x00F8) adds i32 `agi_damage_bonus_per_mille` and u8 `full_swing_slowest_pct` (48 bytes); `attack_event` adds u8 `swing_slow_pct` (22 bytes); `action_notice` adds u16 `required_value`. All appended reads are `remaining()`-guarded.
- HB-0777: a dash needs 100% mastery in the swing's skill, like the critical strike; `critical_mastery_full` is renamed `special_attack_mastery_full` (shared helper and world_runtime member) and `handle_attack` downgrades a dash request below it to a basic swing (from the dash distance that basic is out of reach and dropped: no lunge, wear, training or cooldown). Self-test covers both sides of the gate; 3490/3490 pass.
- HB-0779: bows wear 1 durability every `combat.durability.bow_shots_per_wear` shots (default 3, live), counted per character in `client_session::bow_shots_since_wear` (`apply_bow_shot_wear`); melee wear unchanged.
- HB-0780: a creature carrying an entity modifier pays `experience.modifier_bonus` x its experience (default 1.5, live; `creature_experience_award`).
- HB-0781: `map_service` reads `maps.max_level`; `perform_warp` refuses a map change into a capped map above the cap (`map_level_refused`) with notice 69 `map_level_cap`, `required_value` = cap + 1. A character already inside stays; GM mode does not bypass.
- HB-0782: each level gained through `experience.level_gold_last_level` (20) pays `experience.level_gold` (100), paid in `advance_experience` so kills, citizenship, curve reloads and world enter all pay once; the gold, level, experience and stats persist in one unit; gold that does not fit lands at the owner's feet; at world enter it is owed until the bag loads.
- HB-0786: the level-up full heal fires only when a level at or below `experience.level_up_full_heal_last_level` (default 20, live) is gained (19 -> 22 heals, 20 -> 21 does not). Code defaults now match the shipped worldserver.json (curve 27.695 / 1.15 / 0.009, `base_hit_ratio` 20).
- `entity::advance(step, action_time_scale)` scales only the action / animation clocks; the slide clock keeps real time (server callers unchanged at 1.0).
- Self-tests: `self_test_requirement_rules` and `self_test_item_requirements` (refusals incl. VIT / INT / MAG, a requirement of 10 never applying, half-STR swing, +50% wind-up, the STR 14 magic wand gate with no slow swing, auto-unequip to bag and feet, AGI bow bonus), a full-speed Hatchet chop at STR 10; 3486/3486 pass.

### Client

**Added**
- Item tooltips (shops included) show a "Requires" block: Level, Strength, Vitality, Dexterity, Intelligence, Magic, Spirit, Agility rows, hidden when they never apply, drawn in `requirement_unmet` while unmet. A melee weapon's STR reads "Strength <equip min> (<full swing>)" with the full-swing figure dimmed while the swing would be slow.
- The equip pre-check runs the shared `check_requirements`; notices 60-68 go to the status feed with the item name raw from the cache. Thirteen lang keys (`world.notice.equip_requires_*`, `world.notice.item_unequipped_requirements`, `item.tooltip.requires`, `item.tooltip.label.level`, `item.tooltip.value.requirement`, `item.tooltip.value.full_swing_strength`).
- HB-0777: the dash lunge only starts at full mastery (`weapon_mastery_full()`); below it the click is a basic attack or approach.
- The Character sheet's Attack Speed and DPS use the wielded melee weapon's real swing interval (`wind_up_timing(...).total` with `own_swing_slow_pct()`, the same as the swing prediction), not the base `attack_swing_ms`; bows and bare hands keep the base swing.
- The Character tab's stat-column dropdowns get the Attributes category back as the first entry (removed with the Attributes tab; `charsheet.attributes` re-added).
- The items cache logs "0 gold currency rows" only for a non-empty catalog (the stale on-disk blob read before the server refresh no longer trips it).
- The user's tuned object shadows are promoted into `data/object_shadows.json` in `tiles.hba` (ids 476, 1017, 1018, 1021, 1022, 1027, 1030 added; 23 already matched); the local overlays were cleared.
- The editors' local authoring files (`object_shadows.local.json` and its `.bak`, `tile_overrides.local.json`, `object_footprints.local.json`) move from `data/` to the client dev directory `dev/` (`dev_directory.h`, shared with the light reload); saves create the folder; the existing files were moved. `logistics.json` stays in `data/`.
- HB-0783: `in_game_screen`'s destructor stops the map music (`stop_music()`); nothing stopped the looping theme when leaving the world.
- HB-0784: shop Buy cards get a Max button (min of `purchase_max` and what gold and costs afford, floor 1); steppers step 1 / Ctrl 5 / Shift 10 / Ctrl+Shift 100; lang key `shop.max`, bridge widget `max_<key>`.
- HB-0781: stepping onto a teleport tile makes that tile the move goal instead of clearing the goal, so a refused warp (level cap, jail lock, invalid or full destination) settles to the stand pose instead of looping the run on the tile (`advance_along_path`).
- HB-0781: notice 69 shows "You must be below level {0} to enter." (`world.notice.map_level_cap`) in the status feed.
- Slow melee swings stretch only the wind-up: own swings predicted with `swing_slow_pct` (raised, never lowered, by the server's echo), observed swings from `attack_event.swing_slow_pct`; the input gate matches the server's floor; resource strikes play at full speed.

**Changed**
- `stat_spirit_index` folded into `attribute_spirit` (attribute_labels.h).

### SQL

**Added**
- `items.required_level` (0-160), `required_str`, `required_vit`, `required_dex`, `required_int`, `required_mag`, `required_spi`, `required_agi` (0-200), default 0, in the restriction group after `faction_restriction`; limits are named (`models.h`).
- World 0165: melee `required_str` re-derived as 1999 `m_cSpeed x 13` (the 1999 full swing: speed - STR / 13; e.g. flameburge 60 -> 130, long_sword 14 -> 78, giant_sword 130 -> 156), the hatchet kept at 14 and pick_axe set to 0 so new characters can gather; the eight magic wands move their SPI values to `required_mag` with STR 14; `primitive_battle_staff` carries none.
- World 0163 seeds 81 items from the approved 1999-derived table (STR = 1999 weight / 100, level = 1999 level limit; DEX / SPI / AGI proposed; bows AGI first, then STR 60%, DEX 40%; values below 10 stored 0 except a melee weapon's STR; every UPDATE guarded on id and item_name). World 0164 swaps the display ids of `phylactery_of_agiliel` (343) and `kamea_of_raziel` (342) to match the Forge.
- HB-0785, world 0167: `dummy` experience 8-22 -> 13-28, `attack_dummy` 15-22 -> 16-34 (above the giant ant's 10-22; the tier generator excludes dummies).
- HB-0781: `maps.max_level` (int, default 0 = no cap, CHECK 0..`character_level_max` (160), the new general constant `item_required_level_max` now derives from) after `damage_allowed`; world 0168 sets 29 on the eight barracks rooms (ids 4-7, 30-33).
- HB-0791, world 0169: Howard (creature 55, the warehouses) is a Warehouse Keeper, not a Town Guard; his greetings, talk root and topics are rewritten to goods, the ledger and the caravans (text only, keys unchanged).
- World 0170: creature 53 `shopkeeper_weapon` is renamed `marta` (the general-goods shopkeeper, `marta_shop`), with her two enUS localization keys; id unchanged.
- World 0171 + 0172 (the user's authored overrides made live): both farm barracks entrances become the diagonal (7,7) (8,6) (9,5) from object 56 (afarm 53,133 / 54,132 / 55,131; efarm 95,149 / 96,148 / 97,147), and object 56 gains footprint tiles (7,5) (7,6) (8,5) (294 -> 297), also in `authoring/object_footprints.json`. 0172 exists because object 56 is placed on both farms and 0171's tiles covered efarm's old entrance (the map refused to load).
- HB-0778, world 0166 (generated): 53 wild creatures' `hit_ratio`, `dodge_min` / `dodge_max` and `experience_min` / `experience_max` from a threat score, sqrt(hp_max x (average melee + strongest script spell)); dodge on a log curve slime 20 -> liche 110 -> abaddon 212, hit slime 30 -> abaddon 1600; experience at reward 1.0, 1.125 from threat 171, 1.25 for bosses; liche hp 500-2250. Method: `.claude/design/plans/creature_tiering.md`.

### Config

**Changed**
- `combat.hit.base_hit_ratio` 50 -> 20 (a slime is hit 50% at mastery 0, 75% at 10). The levelling curve gains the live `experience.growth` (need(L) = base x L^exponent x curve_factor x e^(growth x L); 0 = the old curve; each bracket clamped to `leveling_max_need`); `base` 100 -> 27.695, `exponent` 0.78 -> 1.15, `growth` 0.009, fitted by a levelling simulation to about 2 / 11 / 15 / 31 h for 1-20 / 20-80 / 80-120 / 120-160 (59 h of plain grinding; quests and boosts to come). The config self-test's "every key is read" probe now moves a 0 default in a sub-step range. `worldserver.local.json`'s retired `combat.critical_flat_bonus` removed (local, untracked).

### Tools

**Added**
- `src/tools/scripts/gen_creature_tier_migration.py` (HB-0778): prints the creature tiering table or writes the next data migration; every anchor and target a named setting.

**Changed**
- The item Forge shows, validates and saves `block_chance` and the eight requirements; `forge_drift.py` compares them; the store was reseeded from the game (drift: 205 -> 1 difference, the draft Dye 0115).
