# Item affixes - sect. H: Mana Converting, HP / MP / SP recovery and one Agile (HB-0846, HB-0850)

DRAFT, proposed by the server agent; rewritten 2026-11-04 onto the tree after the special items (commits
2503e58e..97834ec4, world migrations 0202-0204). Nothing here is agreed or built. It extends `item_affixes_contracts.md`
(sect. G stays in force: G.1 one affix per 1999 value, G.4 prices, G.8 dedicated effect rows, G.10 one name per
attribute). It folds in the user's rulings of 2026-11-04 recorded in HB-0846 and HB-0850 (the latest wins): recovery
covers HP, MP and SP and multiplies the HB-0853 tick; steps are v x 7%; the cap is v3 = 21% per piece on armour,
hauberk, legs, helm and shield and v1 = 7% on boots, as a DATA limit; capes carry no affixes; Mana Converting stays
1999 (cap 13, +1 MP on a surviving spell hit); Agile is one affix at price 371; NO store rebalance; MP rounding is moot.

Citations: 1999 = `working/reference/original/HGServer/Game.cpp` (HGS) and `.../Client/LAN_ENG.H` (LAN), lines as read
2026-11-03; ours = branch `dev-55-mana-affixes` at 23a9a8cc, measured 2026-11-04 unless marked derived.

Contents: H.1 what 1999 did - H.2 the attributes - H.3 effect kinds and the boots class - H.4 server - H.5 wire and
cache - H.6 client - H.7 Agile collapse - H.8 stores - H.9 sql - H.10 self-tests - H.11 magic values for the wiki -
H.12 open questions.

## H.1 What 1999 did (read from source)

- **H.1.1 Mana Converting** (primary 11, DEFENSE pool, 555/10000 = 5.55%; `NpcDeadItemGenerator` HGS:48916-49006).
  Value from the shared 13-step curve, then `v = (v+1)/2`, min 1 (HGS:48948-48954), so v1-7. Equip: `m_iAddTransMana
  += v`, capped at 13 after each add (HGS:32836-32839; reset HGS:32430). Struck: only a PLAYER that SURVIVES a blow
  with `iDamage > 0` after every reduction gains MP, clamped at max:
  - physical (melee and arrow, by players and creatures; HGS:54279-54286): `MP += (int)(sum/100 * damage)`.
  - spell (`Effect_Damage_Spot` HGS:28401-28408, `_Type2` HGS:28887-28894, `_DamageMove` HGS:29336-29343):
    `MP += (int)(sum/100 * damage + 1)`, so a surviving spell hit gives at least 1 MP.
  - nothing else reads `m_iAddTransMana` (4 sites), so poison ticks and fields never convert.
  - Tooltip LAN:798 "Replace %d%% damage to mana"; prefix LAN:788 "Mana Converting ".
- **H.1.2 The three recovery secondaries** (`item_affixes.md` sect. 1.3): 4 HP recovery `m_iAddHP`, 5 SP recovery
  `m_iAddSP`, 6 MP recovery `m_iAddMP`, each `+= v*7` per worn piece, summed, no cap. MP tick (`TimeManaPointsUp`,
  HGS:17051-17077): `iTotal += (int)(AddMP/100.0 * iTotal)`, i.e. tick x (1 + sum/100). Armour-pool odds 10% / 15% / 10%
  of a secondary. Sell multiplier `dwMul2` = 4 for secondaries 2-7 (`ReqSellItemHandler`, HGS:31045+), so all three
  price with m = 4; primary 11 is not listed, `dwMul1` = 1.
- **H.1.3 Which items.** The 1999 DEFENSE tables hold body armour, helms, boots, shields and the cape (HGS:48581-48690).
  Ours, measured in 0201 + 0203: armour is `item_type` 2 at head (12 items), body (12), under_armor = hauberk (5), pants
  (5) and left_hand = shield (10); `boots` (item 37) and `shoes` (36) are `item_type` 5 clothing at feet; all six capes
  (18-20, 33-35) are clothing at back. `affix_item_class_of` (`src/shared/game/affix.h:126-154`) returns `none` for any
  type but weapon and armor, so **capes and boots are not affixable today**: "capes carry no affixes" holds already;
  boots need a class (H.3.2). (The old H.1.2 claimed a cape was class armor: wrong.)

