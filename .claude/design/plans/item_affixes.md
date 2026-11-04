# Item affixes (prefix / suffix) - plan, no code written

Status: DESIGN 2026-11-03, no code or migrations; every user question answered the same day (sect. 3). Ticket: to
be filed (sect. 14). User request 2026-11-03: "the original game had a specific prefix and suffix system - lets
analyze that into a ticket and see if we can work on modernizing it and making it configurable with data points".
User direction folded in the same day: affix STORES on the item type, `/createitem --store [id]` / `--affix <id>`
(mutually exclusive), one name key and one description key per affix, the affix's kind decides front or back.

Contents: 1 what 1999 did - 2 what we have - 3 decisions - 4 the model - 5 rolling - 6 per-instance storage -
7 effects - 8 names - 9 tint - 10 tooltip - 11 /createitem - 12 price, tooling, wire, cache, wiki - 13 remaining
questions - 14 ticket

Source caveat: `working/reference/original/` is the community v2.x-era tree (comments cite v1.42, v2.03, v2.04,
v2.16 and a "Centuu" fix), not the literal 1999 build. Citations are FUNCTION names with dated line hints
(documentation_standards sect. 9); HGServer = `HGServer/Game.cpp`, Client = `Client/Game.cpp`, strings =
`Client/LAN_ENG.H` (GET_ITEM_NAME3..35).

## 1. What 1999 did

### 1.1 Encoding

One per-INSTANCE `DWORD m_dwAttribute` on `CItem`, saved with the character and copied on every move:

| bits | meaning |
|---|---|
| `0xF0000000` >> 28 | upgrade level, shown as "+N" after the name (not an affix) |
| `0x00F00000` >> 20 | PRIMARY type (1-12) |
| `0x000F0000` >> 16 | primary value, 1-13 |
| `0x0000F000` >> 12 | SECONDARY type (1-12) |
| `0x00000F00` >> 8 | secondary value, 1-13 |
| `0x00000001` | custom-made (crafted) flag |

Only the primary has a NAME, always a PREFIX (Client `GetItemName`: `strcat(prefix, name)`). The secondary adds a
third tooltip line only. 1999 had no suffixes and at most one named affix. The primary also set the dropped item's
tint (`m_cItemColor`, HGServer `NpcDeadItemGenerator`).

### 1.2 Primary types (12 codes, 11 functional)

Value v is 1-13. "Weapon" = `DEF_ITEMEFFECTTYPE_ATTACK`, "staff" = `ATTACK_MANASAVE`, "armor" = `DEFENSE` items.

| # | prefix | rolls on | tooltip (v = value) | what it did (HGServer) |
|---|---|---|---|---|
| 1 | Critical | weapon 15% | "Critical Hit Damage+v" | +v flat damage on a critical swing only (`iCalculateAttackEffect`, `m_iSpecialWeaponEffectType` case 1, `iAttackMode >= 20` and a strike held). v floored at 5 |
| 2 | Poisoning | weapon 16% | "Poison Damage+v*5" | each hit poisons an unpoisoned, un-resisting target at poison level v*5 (20-65; floor v=4). Tick: 1d(level) HP every 12 s (`PoisonEffect`, `DEF_POISONTIME` 12000), never below 1 HP. No duration: each tick the victim rolls (poison-resist mastery - 10 + gear PR)% (min 10) to shake it |
| 3 | Righteous | weapon 20% | (no line) | vs a PLAYER with negative reputation: + min(10, abs(rating)/10) damage (SA 62) |
| 4 | (Cursed) | never | none | named in a comment only; no string, no effect, never rolled |
| 5 | Agile | weapon 20% | "Attack Speed -1" | the weapon's speed step - 1, floor 0 (`_AdjustRareItemValue`); v unused except price |
| 6 | Light | weapon 3%, armor 30% | "v*4% light" | item weight - v*4% (`_AdjustRareItemValue`); floor v=4, so 16-52% |
| 7 | Sharp | weapon 16% | "Damage added" | weapon damage dice range +1 (`CalcTotalItemEffect`); v unused except price |
| 8 | Strong | weapon 7%, armor 60% | "Endurance +v*7%" | max durability + v*7% (floor v=2); the upgrade handler refuses a Strong item (`RequestItemUpgradeHandler`, ITEMUPGRADEFAIL 2) |
| 9 | Ancient | weapon 3% | "Extra Damage added" | damage dice range +2 and max durability + v*7%; the weapon upgrade path refuses it |
| 10 | Special | staff 100% | "Magic Casting Probability+v*3%" | + v*3 to spell success chance (HGServer `PlayerMagicHandler`; mirrored in Client `DrawDialogBox_Magic`) |
| 11 | Mana Converting | armor 5.5% | "Replace v% damage to mana" | v% of damage taken returns as MP (sum capped 13); armor v = (v+1)/2 |
| 12 | Critical | armor 4.5% | "Crit Increase Chance v%" | when HIT: v% chance to gain +1 critical strike, up to the level/10 cap (sum capped 20); armor v = (v+1)/2 |