## H.2 The attributes (proposed)

Our recovery multiplies the HB-0853 fractional tick (`regen_tick_points`, x (1 + recovery/100)), so 1999's
truncation is not reproduced and MP rounding is moot (ruling 5).

| attribute | id | kind | name (`affix.<internal_name>.name`) | classes | tint | versions | value per version | m (G.4) |
|---|---|---|---|---|---|---|---|---|
| `mana_converting` | 10 | prefix (1) | "Mana Converting" (1999's own) | 6 (armor, shield) | 0 | v1-7 | kind 43, v (%) | 1 |
| `health_recovery` | 11 | suffix (2) | "of Health Recovery" | 22 (armor, shield, boots) | 0 | v1-3 | kind 44, 7v (%) | 4 |
| `mana_recovery` | 12 | suffix (2) | "of Mana Recovery" | 22 | 0 | v1-3 | kind 45, 7v (%) | 4 |
| `stamina_recovery` | 13 | suffix (2) | "of Stamina Recovery" | 22 | 0 | v1-3 | kind 46, 7v (%) | 4 |

- **H.2.1 The cap is data.** Recovery exists only as v1-v3 (7 / 14 / 21%): no v4+ row, so no piece exceeds 21%. Boots
  stop at v1 through a per-affix class narrowing (H.3.3): v1 admits armor | shield | boots (22), v2 and v3 admit armor
  | shield (6). No code clamps the total: a full set (body, hauberk, legs, helm, shield at v3, boots at v1) gives +112%
  per pool, tick x2.12 (derived, as HB-0846). Armour covers body, hauberk, legs and helm because they are all class
  armor; no further split is needed.
- **H.2.2 Reuse or retire.** Our seed (0201 baseline: 9 attributes, affixes 1-104; 0202-0204 add none) has no recovery
  or converting attribute, and nothing to retire; all four are new. 1999 had HP and SP recovery (secondaries 4 and 5,
  H.1.2), so both are ports, not inventions. Mana Converting keeps classes 6 as HB-0846 states (boots not admitted,
  though 1999's boots could roll it: say so if boots should carry it too).
- **H.2.3 Prices** (G.4, `100 + round(2/3 * m * (100 + pct(v)))`, derived): mana_converting v1..7 = 173, 180, 187, 190,
  193, 200, 233; each recovery v1..3 = 393, 420, 447.
- **H.2.4 Ids** (after the newest, measured): `affix_attributes` 10-13 (0201 ends at 9); `affixes` 105-111
  `mana_converting_v1..v7`, 112-114 `health_recovery_v1..v3`, 115-117 `mana_recovery_v1..v3`, 118-120
  `stamina_recovery_v1..v3` (0201 ends at 104; id 6 is a retired gap, 0195, not reused); `item_effects` 227-233
  `affix_mana_converting_v1..v7`, 234-236 `affix_health_recovery_v1..v3`, 237-239 `affix_mana_recovery_v1..v3`, 240-242
  `affix_stamina_recovery_v1..v3` (0201 ends at 215, 0203 took 216-226). The ids H.7 frees (affixes 52-63, effects
  163-174) are NOT reused: carried copies may hold them until the null sweep, and a reused id would re-point them.

## H.3 Effect kinds and the boots class (`src/shared/game/item.h`, `affix.h`)

- **H.3.1 Kinds** (34-42 are the special items' since 0203; `item_effect_last` is `melee_reach_tiles` = 42,
  `item.h:362`):

| kind | name | trigger | acts on | value_min (= value_max) | load bound | description (`effect.<name>.description`) |
|---|---|---|---|---|---|---|
| 43 | `damage_to_mana` | on_equip (4) | armor, shield | % of a surviving blow's damage returned as MP | 1..100 | "Converts {value_min}% of damage taken into mana." |
| 44 | `health_recovery_percent` | on_equip (4) | armor, shield, boots | % added to each HP regen tick | 1..255 | "Health recovery +{value_min}%." |
| 45 | `mana_recovery_percent` | on_equip (4) | armor, shield, boots | % added to each MP regen tick | 1..255 | "Mana recovery +{value_min}%." |
| 46 | `stamina_recovery_percent` | on_equip (4) | armor, shield, boots | % added to each SP regen tick | 1..255 | "Stamina recovery +{value_min}%." |

  `item_effect_last` becomes 46; all four join `item_effect_key`, `affix_effect_kinds` and `affix_kind_classes`.
  `affix_trigger_of` already maps them to on_equip, so no new trigger. A type's own effect slot may name them too (the
  H.4.1 reader is shared). Stale comment to fix in the same change: `affix.h:52` "the model's affixes.effect_kind CHECK
  is built from this list" (no model CHECK reads it; `affix_catalog.cpp:173` is a load fault).
- **H.3.2 Boots class** (smallest change): `affix_item_class::boots = 16`, returned by `affix_item_class_of` for a
  single-stack item of `item_sub_type::boots` (31) whatever its `item_type` (today clothing); `shoes` (22) and every
  other clothing stay `none`. `affix_item_class_all` becomes 31. No existing attribute changes: none admits 16, so
  boots gain only what names it. `affix_tints` stays weapons only (boots untinted).
  `affix_kind_classes`: 43 -> armor | shield; 44-46 -> armor | shield | boots.
- **H.3.3 Per-affix class narrowing.** `affixes.item_classes` (new, nullable integer): NULL = the attribute's classes
  (every existing row); a value must be a non-empty subset of the attribute's (server load fault, cross-table).
  `attach_affix_attribute` (`affix_catalog.cpp:146`) copies the attribute's classes only when the affix's own is
  NULL; `affix_row_columns` reads the column. `affix_definition.item_classes` already exists and already drives
  `affix_admits_piece` (world `item_service_affixes.cpp:365`, login `accounts.cpp:414`), so /createitem, the copy load
  and the login check all honour it unchanged. Seeded: 112, 115, 118 NULL (= 22); 113, 114, 116, 117, 119, 120 = 6.
  Why not a second "boots" attribute per pool: three more attributes with duplicate name text, against G.10.

## H.4 Server

- **H.4.1 Profile.** `session_combat_profile` (`src/server/world_runtime.h:894`) gains `int damage_to_mana_pct = 0`
  and `std::array<int, 3> recovery_pct{}` (hp, mp, sp), summed in `apply_worn` (`world_runtime_combat.cpp:123`) over
  every worn, unbroken piece, shield and boots included. Stored uncapped; the converting cap is applied where read, so
  a live config reload needs no rebuild. The profile is rebuilt on equip, unequip and break as today.
- **H.4.2 Mana Converting** lands in `apply_health_delta(client_session&, ...)` (`world_runtime_combat.cpp:641`)
  after `victim.current_hp` is set and `killed` is known (`:738-741`), when `harmful && !killed` and delivery is
  `melee`, `arrow` or `spell` (never `field`, `status_tick`, `other`). damage = `hp_before - victim.current_hp`
  (what HP actually lost, after grace, invulnerability, god mode, untouchable, no-damage maps and the damage hooks).
  pct = `min(profile.damage_to_mana_pct, m_combat.damage_to_mana_cap_pct)`; gain = `damage * pct / 100` truncated,
  `+ 1` for `spell` (ruling 2); applied by `apply_pool_delta(victim, stat_pool::mp, gain)` (`:972`), which clamps and
  streams. Zero, refused and lethal blows convert nothing; creatures carry no gear.
- **H.4.3 The cap**: world config `combat.damage_to_mana_cap_pct` (integer, default 13, range 0..100, reload live,
  "The most of a blow's damage that worn Mana Converting gear can return as mana, whatever the pieces add up to.",
  unit "%"), registered beside `combat.weapon_poison_tick_ms` (`world_config.cpp:325`), read in `combat_config.cpp`
  (`:229` pattern) into `combat_config::damage_to_mana_cap_pct`, default added to tracked `bin/server/worldserver.json`.
- **H.4.4 Recovery** fills `recovery_percent_of` (`world_runtime_leveling.cpp:534`, the single entry point HB-0853
  left returning 0): returns `combat_profile_of(session).recovery_pct[pool]` for hp / mp / sp, 0 for any other pool.
  `combat_profile_of` takes a non-const session (it rebuilds a stale profile), so `recovery_percent_of` drops its
  `const` (declaration `world_runtime.h:2980`). `regen_pool` already passes it into `regen_tick_points` before the
  carry and before `hook_player_on_regen`, so scripts see the gear-adjusted base. HP's combat pause (HB-0852) is
  unaffected: no tick, no bonus.
- **H.4.5 Allied-NPC refill:** none exists (no Mana Collector in `src/` or the world seed, grep). Not ported.
- **H.4.6 Catalog** (`affix_catalog.cpp` `affix_effect_fault`): 43 `value_outside(1, percent_whole)`; 44-46
  `value_outside(1, uint8 max)`; the existing class check (`:183-188`) refuses a class outside `affix_kind_classes`.
  New fault: an affix's own `item_classes` that is 0 or not a subset of its attribute's.

## H.5 Wire and cache

- No message changes size or meaning. Kinds 43-46 fit `item_effect_cache_row`'s u8 kind; the new rows ride the
  `affixes`, `affix_attributes` and localization caches as rows. `affix_attribute_cache_row.item_classes` is a u8:
  22 and 31 fit. The per-affix narrowing does NOT go on the wire: the client never reads classes (grep: only
  `affix_item_class_of` for the tint, `item_art.cpp:67`). The converting cap never shows (1999's line shows the piece's
  own v), so `world_rules` is unchanged.
- The shared header moves `item_effect_last` and `affix_item_class_all`, so two model CHECKs move and the built
  `hb_schema.lib` hash changes: both servers rebuild together (`0x0105` / `0x0106` refuse a mixed pair).

## H.6 Client

- Tooltip: no code if the H.3.1 texts are kept: `effect_body` (`src/client/item_text.cpp:594`) resolves
  `effect.<item_effect_key>.description` and injects `{value_min}`; it needs only the shared `item_effect_key`
  cases. Names compose as today: "Mana Converting Chestplate", "Helmet of Mana Recovery", "Boots of Stamina Recovery".
- The client needs a rebuild for the shared header (`item_effect_key`, `affix_item_class_of` with boots). Self-test
  additions in `item_text_affix_self_test.cpp` (H.10). No `lang.json` key: names and descriptions are server content
  in `hb_world.localization`, delivered by cache.

## H.7 Agile: one affix (HB-0850)

- Keep affix 5 `agile_v1` (attribute 5, version 1, effect 103, kind 30, 12%); its internal name stays `agile_v1`
  (`affix_name_clash_fault` refuses an affix named as its attribute), and `--affix agile` already resolves to the
  lowest loaded version (`item_service_affixes.cpp:339-354`), i.e. affix 5.
- Delete affixes 52-63 (`agile_v2..v13`; their 12 store-1 entries go by CASCADE), then effect rows 163-174 (G.8 order).
  Carried copies holding 52-63 revert to the base item by `null_dead_affix_ids` (F.10).
- Price: `price_multiplier_pct` 320 -> **371** (ruling 3).
- Store odds: NOT rebalanced (ruling 4). Agile_v1's store-1 entry keeps 0.1286; store 1's overall affix rate falls
  0.9701 -> 0.9639 and Agile rolls less often (derived from the 0201 rows). HB-0850's done-when "stores roll Agile at
  the same overall rate" is superseded by the 2026-11-04 decision; the PM amends the ticket.

## H.8 Stores

- No store entries for the 20 new affixes (my choice under ruling 4): the user ruled that store rows are dev
  placeholders to be hand-authored later, and the only existing pattern (G.9 seeding every armour version into
  store 2) is the balance work that ruling drops. Measured: only items 2, 4 (store 1) and 51 (store 2) carry a store,
  no shield or boots does. So the new affixes come only from `/createitem --affix` until stores are authored; when
  they are, roll order is rarest-first per CLAUDE.md.
- Store 2 is untouched; store 1 changes only by H.7's cascade.

## H.9 SQL (sql agent; after the newest, `0204_reset_command.sql`)

- **Model** (`src/schema/models/world_model.cpp`):
  - `item_effects.kind` CHECK follows `item_effect_last` (`:592`, now 1..46); retire `BETWEEN 1 AND 42` with
    `retire_check` as the earlier widenings did (`:594-596` pattern).
  - `affix_attributes.item_classes` CHECK follows `affix_item_class_all` (`:44`, now 1..31); retire `BETWEEN 1 AND 15`.
  - `affixes.item_classes` (new): nullable integer, CHECK `item_classes BETWEEN 1 AND affix_item_class_all`, placed
    with the placement group (after `version`, columns-grouped-by-purpose). No key, no index.
- **0205_agile_one_affix.sql** (`-- release: 0.4.5-alpha`, data): delete affixes 52-63, then item_effects 163-174;
  `affixes` 5 `price_multiplier_pct` = 371. No store statement.
- **0206_mana_and_recovery_affixes.sql** (`-- release: 0.4.5-alpha`, data): `affix_attributes` 10-13 (H.2);
  `item_effects` 227-242 (kind, trigger 4, value_min = value_max, proc_chance 1.0000); `affixes` 105-120 (attribute,
  version, effect_id1, item_classes per H.3.3, price_flat 0, price_multiplier_pct H.2.3); localization `enUS`: the four
  `affix.<attribute>.name` rows and the four `effect.<kind>.description` rows (H.3.1). No store entries.
- Then a re-extracted baseline under the next number if the sql agent follows the 0200 -> 0201 practice. Ids above
  were measured free on 2026-11-04; re-measure if another migration lands first. The world server code requires
  0206 and the model change on the same boot (an affix seed naming kind 43+ fails the old CHECK; the old code would
  fault the rows).

## H.10 Self-tests to add

- Shared: `item_effect_key` non-empty for 43-46; `affix_item_class_of` gives boots for sub_type 31 (clothing and
  armor types) and none for shoes and a cape; `affix_item_class_all` = 31; `affix_tints(boots)` false.
- Catalog: 43 admitted on 2, 4, 6 and refused on boots / weapon; 44-46 admitted on boots; trigger other than on_equip
  refused; kind 43 value 0 and 101 refused; an affix narrowing to a class outside its attribute's (or 0) faults; NULL
  inherits. Agile: one version loads, `--affix agile` and `--affix 5` give affix 5, `--affix agile_v5` is unknown.
- Admission: `mana_recovery_v1` admits boots, `mana_recovery_v2` refuses boots and admits a helm and a shield;
  world and login (`accounts.cpp` path) agree.
- Profile: two worn pieces v7 + v7 sum 14 converting; a broken piece adds nothing; shield and boots pieces count;
  recovery sums per pool independently (an HP piece adds nothing to MP).
- Funnel: 100 melee at 10% gives +10 MP; 100 spell gives +11; 5 melee at 10% gives 0; pieces summing 14 convert at 13;
  cap reloaded to 5 converts at 5 with no re-equip; lethal, zero, god-mode, field and status-tick blows give 0; MP
  clamps at max.
- Regen: `recovery_percent_of` returns 21 for one v3 piece on its pool and 0 on the others; a fixed share with +112%
  gives exactly 2.12 x the points of 0% over N ticks (the carry keeps fractions); the regen hook's `base_amount` is
  the adjusted one.
- Prices: mana_converting_v1 173, health_recovery_v3 447, agile_v1 371.
- Client (`item_text_affix_self_test.cpp`): the four tooltip lines with their values; prefix and suffix names on an
  armour piece and on boots.

## H.11 New magic values (for the wiki, `hba-documentation`)

- `item_effects.kind` (defined in `src/shared/game/item.h`): 43 `damage_to_mana` (on_equip; % of a surviving blow's HP
  loss returned as MP; melee, arrow, spell; spell +1; summed across pieces, capped by world config), 44
  `health_recovery_percent`, 45 `mana_recovery_percent`, 46 `stamina_recovery_percent` (on_equip; % added to each
  regen tick of that pool, summed, uncapped in code).
- `affix_item_class` bit 16 `boots` (an item of sub_type 31); `affix_item_class_all` 31 (`src/shared/game/affix.h`).
- `affixes.item_classes`: NULL = the attribute's classes; else a subset of them (per-version slot limit).
- `affix_attributes.id` 10 `mana_converting` (prefix, classes 6, tint 0), 11 `health_recovery`, 12 `mana_recovery`,
  13 `stamina_recovery` (suffix, classes 22, tint 0).
- World config `combat.damage_to_mana_cap_pct` (default 13, 0..100, live).

## H.12 Open questions (for the user, through the PM)

1. Mana Converting on boots: HB-0846 says armor and shield (classes 6), but 1999 boots could roll it. Keep 6
   (proposed) or add boots (22)? Non-blocking: either is one data value.