**"Critical" was two different affixes with one name**: #1 (weapon: more damage on a critical) and #12 (armor:
being hit may refill a critical strike). Neither raised the critical-strike MAXIMUM. **"Light" was weight only**
(16-52% off the item's weight); our items carry no weight column, so the 1999 meaning has nothing to act on.
**"Agile" was 1999's attack-speed affix** (one speed step faster). Our design retires Light and keeps Agile as
attack speed (sect. 3 D3).

### 1.3 Secondary types (12, no name, a tooltip line only)

| # | tooltip | stat (CalcTotalItemEffect) | weapon pool | armor pool |
|---|---|---|---|---|
| 1 | Poison Resistance +v*7% | m_iAddPR | - | 30% (floor 3) |
| 2 | Hitting Probability +v*7 | m_iAddAR | 50% (floor 3) | - |
| 3 | Defense Ratio +v*7 | m_iAddDR | - | 10% (floor 3) |
| 4 | HP recovery +v*7% | m_iAddHP | - | 10% |
| 5 | SP recovery +v*7% | m_iAddSP | - | 15% |
| 6 | MP recovery +v*7% | m_iAddMP | - | 10% |
| 7 | Magic Resistance +v*7% | m_iAddMR | - | 19% (floor 3) |
| 8 | Physical Absorption +v*3% | that piece's slot absorption | - | 4% (floor 3) |
| 9 | Magic Absorption +v*3% | m_iAddAbsMD, cap 80 | - | 2% (floor 3) |
| 10 | Consecutive Attack Damage +v | m_iAddCD, combo hits 2+ | 35% (v cap 7) | - |
| 11 | Experience +v*10% | m_iAddExp | 5% (v fixed 2) | - |
| 12 | Gold +v*10% | m_iAddGold on gold drops | 10% (v fixed 5) | - |

Count: **24 type codes (12 primary + 12 secondary, 0 = none), 23 that do something** (primary 4 Cursed is dead;
every secondary is live). 11 named primaries, 10 distinct prefix strings (Critical twice); secondaries have no name.

### 1.4 How it was rolled

Drops only (`NpcDeadItemGenerator`). Of all kills, ~1.4% reach the "valuable" branch; the creature's `iGenLevel`
(1-10 by type) picks the base item. Then: the primary type by the per-class table above (weights out of 10000), the
value by a 13-step curve out of 30000 (34%, 22%, 15%, 10%, 6.4%, 4.2%, 2.8%, 1.85%, 1.2%, 0.8%, 0.5%, 0.3%, 0.1%),
per-type floors/caps as listed, value capped at 7 for `iGenLevel <= 2`. A secondary followed at 40%
(`iDice(1,10000) >= 6000`) from the class's secondary pool. `_AdjustRareItemValue` then baked weight / speed /
durability into the instance (and again on every load). Crafting (`BuildItemHandler`) only set the custom-made bit
and stamped the recipe's fixed `m_wAttribute`. Upgrades raised the "+N" nibble, never an affix. Sell price
multiplied by type and value (`ReqSellItemHandler`).

## 2. What we have

- **Effects are per item TYPE only.** `hb_world items.effect_id1..4` name `item_effects` rows (kind 1-26, trigger
  1-5, `value_min` / `value_max`, named columns `spell_id`, `pet_id`, `status_effect_id`, ...; `item.h`
  `effect_named_values`). Every copy of an item has the same effects and values.
- **Per-instance state exists but holds no effects.** `hb_player player_items` carries `color_id`, `usage_count`,
  `current_durability`, `is_soulbound`; `hb_gamedata ground_items` carries a copy of the same (a dropped item gets a
  NEW `ground_instance_id`; the player guid does not survive a drop), and `buyback_history` keeps sold copies. The
  wire row `net::inventory_item` is a fixed-size row (guid, item_id, quantity, durability, color_id, ...). **So a
  rolled affix is not possible today**: there is no column, table or wire field to hold it.
- **Worn effects resolve in one loop**: `world_runtime_combat.cpp`, the session combat profile builder iterates each
  worn `def->effect_ids` and reads `effect->value_min` (kinds 15-22, HB-0770). Mana save is summed by
  `shared/game/caster_gear.h` on both sides (the client from cache rows, `item_text.cpp mana_save_pct`).
- **Critical strikes** (HB-0424, HB-0774): `world_runtime::critical_strike_cap(level)` = level / 10 (or a config
  override); `regen_critical_strikes` clamps the pool to the cap EVERY regen tick and adds one per
  `critical_strike_regen_seconds` (60 s); spent on an accepted critical; mastery-gated at 100%.
- **Poison** is a status (`status_effects`, `active_status.magnitude`); a tick rolls `[status_tick_roll_min,
  magnitude]` floored at `damage_floor_hp` (`world_runtime_statuses.cpp`). The tick minimum is per STATUS ROW, not
  per application.
- **Swing speed**: one global `combat.attack_swing_ms`, stretched by `swing_slow_pct_of` (weapon vs STR, HB-0775) and
  slowing statuses (`player_swing_seconds`, `player_swing_floor_seconds`).
- **Text**: item and effect text live in `hb_world localization` keyed `<identifier>.<entity>.<field>`
  (`shared/game/localization.h`); `item.<internal_name>.name`, `effect.<kind_key>.description`. They reach the
  client in cache slices (loc_item etc.), never `lang.json`. Effect templates use NAMED placeholders
  (`{value_min}`, `{value_max}`, `{spell}`), injected bold by `item_text.cpp effect_markup`, wrapped in
  `item.tooltip.effect` (`{name}` + trigger label). Named, so a translator can reorder (`spell_text.h`).
- **Granting**: `/createitem <item> [amount] [--player] [--force]` (`cmd_create_item`, HB-0593) calls
  `world_runtime::give_item`, which tops up stacks. `drop_tables` / `drop_table_entries` exist (HB-0659, rocks and
  trees); creatures still drop nothing (HB-0132). Magic failure is unbuilt (HB-0261), so 1999 "Special" has nothing
  to raise.

## 3. Decisions (user, 2026-11-03)

| # | topic | ruling | status |
|---|---|---|---|
| D1 | Poisoning | renamed **Poisonous** ("Yes") | settled |
| D2 | the name Critical | **Critical keeps its name** and is the user's design (+N critical-strike capacity, weapon). 1999's weapon Critical (+damage on a critical hit) is **not carried over** unless the user asks later | settled |
| D3 | Light / Agile | **Light retires**; **Agile is the attack-speed affix** (+N% attack speed, weapon only). "Swinging doesn't cost Stamina", so no stamina option exists | settled |
| D4 | store rolls | "An Item should only have one roll of an affix store. Which means single roll is either none or something": **one roll per item**, at drop or creation, yielding no affix or exactly one. Entry chances are authored as fractions (1.0 = 100%, 0.5 = 50%, 0.0 = 0%), stored `DECIMAL(5,4)`. **Rarest first, first success wins** (user, later 2026-11-03): entries roll independently in ascending chance (ties by affix id); the first success is the affix and the rest do not roll; all failing = no affix. No sum limit. `/createitem --store` makes that same roll; `--affix` skips it; neither = no roll | settled |
| D5 | slots | **an item carries ONE affix** (one prefix OR one suffix, never both, never two) | settled |
| D7 | item classes | "At this time, weapons should have an affix and armor should have one (shield included)": weapons, armor and shields only | settled |
| D8 | stacking | "It should not be possible to have two critical or two attack speed items equipped because both affixes are weapon based": **weapon-only affixes are limited by the weapon slot** (one weapon worn), so they never stack. Armor and shield affixes may coexist across pieces; caps where needed are a follow-up (sect. 7.3) | settled |
| D9 | tooltip | ~~shows the possible range~~ **shows the affix's exact values** (D14) | superseded 2026-11-03 |
| D10 | rebalancing | **existing items follow later rebalancing**: a copy stores only `affix_id`, so editing the affix moves every copy (D14) | settled; mechanism changed 2026-11-03 |
| D15 | affix effects | **an affix points at its own dedicated `item_effects` row** (never shared with an item type); `item_effects.proc_chance` (0.0-1.0) carries Poisonous's chance; the tooltip line is the effect's own description, the affix keeps only its name key (user, 2026-11-03; contracts F.9) | settled |
| D14 | fixed affixes | **values live on the affix; a stronger or weaker variant is a new affix; no tiers, no per-copy rolls** (user, 2026-11-03: "we are wanting fixed affixes - if we want another affix of the same but with higher or lower values, it would be a new affix"; "makes affix storage a simple affix lookup instead of a custom value"; "Also allows for dynamic thresholds instead of a fixed by tier or level": each strength is its own store entry with its own chance, so which strengths a source can give is authored per store, not fixed by a tier or level band). Sect. 6 and every tier/position clause are void; contracts sect. F | settled |
| D11 | price | **affixes raise sell and repair prices**: each affix has a flat value or a value multiplier | settled |
| D12 | effectiveness | "Yes, an affix can increase the effectiveness of an item": an affix may scale the base item's own stats (damage, defense, durability), so per-copy max durability (Strong) is valid | settled |
| D13 | tint | **affixes tint the item, as the original did** | settled; mechanism sect. 9 |
| D16 | 1999 fidelity | "match 1999 as close as possible except where we have explicitly stated a reauthoring"; "create every possible version as specific affix entries with authored possible values from 1999"; Ancient may carry two effects; Mana Save removed (not a 1999 attribute); Critical N = v - 4; Agile 12%; poison on "Players and creatures"; Absorption per hit location as 1999; chances rounded, "We will author our own chances later"; stores "rarest by value multiplier first. Fallback to nothing" (user, 2026-11-03) | settled; contracts sect. G |

## 4. The model (hb_world, all integer ids)

### 4.1 `affixes` - the catalog

One row = one affix = exactly ONE effect (one kind, one trigger, its named references, up to four values), one name
key, one description key, one optional tint, one price rule. A 1999 two-effect affix (Ancient: damage + durability)
keeps one effect; with one affix per item (D5) that keeps name, template, roll and tint one-to-one.

| column | meaning |
|---|---|
| `id` | key, >= 1 |
| `internal_name` | lowercase snake_case, unique; the localization entity (`affix.<internal_name>.name` / `.description`) |
| `affix_kind` | 1 prefix, 2 suffix (new enum `game::affix_kind`): where the name goes |
| `effect_kind` | a `game::item_effect` (existing or new, sect. 7) |
| `trigger_type` | a `game::effect_trigger` |
| `spell_id`, `status_effect_id` | named references, NULL when unused (as `item_effects`) |
| `item_classes` | bit set of the classes it may sit on: 1 weapon, 2 armor, 4 shield (D7); CHECK `BETWEEN 1 AND 7` |
| `color_id` | the copy's tint, an `appearance_colors` id of usage `item`; 0 = no tint of its own (D13, sect. 9) |
| `price_flat` | added to the item's value (D11); >= 0, default 0 |
| `price_multiplier_pct` | multiplies the item's value (D11); >= 100, default 100 = x1 |

`exclusive_group` and `name_order` from the first draft are gone: with one affix per item nothing can clash and
nothing needs ordering.

### 4.2 `affix_tiers` - the value bands

At least one tier per affix. A tier is a weight and four `[low, high]` bands; `low = high` is a fixed value; an
unused value is 0/0. Tiers reproduce the 1999 13-step curve where wanted, or one tier gives a flat uniform band.

| column | meaning |
|---|---|
| `affix_id`, `tier` | key (tier 1..n) |
| `weight` | >= 1, relative pick chance among this affix's tiers |
| `value1_low` .. `value4_high` | the bands; CHECK `low <= high` per value |

What each value means is the effect kind's contract (sect. 7), stated once in `item.h` beside the kind.

### 4.3 `affix_stores` and `affix_store_entries`

User: "Items would get a affix_store_id which is a list of affixes, and chances for it to roll on drop".

- `affix_stores`: `id`, `internal_name`. (No slot caps: one affix, D5.)
- `affix_store_entries`: `store_id`, `affix_id` (key pair), `roll_chance` as a fraction (user: 1.0 = 100%, 0.5 =
  50%, 0.0 = 0%).
  - **Type `DECIMAL(5,4)`, not FLOAT**: exact to 1/10000 (0.0001 = 0.01%, the 1999 resolution), no binary rounding
    drift, so the stored number is the authored number and the roll compares against it exactly (sect. 5).
  - Row CHECK `roll_chance BETWEEN 0 AND 1` (0 is allowed: an entry parked at 0% stays authored but never rolls).
  - **No sum limit** (D4): entries roll one after another (sect. 5), so chances need not add up to anything; three
    entries of 0.5 are valid. Only the per-entry CHECK applies.
  - **Building it (checked 2026-11-03)**: Schemata already has the type (`ColumnType::decimal` with
    `Column::precision` / `scale`, `external/schemata/include/schemata/core/types.h`), but our own wrapper
    `src/schema/models/models.h table_builder` exposes only `integer`, `real` and `text`, and no table uses a
    DECIMAL yet. The sql change adds a `table_builder::decimal(name, precision, scale)` beside `real`; that is our
    code, not a Schemata gap. `real` is not substituted.
  - Reading it: Schemata's row reader hands a DECIMAL back as a double or its text (`query/rows.h`, `read_column`).
    Four decimal places round-trip a double exactly (`max_exact_decimal_digits` 15), so the server and the Forge
    convert once at load to an integer of ten-thousandths (0.2500 -> 2500, rounded to nearest); each entry's roll is
    an integer in 1..10000 compared with that integer. No float compare is ever made.
- `items.affix_store_id`: nullable reference; NULL = this item never rolls an affix. The store is the allow list for
  rolls; `/createitem --affix` may place any affix whose `item_classes` admits the item (sect. 10).

Boot validation (server faults, as `unresolved_effects`):
- an item with a store that is not a weapon, armor piece or shield (D7; this also excludes every stackable item);
- a store entry whose affix's `item_classes` does not admit an item that references the store;
- an affix whose trigger cannot fire on its classes (an `on_attack` affix admitting armor);
- an affix `color_id` that is not an `appearance_colors` usage-item row (as the server already refuses a bad
  `items.color_id`).

## 5. Rolling

`roll_affix(store, rng)`, pure, self-tested, in the server item service:

1. ONE roll pass per item (D4), **rarest first, first success wins**:
   - Order the entries by `roll_chance` ascending; equal chances below 1.0 order by the affix's value multiplier,
     highest first (rare first, user 2026-11-03), then affix id (a fixed order, so the same store always rolls the
     same way).
   - Entries at 1.0 form one pool rolled last: it always succeeds and picks ONE member uniformly at random, so each
     of n entries at 1.0 has 1/n (user, 2026-11-03: only the 1.0 pool is split; mid-value ties stay independent).
   - Walk them: each entry draws its own r in 1..10000 and succeeds when r <= its chance in ten-thousandths
     (0.2500 -> 2500, converted exactly at load). The first success is the item's affix; the entries after it do
     not roll.
   - Every entry failing = no affix, a normal outcome. At most one affix, always (D5).
   - Effective chance of entry k = its chance x the product of (1 - chance) over every rarer entry; no affix = the
     product of (1 - chance) over all entries. Example: Ancient 0.01, Sharp 0.10, Poisonous 0.30 gives 1.00%,
     9.90% and 26.73%, none 62.37%. An entry at 1.0 rolls last (ascending order) and always succeeds, so the item can never come out without an
     affix: none is 0%. That is a valid way to author a guaranteed affix (user, 2026-11-03: "if the last affix is 1.0,
     that means it can never be normal"). Several entries at 1.0 share that guaranteed outcome evenly (the pool above).
2. The affix: pick a tier by weight, then a roll POSITION per value (sect. 6), never a baked number.
3. The item is never rolled again: the roll happens once, when the copy is dropped or created.

The same function serves every hook:

| hook | when | status |
|---|---|---|
| `/createitem --store [id]` | GM grant | first consumer (sect. 10); no `--store` = no roll |
| creature drop | the future drop system (HB-0132) | waits for it; the drop system decides IF the store rolls |
| `drop_tables` grant | a gathering yield (HB-0659) | free once the hook exists; only weapons/armor/shields qualify (D7) |
| craft / recipe output | profession recipes | optional per recipe (`recipes.rolls_affix` flag), later |
| reroll / upgrade | none planned | 1999 never re-rolled |

## 6. Per-instance storage: tier and roll position (D10)

A copy stores WHICH affix, WHICH tier and WHERE in each band it rolled; the numbers are computed from the current
tier bands every time they are needed. A later rebalance moves every existing copy (D10).

- Roll position: an integer 0-10000 per value (basis points of the band). The value is
  `low + round(position x (high - low) / 10000)` against the CURRENT tier row; a fixed band (`low = high`) ignores it.
- A tier deleted later: the copy reads the affix's highest remaining tier (boot logs each copy so moved). An affix
  is never deleted while owned (NO ACTION reference); it is retired by taking it out of every store.
- `/createitem` explicit values (sect. 10) are converted once to the lowest tier whose bands hold them plus the
  matching positions, so they too follow a rebalance.

One affix per item (D5) makes inline columns the simple choice: no join, no slot key. On each carrier:

| table (db) | new columns |
|---|---|
| `player_items` (hb_player) | `affix_id` NULL, `affix_tier` NULL, `affix_position1`..`4` NULL |
| `ground_items` (hb_gamedata) | the same |
| `buyback_history` (hb_gamedata) | the same, so a bought-back item is the item sold |

Table CHECK: all six NULL together or all set. `affix_id` references `hb_world affixes` cross-schema, NO ACTION (as
`item_id`). Mail attachments are `player_items` rows and trade moves rows, so both need nothing extra.

In C++: `game::item_affix_roll { affix_id, tier, std::array<int, 4> positions }`, optional on every instance struct,
copied by every transfer path (drop, pickup, sell, buyback, mail, trade). Affixed items never stack (D7 classes do
not stack); `give_item` makes one row per copy when `amount > 1`.

## 7. Effects: how an affix acts

The server resolves an instance's effects as `type effects (items.effect_id1..4) + the affix effect`. One resolved
shape, `resolved_effect { kind, trigger, named, values[4] }`, built from an `item_effects` row (values = value_min,
value_max, 0, 0) or from the affix (values = tier bands at the stored positions). Every reader moves to it: the
combat profile loop (today `effect->value_min`), `caster_gear` (mana save), the `on_attack` path, the critical cap,
the swing time, the max durability. The client mirrors it for the tooltip and its own predictions.

Scaling the base item (D12): kinds that act on the ITEM's own stats - `weapon_damage_bonus` / a new
`weapon_damage_percent` on its damage, the existing `defense_percent_bonus` (18) on its defense, a new
`durability_percent` on its max durability - apply to that copy only. Per-copy max durability already rides
`inventory_item.max_durability`.

### 7.1 Per affix: 1999 behaviour -> our proposal

Names are placeholders except Poisonous (D1). "new" = a new `item_effect` kind, appended at 27+ (the CHECK widens
with a `retire_check`, item.h `item_effect_last`). Classes per D7.

| 1999 | 1999 behaviour | ours: name, kind | classes | trigger | values | notes |
|---|---|---|---|---|---|---|
| P7 Sharp | dice range +1 | Sharp (prefix), new `weapon_damage_bonus` | weapon | on_equip | v1 = flat damage added to min and max | user: "increased damage by N" |
| P9 Ancient | dice range +2, durability | Ancient (prefix), `weapon_damage_bonus` or new `weapon_damage_percent` | weapon | on_equip | v1 (higher band than Sharp) | one affix per item, so Sharp and Ancient can never meet |
| P6 Light | weight -16..52% | **retired** (D3) | - | - | - | our items carry no weight; attack speed went to Agile |
| P2 Poisoning | poison level v*5, 1d(level)/12 s until resisted | **Poisonous** (prefix, D1), new `poison_on_hit` | weapon | on_attack | v1 chance %, v2 seconds, v3 tick dmg min, v4 tick dmg max | sect. 7.4 |
| P1 Critical (weapon) | +v damage on a critical | **not carried over** (D2) | - | - | - | the name Critical went to strike capacity; existing `critical_damage_bonus` (20) could carry it if ever wanted |
| P12 Critical (armor) | hit -> v% chance +1 strike | Critical (prefix), new `critical_strike_capacity` | weapon only (D8) | on_equip | v1 = +N max strikes | the user's design; sect. 7.2 |
| P10 Special (staff) | +v*3% cast success | of Mana Save (suffix), existing `mana_save` (4) | weapon (staves) | on_cast | v1 = % less mana | magic failure is unbuilt (HB-0261) |
| P11 Mana Converting | v% damage taken -> MP | Mana Converting (prefix), new `damage_to_mana` | armor, shield | new trigger `on_struck`, or on_equip read at damage | v1 = % | cap as a world config (1999: 13) |
| P8 Strong | +v*7% max durability | Strong (prefix), new `durability_percent` | weapon, armor, shield | on_equip | v1 = % | D12 makes per-copy max durability valid |
| P5 Agile | speed step -1 | **Agile** (prefix, D3), new `attack_speed_percent` | weapon only (D8) | on_equip | v1 = +N% attack speed | sect. 7.3 |
| P3 Righteous | + dmg vs negative-rep players | Righteous, new `damage_vs_criminals` | weapon | on_equip | v1 = flat | needs the criminal / PK rule final; later |
| S2 Hitting Prob. | +v*7 hit | suffix "of Accuracy", `hit_ratio_bonus` (15) | weapon, armor | on_equip | v1 | no new code beyond sect. 7 |
| S3 Defense Ratio | +v*7 | suffix "of Evasion", `dodge_bonus` (16) | armor | on_equip | v1 | dodge is ignored on a shield (HB-0770) |
| S8 Physical Abs. | +v*3% | suffix "of Absorption", `physical_absorb` (19) | armor, shield | on_equip | v1 | under the shared absorb cap |
| S1 / S7 / S9 resistances, S4-S6 regen, S10 combo, S11 exp, S12 gold | as 1.3 | later suffixes, each a new kind when its system exists | - | - | - | magic resist/absorb wait for the magic pass; gold waits for HB-0132 |

### 7.2 Critical: max + N without an exploit

User: "increase available critical strikes by N. Drops back to maximum without it equipped, when it equips it
regens up to your max + N. To make sure it's not exploitable."

- `critical_strike_cap(session)` = `level / 10` (or the override) + the worn weapon's `critical_strike_capacity` v1.
  Critical is weapon-only and one weapon is worn (D8), so there is never a second N to add. The cap takes the
  session, not the level, and reads the resolved worn effects.
- **Equip grants nothing.** The pool keeps its count; `regen_critical_strikes` already adds one per 60 s up to the
  cap, so the extra N refill at the normal rate. Equip must NOT reset `next_critical_strike_seconds` (that would hand
  an instant +1 on every swap).
- **Unequip clamps at once.** `regen_critical_strikes` clamps every tick today; the equip-change path also calls the
  clamp and `send_player_vitals`, so no swing can spend above the new cap in the gap.
- Swap-farming: wielding A (+2), filling, swapping to B (+2) keeps the count (same cap), never adds; swapping to a
  plain weapon clamps.
- A rebalance (D10) that lowers N clamps on the next tick like an unequip.
- Login: the persisted `critical_strikes` is clamped only AFTER the worn profile is built, or a relog loses the
  extra strikes.
- `critical_strikes_unlimited` mode: the pool equals the cap, as today. HB-0774's mastery gate is unchanged.
- Self-tests: equip -> count unchanged; regen to max + N; unequip -> clamp; swap A->B -> no gain; relog -> kept.

### 7.3 Agile: attack speed (D3), and what may stack (D8)

Light retires (D3); Agile carries attack speed, as 1999's Agile did. `attack_speed_percent` v1 shortens the swing:
`player_swing_seconds` x (1 - v1 / 100), with the tier bands as the only limit (one weapon, one Agile, D8); a world
config floor on the swing (`combat.attack_swing_floor_ms`) keeps a rebalanced band from reaching zero. It applies
before the STR slow (HB-0775) and the status stretch and feeds `player_swing_floor_seconds` and the impact delay.
The effective swing ms must be streamed (to the wearer for input timing, to observers for animation), as creatures
stream `attack_delay_ms`.

**Stacking.** Weapon-only affixes (Agile, Critical, Sharp, Ancient, Poisonous, Righteous, Mana Save) are
limited by the weapon slot: one weapon is worn, so at most one of them is active. Armor and shield affixes may
coexist across pieces (a helm, a chest and a shield each with one). Follow-up, caps to settle when each is built:
`physical_absorb` already sits under the shared absorb cap; `damage_to_mana` needs a sum cap (1999: 13%);
`dodge_bonus` and `hit_ratio_bonus` add points and the hit chance is already clamped 15-99%, so no cap is proposed;
`durability_percent` acts on its own piece only, so it cannot stack.

### 7.4 Poisonous: chance, duration, damage range

`poison_on_hit` names a status (`status_effect_id`, the poison row). On each landed melee hit: roll v1 %; if the
target does not resist, apply the status for v2 seconds with tick damage `[v3, v4]`. One status change:
`active_status` gains `magnitude_min` (default the row's `status_tick_roll_min`, so every existing poison is
unchanged), and the tick rolls `[magnitude_min, magnitude]`. Reapply follows the status row's `reapply_policy`
(1999: never re-poison a poisoned target). v3 > v4 after a rebalance is refused at boot (the tier CHECK holds each
band, a load-time fault holds v3's band below v4's).

## 8. Names

User: "Each affix would require a prefix or suffix localization string which gets appended the end or inserted at the
front."

- Text: `affix.<internal_name>.name` in `hb_world localization`, a new namespace `ns_affix` in
  `shared/game/localization.h`, delivered in a new `loc_affix` cache slice. Server content, never `lang.json`.
- One affix (D5), so one of two shapes. A prefix's text is the word ("Poisonous"); a suffix's text carries its own
  connective ("of Mana Save").
- The joining patterns are CLIENT UI text in `lang.json`, so a locale may reorder: `item.name.with_prefix` =
  `{affix} {name}`, `item.name.with_suffix` = `{name} {affix}`. Results: "Poisonous Long Sword", "Wand of Mana Save".
- The upgrade "+N" (if it comes back) stays after the whole name. A missing affix string shows the RAW internal
  name, as items do.

## 9. Tint (D13)

The original tinted a rare item by its primary affix (`NpcDeadItemGenerator` set `m_cItemColor` per type). Ours:

- **Authored on the affix row**: `affixes.color_id`, an `appearance_colors` id of usage `item`, 0 = none. It is a
  palette row like every other item tint, so it follows that row's own `blend_mode`: the 1999 signed Add/Subtract
  offsets (blend_mode 0) or the luminance tint (blend_mode 1) (HB-0569). No new blend rule.
- **The 1999 colours** (user, 2026-11-03: "Ancient is supposed to be purple"): the seeded affixes use the 1999 weapon
  colours, copied as usage-item ids 38-47 (= 1999 weapon colours 1-10, world 0193), mapped by the 1999 attribute
  table (HGServer/Game.cpp:41963-41978): Critical and Mana Save 5, Poisonous 4, Agile 1, Sharp 6, Strong 3, Ancient 8
  (purple). Accuracy, Evasion and Absorption had no colour: 0.
- **Weapons only** (user, 2026-11-03, "Weapons only", as in 1999): the affix tint applies to a melee or ranged weapon;
  armour and shields keep their type colour whatever affix they carry (shared `affix_color_of` takes the copy's class).
- **Precedence, one colour wins** (the client draws one `item_color` per piece, `item_art.cpp color_of_piece`; colours
  never blend): **dye** (`player_items.color_id`, a player's choice) > **affix** (`affixes.color_id`) > **type**
  (`items.color_id`) > untinted art. A dyed affixed sword shows the dye; washing the dye out (color_id 0) shows the
  affix tint again, never the type's.
- **Resolved on the server**: the wire already carries "this copy's colour" (`inventory_item.color_id`, the worn
  appearance colour, ground items); the server sends the effective id by the precedence above, so the art path is
  unchanged and other players see the tint too. The client still knows the affix (sect. 11 wire block) for name and
  tooltip.
- **Art**: a tint only reads on art that takes one (the tint masks; "masked art replaces colour variants", user rule
  2026-11-02). An affix tint on an item without masked art is drawn as the art path draws any tint today; the Forge
  flags affix stores on items whose art has no mask. `is_dyable` is unchanged: it gates the player's dye only.
- Wiki: `affixes.color_id` 0 = none; the precedence order.

## 10. Tooltip (D9)

User: each affix "carries a localization key for its description or effect string", a template taking the rolled
values, "Poisons the target for {} seconds, dealing {}-{} damage".

- Key: `affix.<internal_name>.description`, in `loc_affix` beside the name.
- **Placeholders are named, not `{}`**: `{value1}`..`{value4}`, plus the kind's named references already in use
  (`{spell}`, `{status}`). Positional `{}` cannot be reordered by a translator (project rule, `spell_text.h`). The
  example becomes "Poisons the target for {value2} seconds, dealing {value3}-{value4} damage ({value1}% chance)".
- **The possible range is shown** (D9): each injected value reads `rolled (low-high)`, the low and high of the
  affix's whole range across all tiers, through a `lang.json` key `item.tooltip.value.range` =
  `{value} ({low}-{high})` (a fixed band shows the value alone). Players see the range, never the tier.
- Substitution reuses `item_text.cpp effect_markup`: escape the server text, inject each value bold in the
  `item.tooltip.value.effect` style, then wrap in `item.tooltip.effect` with the trigger label: one affix line.
- Placement: in the effects section AFTER the type's own effect lines, in the NORMAL effect-line colour
  (`ui_colors::tooltip_effect`; user, 2026-11-03: "Normal effect-line colour"; no "affix" kit colour). The item NAME is drawn in a LIGHTER version of the copy's resolved tint (dye, else affix, else
  type colour; user, 2026-11-03: "The item name should reflect a lighter version of the item coloring that would be
  applied if any"), by a SATURATION SHIFT TO WHITE (user, 2026-11-03: "Saturation shift to white"): the hue is kept, and
  the saturation drops toward 0 while the brightness rises toward full, by one named kit factor, so the colour reads as a
  pale version of the tint and stays readable on the tooltip background; an
  untinted copy keeps the normal name colour. It applies EVERYWHERE the copy's name shows (user, 2026-11-03: "Everywhere
  it shows. Also eventually item linking in chat"): the tooltip title, shop and buy-back rows, mail rows, ground labels,
  the pickup feed and the drop prompt, and later chat item links. One kit helper (name colour of a copy) serves every
  site, beside the composed-name helper. This replaces the old "affixed" name colour, and applies to every tinted
  item, affixed or not. The existing sectioned tooltip, no new widget.
- The client needs the tier bands for the range and to compute values from positions: they ride the `affixes` cache
  slice (sect. 12).
- No raw keys: every new `lang.json` key lands with the change that uses it; `check_lang_keys.py` gates it.

## 11. `/createitem` (D4, D5)

```
/createitem <item> [amount] [--player <name>] [--force]
            [--store [<store>]]           roll from a store (bare = the item's affix_store_id)
            [--affix <affix>[:<v1>,...]]  place one specific affix
            [--tier <n>]                  with --affix: force that tier instead of a weighted pick
```

- **No `--store` = no roll** (D4): `/createitem dagger` makes a plain dagger even when daggers have a store.
  `--store` makes the same single roll a drop makes (sect. 5); `--affix` skips the roll and places the affix.
- `--store` and `--affix` together: refused, `chatcmd.item_create.fail.store_and_affix` "Use --store or --affix,
  not both."
- Bare `--store` on an item with no store: `chatcmd.item_create.fail.no_store` "{0} has no affix store. Name one:
  --store <id>."
- `--store` that rolls "no affix": the item is created plain and the ok notice says so (`ok_no_affix`), since none
  is a normal outcome of the roll (D4).
- `--affix` once only (D5). Given twice: the parser's existing "named twice" refusal (`too_many_arguments`).
- Unknown ids: `fail.store` "{0} is not an affix store", `fail.affix` "{0} is not an affix".
- Wrong class: `fail.item_class` "{0} is not a weapon, armor or shield, so it cannot carry an affix" (D7), and
  `fail.affix_item` "{0} cannot go on {1}" when the affix's `item_classes` excludes it. `--affix` does not require
  the affix to be in the item's store (a GM authors freely).
- `amount > 1` with either flag: each copy rolls (or is placed) separately, each its own row.
- Values for `--affix`: by default a tier by weight, then a position per value. `--tier <n>` forces the tier
  (refused past the last tier). Explicit values `sharp:5` or `poisonous:30,8,2,6` must sit inside the affix's whole
  range (`fail.affix_value` "{0}: {1} is outside {2}-{3}"); they are stored as tier + positions (sect. 6).
- The ok notice names the composed item ("Created Poisonous Dagger for Bob").

**Parser changes** (`shared/game/chat_command_parse.cpp`, HB-0734 rules). Checked 2026-11-03: neither exists.

1. **Optional-value flag.** Today a `--<name>` of a value parameter with no value word is `bad_value`. Add a
   parameter attribute `value_optional`: the next word becomes the value only when it is not a flag and fits the
   value_kind; otherwise the flag is present with no value (`parsed_argument.present = true`, a new
   `has_value = false`). Ambiguity: `/createitem dagger --store 3` reads 3 as the STORE; an amount goes before the
   flag or as `--amount 3`. The palette hint says so.
2. **A value kind for `--affix`**: `affix_spec` (id or internal name, optional `:` and comma-separated integers),
   shape checked by the parser, meaning by the command. Plain `item_ref` refuses the colon.

(Repeatable flags are no longer needed: one affix, D5.) Both are `hb_world chat_command_parameters` columns (a
migration) and cross the client cache blob (the per-param `is_optional` byte grows a flags byte: a blob format
change, so the client parser moves in the same change). Mutual exclusion stays the command's check.

## 12. Price, tooling, wire, cache, wiki

- **Price (D11)**: a copy's value = `items.value` x `price_multiplier_pct` / 100 + `price_flat`, computed wherever
  `items.value` is read for that copy: the shop's sell payout (then `shops.buy_rate`, HB-0521) and the repair price
  (priced from value). An affix should author one of the two (both is allowed and applies multiplier then flat).
  Buyback charges what was paid, unchanged.
- **Forge**: an Affix page (catalog, tiers, class bits, tint swatch, price; live preview of the name and the filled
  description at a tier's low/high), a Store page (entries listed in roll order, rarest first; each chance typed as a
  fraction or a percent and shown as both - "0.2500 (25%)" - with its EFFECTIVE chance beside it (authored x the
  product of (1 - chance) of every rarer entry, sect. 5) and the overall "no affix" chance; it refuses a value
  outside 0-1 or with more than four decimals, and notes 1.0 entries as "always rolls an affix", shown as an even pool when there are several), and an `affix_store_id` picker on the item page (only for weapons,
  armor, shields). Forge state stays in the Forge's files; game truth is the DB.
- **`forge_schema_check.py`** gains: `affix_kind`, the `item_classes` bits, the affix-capable `item_effect` subset and
  its per-kind value contract, store and affix id lists, the `affixes` named-column map, `affixes.color_id` against
  usage-item colours, and a localization check that every affix has `.name` and `.description`. `forge_drift.py`
  covers the new tables and columns.
- **Wire**: `net::inventory_item` APPENDS a fixed affix block: `u16 affix_id` (0 = none), `u8 tier`, 4 x `i16 value`
  (already resolved by the server) = 11 bytes per row (derived from this layout, not built). The copy's colour rides
  the existing `color_id` (sect. 9). The same block rides ground-item spawns, buyback rows, trade offers and mail
  attachments. After a content reload that rebalances (D10) the server resends affected inventories, as it does for
  any item change.
- **Cache**: a new `affixes` slice (`id`, `internal_name`, `affix_kind`, `effect_kind`, `trigger`, `item_classes`,
  and every tier's bands for the range display) and the `loc_affix` text slice, both into `cache_ledger.md`. Stores
  and prices stay server-only (the client never rolls; the shop already sends the payout).
- **Wiki** (fire and forget, `hba-documentation`): `affixes.affix_kind` 1 prefix / 2 suffix; `item_classes` bits 1
  weapon / 2 armor / 4 shield; the new `item_effect` kinds 27+ with each value1-4 meaning; `affix_store_entries`
  `roll_chance` a `DECIMAL(5,4)` fraction 0-1 (1.0 = 100%), rolled rarest first (ties by affix id), first success
  wins, no sum limit;
  `affix_tiers.weight`; the roll position 0-10000; `color_id` 0 = none and the tint precedence; `price_flat` /
  `price_multiplier_pct` (100 = x1); `items.affix_store_id` NULL = never rolls; the new chat parameter columns.
- **Migrations**: append-only, `-- release:` header; world (catalog, tiers, stores, `items.affix_store_id`, chat
  parameters), player (`player_items` affix columns), gamedata (ground + buyback columns). The sql agent owns them;
  server <-> sql agree the schema contract first, client <-> server the wire block.

Work split (team rules): sql = sect. 4, 6 tables and the chat-parameter columns; server = roll, resolver, effects,
crit cap, poison, price, tint precedence, `/createitem`, boot faults; client = name, tooltip with ranges, cache
slices, parser blob, (if attack speed) swing animation; PM = Forge and its checks, wiki, docs.

## 13. Remaining questions

None open: every question was answered 2026-11-03 (sect. 3).

- To revisit if wanted: 1999's weapon Critical (+damage on a critical hit) was not carried over (D2); the existing
  `critical_damage_bonus` kind (20) could carry it under a new name.
- Dependency, not a question: our `table_builder` needs a `decimal()` column method (Schemata already has the type;
  sect. 4.3) before the store-entries table can be declared.
- Follow-up, not a question: sum caps for armor/shield affixes that can coexist across pieces (sect. 7.3), settled
  as each kind is built.

## 14. Ticket

**HB-xxxx: Item affixes - one data-driven prefix or suffix per weapon, armor piece or shield, rolled from the item's
affix store, with `/createitem --store [id]` / `--affix <id>`** (design: `.claude/design/plans/item_affixes.md`;
needs affix tier + roll-position columns on player/ground/buyback items, effect kinds 27+ (damage, poison on hit,
critical capacity, Agile attack speed, durability), a rarest-first, first-success store roll on `DECIMAL(5,4)` fraction chances
(a `table_builder::decimal` addition), affix tint and price, a `loc_affix` cache slice with tier ranges, and an
optional-value chat flag).
