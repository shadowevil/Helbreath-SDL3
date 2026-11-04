# Item affixes (HB-0840) - the contracts

These are the contracts the sql, server and client agents build item affixes against. The user decisions are in
`item_affixes.md` (the plan), sect. 3. This file does not reopen them. Ids and free slots were measured on 2026-11-03
against DEV `hb_world` (last migration applied: `0189_mailbox_use_range`, release `0.4.5-alpha`), `stage/server/db` and
the models in `src/schema/models/`. If another branch lands first, re-check them before writing.

Contents: S schema (sql agent; S.10 open questions, S.11 wiki values) - W wire and cache (server) - E effects and
rolls (server). Each agent edits only its own section.

## G. 1999 fidelity (2026-11-03, supersedes F and older clauses where they differ)

User rule 2026-11-03: "match 1999 as close as possible except where we have explicitly stated a reauthoring". The 1999 numbers
and their citations (HGServer/Game.cpp lines) were read by the PM's analysis on 2026-11-03 and are restated here only as
contract values. Explicit reauthorings kept: Poisonous name, the per-tick range, Critical = +N critical-strike capacity,
Agile = +N% attack speed, Light retired, fixed affixes, one affix per item, the item classes (bows admitted), rarest-first
rolls, our names for Accuracy / Evasion / Absorption, the weapons-only 1999 tint, affix prices on repair (D11), and
poison on creatures as well as players (user: "Players and creatures").

- **G.1 One affix per 1999 value** (user: "create every possible version as specific affix entries with authored
  possible values from 1999"). One `affixes` row per (attribute, v), internal name `<attr>_v<v>`, one name key
  `affix.<internal>.name` each (all versions of an attribute read the same name). Versions: sharp v1-13, ancient
  v1-13, poisonous v4-13, critical v5-13, agile v1-13, strong v2-13, accuracy v3-13, evasion v3-13, absorption v3-13
  (103 rows). Live ids are repointed to each attribute's floor version so carried copies stay valid: 1 sharp_v1,
  2 ancient_v1, 3 poisonous_v4, 4 critical_v5, 5 agile_v1, 7 strong_v2, 8 accuracy_v3, 9 evasion_v3, 10 absorption_v3
  (6 is gone, 0195); new ids from 11, new effect rows from the next free id. A NEW world migration (0190 is applied on
  DEV).
- **G.2 Values per version.** sharp: kind 32 +1 side per die. ancient: kind 32 +2 sides AND kind 31 durability +7v%.
  poisonous: kind 28 on_attack, status 6, value_min 1, value_max 5v, proc_chance 1, lifetime NULL (G.5). critical:
  kind 29, +(v - 4). agile: kind 30, 12% for every v (user: "12%"). strong: kind 31, +7v%. accuracy: kind 15, +7v.
  evasion: kind 16, +7v. absorption: kind 33, +3v.
- **G.3 Classes and tints.** sharp, ancient, critical, agile 9 (weapon | ranged); poisonous 1; strong 15; accuracy 11;
  evasion 6 (armor | shield; 1999 counted it on shields, so kind 16 is honoured on a shield for an affix row);
  absorption 2. Tints as 0193 (sharp 43, ancient 45, poisonous 41, critical 42, agile 38, strong 40, others 0).
- **G.4 Prices** (1999 sell rule): `price_flat` 0, `price_multiplier_pct = 100 + round(2/3 * m * (100 + pct(v)))`,
  pct(v1..13) = 10, 20, 30, 35, 40, 50, 100, 200, 300, 400, 500, 700, 900; m = strong 2, agile 3, critical 4, accuracy 4,
  evasion 4, sharp 5, poisonous 6, absorption 6, ancient 20.
- **G.5 Poison as 1999** (kind 28 with lifetime NULL = no expiry). On a landed hit against a target (player or creature)
  that is NOT already poisoned, the target resists if d100 < its poison resistance (mastery + gear; 0 where it has
  none); otherwise it is poisoned at level = value_max. Every `combat.weapon_poison_tick_ms` (12000, world config) it
  takes 1..level damage, never below 1 HP, then shakes the poison off at max(10, resistance - 10)%. No lifetime.
- **G.6 Damage dice** (kind 32 `weapon_damage_dice_sides`, on_equip). `items.damage_dice` (TINYINT UNSIGNED, default 1,
  CHECK >= 1) is the weapon's 1999 dice count, seeded from the 1999 item configs for every weapon. A copy's maximum
  damage rises by value * damage_dice; its minimum is unchanged. The item cache row carries `damage_dice` (u8) so the
  tooltip shows the same range the server rolls. Kind 27 stays for flat bonuses.
- **G.7 Absorption per hit location** (kind 33 `physical_absorb_location`, on_equip). It adds to the absorption of the
  piece's own hit location only (1999: body 50%, legs 25%, arms 15%, head 10% of hits), capped at 80 per location. It
  never applies on a shield or a cape.
- **G.8 Several effects per affix.** `affixes.effect_id1` (NOT NULL) and `effect_id2..4` (NULL), each UNIQUE, FK
  `item_effects` NO ACTION, mirroring `items.effect_id1..4`. Server load faults: an effect id used twice across slots or
  affixes, two effects of one kind on one affix, more than one on_attack effect. Wire: `affix_cache_row.effect_id` becomes
  four u16 (0 = empty); the cache ledger records the size. The tooltip writes one line per effect. A removal migration
  deletes the affix first, then each of its effect rows.
- **G.10 One name per attribute** (user, 2026-11-03: "One per attribute"; amends G.1). `affixes.name_key` (VARCHAR,
  NOT NULL, the attribute: `sharp`, `ancient`, `poisonous`, `critical`, `agile`, `strong`, `accuracy`, `evasion`,
  `absorption`) names the localization row `affix.<name_key>.name`, shared by every version of that attribute: 9 name rows,
  not 103. `internal_name` stays unique per version (`sharp_v1`) for `/createitem --affix` and tools. The affix cache row
  carries `name_key` in place of whatever string the client builds the key from today.
- **G.9 Stores.** `weapon_common` (store 1) is re-seeded with every weapon version, each roll_chance the conditional chance that makes the rarest-first roll reproduce its 1999 marginal; a new
  `armor_common` (store 2) holds strong, evasion and absorption, at chances that make the rarest-first roll reproduce 1999
  (c_i = p_i / (1 - sum of rarer p)), rounded to 4 decimals (user: "We will author our own chances later"), so the rarest
  versions may round to 0. Ties: higher value multiplier first, then id ("rarest by value multiplier first. Fallback to
  nothing"). Which items carry a store stays as now (items 2 and 4) plus one example armour; attaching stores per drop
  source is the user's later authoring.

Status of S: agreed with the server and decided by the user 2026-11-03 (S.10). BUILT by sql 2026-11-03: models,
`table_builder::decimal`, its self-test and migrations 0190 / 0191. Not yet built, reviewed or booted.

**Superseded by F (fixed affixes, 2026-11-03), and BUILT that way:** `affix_tiers` (S.3), the carriers' `affix_tier` /
`affix_position1..4` and their all-NULL check (S.5), the tier table of S.9 and the tier / position constants of S.1 are
gone. Then F.9: `affixes` carries `effect_id` (NOT NULL, unique, FK `item_effects` NO ACTION) in place of
`effect_kind`, `trigger_type`, `status_effect_id` and any values; `item_effects` gains `proc_chance` DECIMAL(5,4)
default 1 (after `value_max`, CHECK 0..1, below 1 only on an on_attack row), and its status, lifetime and range checks
are restated by new names so kind 28 may name a status AND a lifetime AND roll a range from 1. The on-hit-is-weapon,
eligible-kind, trigger-of-kind and dedicated-row rules cross tables, so they are the server's load faults. Each carrier keeps `affix_id` only,
nullable and indexed, with NO foreign key and NO CHECK (F.10; the NO ACTION and SET NULL wording below is void for
carriers, S.5). `affix_store_entries.affix_id` is ON
DELETE CASCADE (PM ruling, F.8): removing an affix also takes it out of every store. Value kind 11 is not added (`value_kind BETWEEN 1 AND 10`
unchanged); `--affix` is kind 6. S.11 is current.

## F - FIXED AFFIXES (user rule 2026-11-03; supersedes every tier, position and range clause below)

User: "we are wanting fixed affixes - if we want another affix of the same but with higher or lower values, it would
be a new affix"; "makes affix storage a simple affix lookup instead of a custom value". Answers the same day: values
live on the affix; Poisonous keeps its per-tick min..max roll; `/createitem --affix <id>` only.

- **F.1 Schema.** `affix_tiers` is removed. `affixes` gains `value1`..`value4` (INT NOT NULL DEFAULT 0, in the kind's
  value order, E.1) beside the existing columns. The three carriers keep ONE copy column, `affix_id` (nullable, FK NO
  ACTION as before); `affix_tier` and `affix_position1..4` are removed, and the "all six NULL" CHECK becomes nothing
  (one column). The quantity-1 CHECK stays (`affix_id IS NULL OR quantity = 1`). 0190 / 0191 have never been applied
  anywhere, so they are edited in place, not followed by a new migration. Seeds: each S.9 affix keeps ONE value set
  (the old tier 1 midpoints, rounded; placeholders the user tunes); a variant is a new affix row.
- **F.2 Roll.** The store roll (E.4) picks an affix and stops: no tier pick, no position roll. A copy stores `affix_id`
  only. E.5 is void.
- **F.3 Values.** Every reader looks the values up on the affix (E.3's resolver reads `affixes`, never the copy).
  Editing an affix's values changes every copy at once (this is D10's rebalance now). Poisonous: v1 chance, v2 seconds,
  v3 tick min, v4 tick max; each tick still rolls v3..v4 (E.8 unchanged otherwise).
- **F.4 Wire.** The W.1 block shrinks to `u16 affix_id` (2 bytes); no values on the wire. `inventory_item` 31 -> 37
  (affix_id then `unit_value`, which stays for the taxed repair quote). `shop_sold_row` +2. `ground_item_appeared` +2
  (unchanged). `chat_value_entry` affix_id (unchanged). The `affixes` cache row carries `value1..4` instead of the four
  ranges; the client composes the tooltip from the cache by id. Tooltips show exact values, no range.
- **F.5 `/createitem`.** `--store [id]` or `--affix <id>`, exclusive. `--tier` is removed (0191 drops that parameter
  row; never applied, edit in place). `affix_spec` (value kind 11) is no longer needed: `--affix` takes an
  `item_ref`-shaped affix reference (id or internal name); `parse_affix_spec` goes, along with the `affix_combination`,
  `affix_value` and tier refusals and their localization rows. Keep value kind 11 only if removing it costs more than
  it saves; say which.
- **F.6 Faults.** Load faults on tiers and bands (S.7) become faults on the affix's own values (each within the kind's
  bounds: poison chance 0..100, seconds 1..poison_seconds_max, tick min <= tick max; haste 0..affix_haste_max; and so on).
- **F.8 Removing an affix** (user, 2026-11-03: "if we remove an affix that is on an item, the item reverts back to the
  base item"). `affix_store_entries.affix_id` is `ON DELETE CASCADE` (PM, so a removal is never blocked by a store).
  The carriers' `affix_id` FK becomes `ON DELETE SET NULL` (possible now that it is one column; the old
  NO ACTION reasoning is void). In the server, a reload that drops an affix clears `affix_id` on every in-memory copy
  holding it (bags, worn, storage, mail, ground, buy-back), rebuilds affected combat profiles (Critical clamps), and
  resends the rows, so no later insert writes a dangling id. A copy whose affix is missing at load reads as the base
  item and is saved as such. The row stays quantity 1 and becomes an ordinary stackable-eligible row afterwards.
- **F.9 An affix points at an effect** (user, 2026-11-03: "Yes, dedicated effect rows"; description "The effect's
  description"). Supersedes F.1's `value1..4` and F.3's lookup:
  - `affixes` drops `effect_kind`, `trigger`, `status_effect_id` and `value1..4`, and gains `effect_id` (NOT NULL, FK
    to `item_effects.id`, NO ACTION, UNIQUE: no two affixes share an effect). It keeps `affix_kind`, `item_classes`,
    `color_id` (the affix TINT, not the effect's colour), the price fields and `internal_name`.
  - `item_effects` gains `proc_chance` DECIMAL(5,4) NOT NULL DEFAULT 1.0000, CHECK 0..1, in its value group: the chance
    an on-attack effect fires per landed hit (the rarest-first chance rule's 0.0-1.0 form). 1.0 = always, so every
    existing row is unchanged.
  - Dedicated rows: a server load fault if an affix's effect is also an `items.effect_id1..4` of any item type. The
    affix-eligible kind list and "trigger = affix_trigger_of(kind)" stay, checked on the effect row.
  - Mapping: one-value kinds use `value_min` = `value_max`. Poisonous: `status_effect_id` = poison, `lifetime_seconds`
    = duration, `value_min`..`value_max` = the per-tick roll, `proc_chance` = the chance (13% -> 0.1300). Mana Save gets
    its own kind-4 row (5%), never `mana_save_5`.
  - Readers: the affix effect goes through the SAME resolver as a type's effects (combat, casting, tooltip). The
    affix-specific value resolver goes.
  - Text: the affix keeps `affix.<internal_name>.name`; its tooltip line is the effect's own description
    (`effect.<kind key>.description`), so `affix.<internal_name>.description` rows are dropped.
  - Cache: the `affixes` row carries `effect_id` instead of kind and values; the client reads the effect from the
    effects data it already has. `loc_affix` carries names only. Wire unchanged (`u16 affix_id`).
- **F.10 No foreign key on the carriers** (user, 2026-11-03: "Duplications are not acceptable or gold duplications";
  chose "No FK; server nulls dead ids"). Supersedes F.8's `ON DELETE SET NULL`. Why: a write refused by the key after an
  affix is deleted desyncs memory from the database (review B finding 1: sale keeps the item AND the gold).
  - `player_items`, `ground_items` and `buyback_history` keep `affix_id` (nullable, indexed) with NO foreign key, so no
    write can be refused for it. X27-X29 are removed from the cross-schema list. No CHECK is put back either: any
    refusable rule on these writes reopens the same desync.
  - The server enforces the revert: a missing affix reads as the base item (built); every content sweep reverts
    in-memory copies (built); boot and every sweep that finds a removed id run ONE update per carrier that nulls
    `affix_id` for ids not in the live affix set (no cross-schema query; the server passes the ids it knows).
  - `affix_store_entries.affix_id` keeps its CASCADE key (same schema, store reads are not economy writes).
- **F.7 Self-tests.** Tier, position, band and value-override tests are deleted, not adapted. Keep and adapt: the
  rarest-first roll, class admits, carriers keeping `affix_id`, prices, Critical, Agile, Poisonous, Mana Save, reload
  (a reload that edits an affix's values reaches every worn copy and clamps Critical), the wire sizes.

## S - schema (sql agent)

### S.1 Shared constants (server writes them first, before either side builds)

The model reads its CHECK bounds from shared headers, as `item_effects.kind` reads `item_effect_last`. A new header,
`shared/game/affix.h`, holds what both servers, the client and the model share:

| constant | value | meaning |
|---|---|---|
| `enum class affix_kind : std::uint8_t` | `prefix = 1`, `suffix = 2` | where the name goes (`affixes.affix_kind`) |
| `affix_kind_first` / `affix_kind_last` | 1 / 2 | the CHECK bounds |
| `enum class affix_item_class : std::uint8_t` (bits) | `weapon = 1` (melee), `armor = 2`, `shield = 4`, `ranged = 8` (bow; E.2 amendment) | `affixes.item_classes` (D7) |
| `affix_item_class_all` | ~~7~~ 15 | the CHECK upper bound. **Superseded:** the code holds 15 (`ranged = 8` added, E.2). |
| `affix_value_count` | 4 | `value1`..`value4` on a tier, `affix_position1`..`4` on a copy. **Superseded by F (fixed affixes, F.1 / F.9): no schema column uses it.** |
| `affix_tier_max` | 255 | a sane authoring cap, held in a u8 in `item_affix_roll`. The tier never goes on the wire: W sends final values (W.1, objection O3). **Superseded by F (fixed affixes, F.1 / F.9): no schema column uses it.** |
| `affix_position_max` | 10000 | a roll position is basis points of a band (plan sect. 6). **Superseded by F (fixed affixes, F.1 / F.9): no schema column uses it.** |
| `affix_roll_chance_scale` | 10000 | `roll_chance` 0.2500 -> 2500 ten-thousandths, the integer the roll compares (plan sect. 4.3) |
| `affix_value_min` / `affix_value_max` | `std::numeric_limits<std::int32_t>` min / max | the server sends tier bands and resolved values as i32 (server ask, 2026-11-03; replaces the plan's i16), so a band is held inside it. **Superseded by F (fixed affixes, F.1 / F.9): no schema column uses it.** |
| `affix_effect_kinds` | `std::array` of `item_effect` | the kinds an affix may carry (S.3); the model's `effect_kind` CHECK is built from it |

New `item_effect` kinds, appended after `opens_alchemy` (26). `item_effect_last` moves to the last one, and
`item_effect_key` gains their keys. The numbers are the server's to confirm (S.10 q2):

| kind | name | trigger | values | plan |
|---|---|---|---|---|
| 27 | `weapon_damage_bonus` | on_equip | v1 = flat damage added to the weapon's min and max | Sharp, Ancient |
| 28 | `poison_on_hit` | on_attack | v1 chance %, v2 seconds, v3 tick damage min, v4 tick damage max; `status_effect_id` names the poison | Poisonous, sect. 7.4 |
| 29 | `critical_strike_capacity` | on_equip | v1 = + max critical strikes | Critical, sect. 7.2 |
| 30 | `attack_speed_percent` | on_equip | v1 = + % attack speed | Agile, sect. 7.3 |
| 31 | `durability_percent` | on_equip | v1 = + % max durability of this copy | Strong, D12 |

These kinds are not added in this phase. Each waits for its system:
- `damage_to_mana`, with a new trigger `on_struck`, for Mana Converting.
- `damage_vs_criminals`, for Righteous, once the criminal rule is final.
- `weapon_damage_percent`. It is only needed if Ancient scales damage by a percent, not a flat amount (S.10 q2).

### S.2 `table_builder::decimal` (sql, `src/schema/models/models.h`)

Schemata already has the type: `ColumnType::decimal` with `Column::precision` and `Column::scale`
(`external/schemata/include/schemata/core/types.h`; `ColumnBuilder::decimal` in `model/entity.h`, rc.24). Our wrapper
lacks only the declaration method. It goes beside `real()`:

```cpp
// An exact DECIMAL(precision, scale), for authored fractions that must compare as written (a roll chance). It reads
// back as a double, which round-trips up to schemata::max_exact_decimal_digits (15) digits; validate() refuses wider.
table_builder& decimal(std::string name, int precision, int scale);
```

This is our code, so it is not a Schemata gap. `real` is never used in its place.

**Reading.** `select_rows` with a model types a DECIMAL as a double (Schemata `query/rows.h`, documented). Our facade's
`append_cell` hands every non-model-four type to Schemata's typed `get_value` (`src/shared/db/database.cpp`), so the
server reads `roll_chance` with the existing `cell_real`. It then converts the value once, at load, to ten-thousandths,
rounded to nearest. No facade change is planned.
- **Status: documented, not yet measured.** The P2 build proves it. A self-test reads 0.0001, 0.2500 and 1.0000 back
  from an `hb_verify_*` schema.
- If the cell comes back as text, or the fingerprint does not match a `DECIMAL(5,4)` read from `information_schema`,
  sql stops and reports it to the PM as a Schemata gap. It is never parsed around.

### S.3 New `hb_world` tables

All ids are authored and written explicitly: `key()` with no `rowid()`, so the `>= 1` CHECK stands (ER 3818). Every
foreign-key column leads an index (`model_rules`).

**`affixes`** - the catalog. One row is one affix: one effect, one name key, one description key, one tint and one
price rule (plan sect. 4.1).

| group | column | type / rule |
|---|---|---|
| identity | `id` | int key, `id >= 1` |
| | `internal_name` | text, unique, `max_length(authored_name_max_length)` (64), `internal_name = lower(internal_name)`. The localization entity (S.6) |
| placement | `affix_kind` | int, `BETWEEN affix_kind_first AND affix_kind_last` (1-2) |
| | `item_classes` | int, `BETWEEN 1 AND affix_item_class_all` (1-7) |
| effect | `effect_kind` | int, `effect_kind IN (<affix_effect_kinds>)` |
| | `trigger_type` | int, `trigger_type IN (on_cast 2, on_equip 4, on_attack 5)`. An affix never fires on use |
| | `status_effect_id` | int NULL, `>= 1`, FK `status_effects(id)` NO ACTION, `idx_affixes_status_effect_id` |
| appearance | `color_id` | int default 0, `>= 0`; an `appearance_colors` usage-6 id, 0 = no tint of its own. Not a key, for the same reason as `items.color_id`: 0 is a real state, and the usage is implied. The server refuses a bad id at boot |
| price | `price_flat` | int default 0, `>= 0` |
| | `price_multiplier_pct` | int default 100, `>= 100` (100 = x1) |

Table checks:
- `ck_affixes_status_kind`: `(status_effect_id IS NOT NULL) = (effect_kind = poison_on_hit)`.
- `ck_affixes_on_attack_weapon`: `trigger_type <> on_attack OR item_classes = weapon`. An on-hit affix can only sit on
  the thing that hits. This is the one class-and-trigger rule a row can hold. The rest are server boot faults (S.7).

The plan lists `spell_id` here. It is left out, because no affix kind of this phase names a spell (agreed by the
server, S.10). It can be added later without breaking anything, when a spell affix ("of Lightning", kind 12) is
designed. `status_effect_id` stays: Poisonous needs it (server ask).

**`affix_tiers`** - the value bands (plan sect. 4.2).

| group | column | type / rule |
|---|---|---|
| identity | `affix_id` | int key, FK `affixes(id)` CASCADE (a tier belongs to its affix) |
| | `tier` | int key, `BETWEEN 1 AND affix_tier_max` |
| pick | `weight` | int, `>= 1` |
| bands | `value1_low`, `value1_high`, `value2_low`, `value2_high`, `value3_low`, `value3_high`, `value4_low`, `value4_high` | int (BIGINT, as every model integer) default 0, each `BETWEEN affix_value_min AND affix_value_max` (the i32 range). An unused value is 0 / 0 |

Table checks, for n = 1..4:
- `ck_affix_tiers_value<n>_order`: `value<n>_low <= value<n>_high`.
- `ck_affix_tiers_value<n>_width`: `value<n>_high - value<n>_low <= affix_position_max` (10000). A position is 0-10000,
  so a wider band cannot give every integer in it a position, and an explicit `/createitem` value would not round-trip
  (E.5, objection O2). Every S.9 band is far inside it. A kind's cross-value rule
(poison: v3's band must stay below v4's) needs the affix's kind, which is on another table, so a row CHECK cannot hold
it. It is a server boot fault (S.7).

**`affix_stores`** - a named allow list for rolls (plan sect. 4.3).

| group | column | type / rule |
|---|---|---|
| identity | `id` | int key, `id >= 1` |
| | `internal_name` | text, unique, 64, lower case |

**`affix_store_entries`** - one affix a store can roll.

| group | column | type / rule |
|---|---|---|
| identity | `store_id` | int key, FK `affix_stores(id)` CASCADE |
| | `affix_id` | int key, FK `affixes(id)` NO ACTION. An affix is retired by first taking it out of every store; `idx_affix_store_entries_affix_id` (second in the key) |
| roll | `roll_chance` | `decimal(5, 4)`, `roll_chance BETWEEN 0 AND 1`. 0 is allowed: the entry is parked |

There is no sum check (D4). The chances roll one after another, rarest first (plan sect. 5).

### S.4 `items.affix_store_id` (new column)

`t.integer("affix_store_id").null()` goes directly after `effect_id4`: what the item does, then what it may roll. It
carries FK `affix_stores(id)` NO ACTION and `idx_items_affix_store_id`. The comment reads
`// HB-0840: the affix store a copy rolls from at drop or creation; NULL = this item never rolls an affix.`

Table check `ck_items_affix_store_class`: `affix_store_id IS NULL OR (item_type IN (weapon 1, armor 2) AND max_stack =
1)`. D7 limits stores to weapons, armor and shields, and a shield is armor with `item_sub_type` 2. An affixed copy
never stacks. **User, 2026-11-03** (S.10 q4): armor is body armor plus shields, so item type 2 with the hero robes,
not the angelic pendants and not clothing (type 5). The CHECK therefore also holds `AND equip_position <> neck (6)`,
so a pendant cannot carry a store (the server's E.2 class set).

### S.5 Per-copy affix columns on the three item carriers

Measured carriers:
- `hb_player player_items`. It covers the bag, worn items, storage and mail (location 3). Trade moves its rows.
- `hb_gamedata ground_items`. A drop mints a new `ground_instance_id`, so the affix has to be copied onto it.
- `hb_gamedata buyback_history`.

No other table holds an owned copy. `chat_command_log_items` is an audit trail, not a carrier. It gains one column,
`affix_id` int NULL, `>= 1`, directly after `color_id`, with **no key**: the entry outlives a retired affix, as it
outlives a retired item (`item_id` has no key there either). Server ask, 2026-11-03.

The same six columns go on each of the three tables, directly after `color_id`. They describe what the copy is: its
item, its tint and its affix. This is the "inside its group" rule, so they are never appended at the end.

| column | type / rule |
|---|---|
| `affix_id` | int NULL, `references_in("affix_id", "world", "affixes", "id", NO ACTION)`, `idx_<table>_affix_id`. An owned affix cannot be deleted from the world (plan sect. 6; the `item_id` rule) |
| `affix_tier` | int NULL, `BETWEEN 1 AND affix_tier_max`. **No key** to `affix_tiers`: a tier deleted later falls back to the affix's highest remaining tier (plan sect. 6) |
| `affix_position1` .. `affix_position4` | int NULL, `BETWEEN 0 AND affix_position_max` (0-10000). An unused value stores 0 |

Table checks, per table:
- `ck_<table>_affix_whole`: `(affix_tier IS NULL) = (affix_id IS NULL) AND (affix_position1 IS NULL) = (affix_id IS
  NULL) AND ... affix_position4`. All six are set, or none.
- `ck_<table>_affix_single`: `affix_id IS NULL OR quantity = 1`. An affixed copy is one row per copy. **DROPPED
  (PM ruling, 2026-11-03), with the column's `affix_id >= 1`:** MySQL refuses any CHECK naming a column that a
  referential action writes, and F.8's ON DELETE SET NULL writes `affix_id` (ERROR 3823, reproduced on raw MySQL
  8.4.8: "Column 'affix_id' cannot be used in a check constraint ...: needed in a foreign key constraint ...
  referential action", for a row CHECK and an inline column CHECK alike). The engine's rule, not a Schemata gap;
  Schemata's validate names it before any DDL. The server holds both rules: it mints one row per affixed copy and
  never tops one up, and the key keeps `affix_id` a real affix.
- **Then F.10 (user, 2026-11-03: "Duplications are not acceptable"; BUILT that way):** the carriers' key is removed too.
  Each of `player_items`, `ground_items` and `buyback_history` holds `affix_id` nullable and indexed
  (`idx_<table>_affix_id`), with NO foreign key and NO CHECK, so no carrier write can be refused for it (a refused
  write after an affix's deletion would leave the server's memory and the rows apart). The server keeps it true: a
  dead id reads as the base item, and boot and every content sweep null the ids missing from the live affix set, one
  UPDATE per carrier. This departs from the standing "cross-schema references are real foreign keys" rule by the
  user's ruling. X27-X29 are not registered in `db_migrate_verify.py` (step 5 stays at 25 keys).

Comment on the group: `// HB-0840: the copy's affix, as tier and roll positions, never baked values, so a rebalance moves
it (item_affixes.md sect. 6). All six NULL = no affix.`

`hb_player` and `hb_gamedata` are built from their models, so these columns need no migration file. The change is
additive: every live row reads NULL, and NULL passes both checks. It does change the `hb_schema` hash, so both servers
are rebuilt together (the `0x0105` / `0x0106` link check).

### S.6 Text: where the names and descriptions live

Text follows the item and effect pattern (measured: `item.long_sword.name`, `effect.mana_save.description`, keyed
`<identifier>.<entity>.<field>`):
- The keys are `affix.<internal_name>.name` and `affix.<internal_name>.description`. They are rows in
  `hb_world localization`, locale `enUS`, seeded by the migration. The affix row holds no key column: the key is
  derived from `internal_name`, as it is for items. The longest key is `affix.` + 64 + `.description` = 82 characters,
  under `localization_key_max_length` (128).
- Delivery is server content in the `loc_affix` cache slice, with a new namespace `ns_affix = "affix"` in
  `shared/game/localization.h`. That is the server's change. It never goes into `lang.json`.
- A prefix's name is the bare word ("Poisonous"). A suffix's name carries its own connective ("of Mana Save"). The
  joining patterns `item.name.with_prefix` and `item.name.with_suffix` are client `lang.json` keys (plan sect. 8).
- Description templates use named placeholders, `{value1}`..`{value4}` and `{status}`, never `{}` (plan sect. 10). The
  client wraps each value with the range display.

### S.7 Boot faults (server; listed here because the schema leaves them out on purpose)

These rules cross tables or depend on the kind, so no row CHECK can hold them. The server refuses or logs them at load,
in the same way as `unresolved_effects` (plan sect. 4.3):
- A store entry whose affix's `item_classes` does not admit EVERY item that references the store. Each entry is tested
  against each item using the store, not "one of" the affixes (plan sect. 4.3, E.12, objection O1). An item whose class
  (E.2) is none, or that stacks, faults too.
- An affix whose `effect_kind` and `trigger_type` are not the kind's own pair. For example, `mana_save` must be
  on_cast and `poison_on_hit` must be on_attack.
- An affix `color_id` that is not an `appearance_colors` usage-6 row.
- A `poison_on_hit` tier whose `value3_high > value4_low`, or a used value whose band leaves the kind's contract range
  (a chance above 100, for example).
- A copy whose `affix_tier` no longer exists. It is logged and read at the highest remaining tier.

### S.8 Migration plan

| number | database | what | lands with |
|---|---|---|---|
| model only | hb_player | `player_items` S.5 columns; `chat_command_log_items.affix_id` | the server's reads and writes (P3) |
| model only | hb_gamedata | `ground_items`, `buyback_history` S.5 columns | P3 |
| model | hb_world | S.3 tables, S.4 column, the `item_effects.kind` range widened to the new `item_effect_last` (old range `heal..opens_alchemy` retired), S.2 `decimal()` | P2 |
| `0190_item_affixes.sql` | hb_world (data) | the S.9 seed: affixes, tiers, one store with its entries, `items.affix_store_id` on the example items, the localization rows | P2 |
| model | hb_world | `chat_command_parameters`: two flags in the Shape group directly after `is_optional`, `is_value_optional` (`--<name>` may stand alone) and `is_flag_only` (reachable only as `--<name>`), each `defaults("0").flag()`; the `value_kind` CHECK widens to `BETWEEN 1 AND 11` (11 = `affix_spec`), with `BETWEEN 1 AND 10` retired. THIS phase (S.10 q11, E.14) | P2 |
| `0191_createitem_affix_parameters.sql` | hb_world (data) | the `/createitem` parameter rows of E.14 (positions 4 `store`, 5 `affix`, 6 `tier`, role 50), their `chatcmd.item_create.param.*` name and description keys, and the `chatcmd.item_create.*` notice texts E.14 lists. THIS phase | the parser change (W.11, E.14), deployed with the client |

Header for both files: `-- release: 0.4.5-alpha` (`sql_release` in `version.h`, measured). Each file is append-only and
upserts by key, so a re-run changes 0 rows. Every insert states its id (HB-0639). The model change and 0190 land in one
change set, with a world copy proven on an `hb_verify_*` run before DEV. They are new tables plus one new nullable
column and one CHECK over all-NULL rows, so every world row is kept.

### S.9 Seed for 0190 (values are PLACEHOLDERS; the user tunes them on live rows, `6-migration-authoring`)

Ids: affixes 1-10 and store 1 (new tables, measured empty). The names follow the plan's sect. 7.1 table. Poisonous is
D1, Critical is D2 and Agile is D3. Only Poisonous is a user-chosen name; the others are placeholders. Colour ids are
existing usage-6 rows (measured).

| id | internal_name | kind | classes | effect_kind / trigger | status | colour | price flat / mult | name (enUS) | description (enUS) |
|---|---|---|---|---|---|---|---|---|---|
| 1 | `sharp` | prefix | 9 weapon, ranged | 27 / on_equip | - | 0 | 0 / 120 | Sharp | Adds {value1} damage. |
| 2 | `ancient` | prefix | 9 | 27 / on_equip | - | 24 gold | 0 / 200 | Ancient | Adds {value1} damage. |
| 3 | `poisonous` | prefix | 1 melee only | 28 / on_attack | 6 poison | 26 green | 0 / 150 | Poisonous | Poisons the target for {value2} seconds, dealing {value3}-{value4} damage ({value1}% chance). |
| 4 | `critical` | prefix | 9 | 29 / on_equip | - | 25 red | 0 / 150 | Critical | Critical strike capacity +{value1}. |
| 5 | `agile` | prefix | 9 | 30 / on_equip | - | 28 aqua | 0 / 150 | Agile | Attacks {value1}% faster. |
| 6 | `mana_save` | suffix | 9 | 4 mana_save / on_cast | - | 22 indigo | 0 / 130 | of Mana Save | Spells cost {value1}% less mana. |
| 7 | `strong` | prefix | 15 all | 31 / on_equip | - | 27 grey | 0 / 120 | Strong | Maximum durability +{value1}%. |
| 8 | `accuracy` | suffix | 11 weapon, armor, ranged | 15 hit_ratio_bonus / on_equip | - | 0 | 0 / 115 | of Accuracy | Hit ratio +{value1}. |
| 9 | `evasion` | suffix | 2 armor | 16 dodge_bonus / on_equip | - | 0 | 0 / 115 | of Evasion | Dodge +{value1}. |
| 10 | `absorption` | suffix | 6 armor, shield | 19 physical_absorb / on_equip | - | 0 | 0 / 125 | of Absorption | Absorbs {value1}% of physical damage. |

Tiers (affix, tier, weight: bands; unlisted values 0 / 0):

| affix | tier 1 | tier 2 | tier 3 |
|---|---|---|---|
| 1 sharp | w60: v1 1-1 | w30: v1 2-2 | w10: v1 3-3 |
| 2 ancient | w70: v1 3-4 | w30: v1 5-6 | - |
| 3 poisonous | w70: v1 10-15, v2 6-8, v3 1-1, v4 2-3 | w30: v1 15-25, v2 8-12, v3 2-2, v4 4-6 | - |
| 4 critical | w80: v1 1-1 | w20: v1 2-2 | - |
| 5 agile | w70: v1 5-8 | w30: v1 9-12 | - |
| 6 mana_save | w70: v1 3-6 | w30: v1 7-10 | - |
| 7 strong | w70: v1 10-20 | w30: v1 21-35 | - |
| 8 accuracy | w70: v1 3-7 | w30: v1 8-14 | - |
| 9 evasion | w70: v1 3-7 | w30: v1 8-14 | - |
| 10 absorption | w70: v1 2-4 | w30: v1 5-8 | - |

Example store 1, `weapon_common`, has these entries:
- ancient 0.0100
- critical 0.0500
- agile 0.0500
- sharp 0.1000
- poisonous 0.3000

Rolled rarest first, this gives 1.00% ancient. Critical and agile tie at 0.05, so they order by value multiplier and
then by id: critical 4.95%, agile 4.70%. Then sharp 8.93% and poisonous 23.69%, with no affix 56.73%. These are derived
from the plan's sect. 5 formula, not measured. The store goes on `long_sword` (4) and `dagger` (2), so bare
`--store` has something to roll (S.10 q8). Mana Save, Strong and the three suffixes are reachable through `--affix` until a
store names them.

### S.10 Server asks and open questions (relayed through the PM)

Settled by the server agent's early asks (2026-11-03), folded in above:
- `roll_chance` is `DECIMAL(5,4)` through `table_builder::decimal` (S.2, S.3).
- Tier bands are INT; the server sends them as i32, so the band CHECK is the i32 range (S.1, S.3).
- `chat_command_log_items` gains a NULL `affix_id` audit column with no key (S.5).
- `affixes` carries `status_effect_id` for Poisonous; `spell_id` is not needed in phase 1 (S.3).

Answered by the server in E (2026-11-03), and folded into S:
- q1, q2 (27-31; Ancient is flat), q3, q5, q6, q7, q9 and q10: agreed as written.
- q11: this phase. The columns are `is_value_optional` and `is_flag_only`, plus value kind 11 (S.8).
- Objections O1 (S.7 every entry against every item), O2 (S.3 band width check) and O3 (S.1 tier reason): folded in.

**Decided by the user, 2026-11-03:** q4, armor is body armor plus shields, without the pendants or clothing (S.4); q8,
`weapon_common` goes on long sword (4) and dagger (2); and Ancient is a flat bonus (kind 27) with a higher band.

The questions as first asked:

1. **`shared/game/affix.h`** (S.1): do you write it in step 0, with these names and values? The model includes it, as
   it includes `item.h`.
2. **Kind numbers 27-31** (S.1): do you agree? Is Ancient flat (`weapon_damage_bonus`, as proposed, one kind for
   Sharp and Ancient) or a percent (a 32nd kind, `weapon_damage_percent`)?
3. **Deferred affixes**: Mana Converting (needs `on_struck` + `damage_to_mana`) and Righteous (needs the criminal rule)
   are not seeded in this phase. Do you agree?
4. **What "armor" admits.** `item_type` 2 is shields, helms, chest, hauberk, leggings and boots. It also holds the six
   angelic pendants (sub 30, neck) and the hero robes (sub 20). `item_type` 5 clothing (shirts, robes, capes, shoes) is
   left out. Is a pendant affixable armor? Does the server derive the class bit from `(item_type, item_sub_type)`:
   shield = type 2 + sub 2, armor = every other type 2, weapon = type 1? S.4's CHECK admits types 1 and 2 only.
5. **The six copy columns** (S.5): names, NULL-together, positions 0-10000, `quantity = 1`. Do you agree? Your writers
   copy all six on drop, pickup, sell, buyback, mail and trade.
6. **No key from a copy to `affix_tiers`**, as the plan's fallback asks. The alternative is a composite key, NO ACTION,
   which makes a tier undeletable while any copy holds it. Do you agree with no key?
7. **`roll_chance` read**: you read it with `cell_real` and convert once to ten-thousandths, rounded. If the facade
   hands back text, sql reports a Schemata gap and stops (S.2). Do you agree?
8. **Example store placement**: is `weapon_common` on `long_sword` (4) and `dagger` (2) all right for testing? Or
   should no item carry a store until the drop system (HB-0132)?
9. **Price**: `price_multiplier_pct >= 100`, so no affix lowers a price. Is that enough for the sell and repair
   formula?
10. **Kind-and-trigger pairing** (S.7) as a boot fault, with only on_attack-implies-weapon held by a row CHECK. Do you
    agree?
11. **Chat parameters** (S.8, 0191): are the flag column `is_value_optional` and `value_kind` 11 `affix_spec` this
    phase or the parser phase? The plan's work split gives the columns to sql. The blob format is client <-> server.

### S.11 New magic values (for the wiki, `hba-documentation`)

| table.column | value -> meaning | defining file |
|---|---|---|
| `affixes.affix_kind` | 1 prefix (name before the item's), 2 suffix (after) | `shared/game/affix.h` |
| `affixes.item_classes` | bit set: 1 weapon (melee), 2 armor, 4 shield, 8 ranged (bow); 1-15 | `shared/game/affix.h` |
| `affixes.effect_id` | the affix's own `item_effects` row (unique; never an item type's effect); its kind, trigger, values, status, lifetime and proc_chance are the affix's | world model |
| `item_effects.kind` 27-31 (the affix kinds) | 27 weapon_damage_bonus (+ flat damage on the weapon's min and max), 29 critical_strike_capacity (+ max critical strikes), 30 attack_speed_percent (% faster), 31 durability_percent (% max durability of that copy): one fixed value, value_min = value_max. 28 poison_on_hit (F.9): status_effect_id = the poison applied, lifetime_seconds = its duration, value_min..value_max = damage per tick (each tick rolls in it, from 1), proc_chance = the chance per landed hit | `shared/game/item.h` |
| `affixes.id` | 1..65535 (`affix_id_max`): it travels as a u16 on the wire | `shared/game/affix.h` |
| affix-eligible kinds (`affix_effect_kinds`) | an affix's effect is one of 4 mana_save, 15-22 (the HB-0770 combat stats), 27-31; a server load fault otherwise | `shared/game/affix.h` |
| classes per kind (`affix_kind_classes`) | 28 poison_on_hit: 1 melee only; 4, 20, 27, 29, 30: 9 melee + ranged; 16 dodge: 2 armor; 17, 18 defense: 6 armor + shield; 21, 22 block: 4 shield; 15 hit ratio, 19 absorb, 31 durability: 15 any. An affix's item_classes must sit inside its kind's (load fault) | `shared/game/affix.h` |
| `item_effects.trigger_type` of an affix's effect | 2 on_cast, 4 on_equip, 5 on_attack (weapon only) | `shared/game/item.h` |
| `item_effects.proc_chance` | DECIMAL(5,4) fraction 0-1, the chance an on_attack effect fires per landed hit; 1 = always (every other row) | world model |
| `item_effects.status_effect_id` / `lifetime_seconds` on kind 28 | the poison applied / its seconds; value_min..value_max = damage per tick | `shared/game/item.h` |
| effect description placeholders | `{value_min}`, `{value_max}`, `{spell}`, and (PM ruling, HB-0840) `{chance}` = proc_chance as a whole percent (0.1300 -> 13), `{seconds}` = lifetime_seconds, `{status}` = the status's loc_status name; filled by the client from the effect cache row | `client/item_text.cpp` |
| `affixes.color_id` | usage-6 `appearance_colors` id; 0 = no tint. Precedence: dye > affix > type > art | `item_affixes.md` sect. 9 |
| `affixes.price_flat` / `price_multiplier_pct` | value x pct / 100 + flat; 100 = x1 | `item_affixes.md` sect. 12 |
| `affix_store_entries.roll_chance` | DECIMAL(5,4) fraction 0-1 (1.0 = 100%, 0 = parked). Rolled rarest first; ties go by price multiplier, highest first, then affix id; the 1.0 entries form one even pool rolled last; the first success wins; there is no sum limit | `item_affixes.md` sect. 5 |
| `items.affix_store_id` | NULL = never rolls | world model |
| `<carrier>.affix_id` (player_items, ground_items, buyback_history) | the copy's affix (a world `affixes.id`); NULL = none. NO foreign key and no CHECK (F.10): the database never refuses a carrier write for it. A dead id (its affix deleted) reads as the base item, and the server nulls dead ids at boot and on every content sweep, so deleting an affix turns its copies back into the base item | `schema/models/models.h` |
| `chat_command_log_items.affix_id` | the created copy's affix; NULL = none; no key (outlives the affix) | player model |
| `chat_command_parameters.is_value_optional` / `is_flag_only` | 1 = `--<name>` may stand without its value / 1 = the parameter binds only as `--<name>`, never from a plain word | `shared/game/chat_command_parse.h` |
| `/createitem --affix` | value_kind 6 item_ref: an affix id or internal name, no values (F.5; kind 11 was never shipped) | `shared/game/chat_command_parse.h` |
| localization `affix.<internal_name>.name` | prefix word / suffix with its connective; no `.description` (the tooltip line is `effect.<kind key>.description`) | `shared/game/localization.h` |

## W - wire and cache (server)

Status: PROPOSED by server 2026-11-03, not agreed, nothing built. The client agent owns the client half; every item here
lands on both sides in one change set (`team_workflow/4-coordination-pairs.md`). Layouts and sizes below are DERIVED from
the measured structs in `src/shared/net/protocol.h` (2026-11-03), not built. Kind numbers follow S.1 (27 damage, 28
poison, 29 critical, 30 agile, 31 durability).

### W.1 Principle: the server sends resolved values, never tiers or positions

The server resolves each copy's four values from its tier and positions (E.5) and sends the numbers. The client never
sees a tier, a position, a weight or a store, and never recomputes a value (plan D9: "players see the range, never the
tier"). That drops the plan's `u8 tier` (sect. 12): nothing on the client reads it. The client gets the RANGE for the
tooltip from the `affixes` cache slice (W.6). A rebalance (D10) changes the values the server sends; W.9 says when.

The common block, written by one shared helper (`write_affix_block` / `read_affix_block`, protocol.cpp):

| field | type | meaning |
|---|---|---|
| `affix_id` | u16 | `affixes.id`; 0 = no affix (the values that follow are 0 and ignored) |
| `affix_value1` .. `affix_value4` | i32 x 4 | the copy's resolved values, in the kind's value order (E.1); 0 for an unused value |

18 bytes. `affix_id` is u16: `affixes.id` is authored small (S.9 uses 1-10); the server refuses at boot an affix id
above `std::numeric_limits<std::uint16_t>::max()` (E.12).

### W.2 `inventory_item` (bag, worn, storage and mail rows) - APPENDED, 31 -> 53 bytes

**As built (2026-11-03): 37 bytes** - fixed affixes (sect. F/G) carry only a u16 `affix_id` plus the i32 `unit_value`;
the 18-byte block below was the pre-F design. The code (`inventory_item_wire_size`) is the truth.

Appended after `color_id`, in this order:

| field | type | meaning |
|---|---|---|
| affix block (W.1) | 18 bytes | the copy's affix |
| `unit_value` | i32 | this copy's after-tax unit value: what the cache's `item_cache_row.sell_price` is for the type, with the affix's price rule applied (E.10). Meaningful only when `affix_id != 0`; 0 otherwise, and the client keeps using the cache's `sell_price` |

- `inventory_item_wire_size` 31 -> 53. `max_inventory_items` = (49152 - 8) / 53 = 927 rows (derived; was 1585).
  `world_config` already clamps `ground_items.inventory_item_max` to it, and the shop-offer `static_assert` still holds
  (8 + 927 x 13 bytes). No live bag is near 927.
- `unit_value` exists because the client prices a REPAIR itself (`shop_repair_cost(..., item.sell_price, ...)` in
  `in_game_screen_shop.cpp` and `shop_dialog.cpp`). An affixed copy has a different value, and the client cannot apply
  the city tax itself (taxes are invisible), so the server sends the after-tax number. It names no tax: it is the same
  kind of number the cache's `sell_price` already is. The client uses it for the repair quote and for any per-copy
  sell line in the tooltip. The sale itself is already per copy (`shop_sell_offers.unit_offer`, unchanged).
- `color_id` keeps its meaning: this copy's DYE, 0 = none. The server keeps it as the dye because it holds the wire row
  as its in-memory copy and writes `color_id` back to `player_items.color_id`; putting the affix tint there would
  persist it as a dye. The client resolves the tint itself: dye, else the affix's `color_id` (W.6), else the type's
  `color_id`, else untinted (plan sect. 9).
- `mail_letter` carries `inventory_item` rows (protocol.h `mail_letter`), so mail attachments get the block for free.
  Storage rows are `inventory_item` rows too. Trade: measured, there is no trade message in protocol.h today, so
  nothing to change.

### W.3 `ground_item_appeared` - APPENDED, +2 bytes

- New last field `std::uint16_t affix_id`, after `fresh`. The ground label (`draw_ground_item_labels`) composes the name
  from it. No values: nothing on the ground shows a tooltip (client to confirm, W.11 Q2).
- `color_id` widens its meaning from "the dropped copy's dye" to "this copy's tint override": the dye, else the affix's
  `color_id`, else 0 (= the type's own colour). The server resolves it at send; `ground_items.color_id` in the database
  stays the dye. The client draw path is unchanged.

### W.4 `worn_item` (`entity_appeared`, `entity_equipment_updated`, `character_summary`) - layout unchanged

`color_id` today is the dye, else the type's colour (world `build_worn`, `world_runtime_inventory.cpp`). New rule: dye,
else affix colour, else type colour, so observers and the select screen see the affix tint. No field is added: other
players see the tint, never the affix name (the name is in nobody's view but the owner's).
- The login server's `character_summary` builds worn pieces from `hb_world items.color_id` only
  (`loginserver/accounts.cpp`, the equipped loop). It also reads `player_items.color_id` and `affix_id` and, for an
  affix, `affixes.color_id`, and applies the same precedence through one shared helper (E.11).
- Discrepancy found while measuring (pre-existing, reported to the PM): the login server ignores the dye today, so a
  dyed piece shows the type's colour on the select screen while it shows the dye in the world. The helper fixes both.

### W.5 `shop_sold_row` (buy-back, in `shop_open` and `shop_state`) - APPENDED, +18 bytes per row

The affix block (W.1) is appended after `sale_value`, so a buy-back row hovers with the same composed name and tooltip
as the copy that was sold. `max_shop_sold` is 16: +288 bytes per message at most (derived). The buy-back price stays
`sale_value` (HB-0564: what was paid, no markup). Shop wares (`shop_stock_row`) are plain listings and never carry an
affix: shops sell unaffixed items.

### W.6 Cache: `affixes` (structure, id 31) and `loc_affix` (strings, id 32)

Both go above `id_end` in `cache_resource` with the next ids (measured: the last is `map_roster = 30`), world-enter
phase, served by the world server only. `loc_affix` joins `is_localized_cache_resource`'s list. `max_cache_resources`
becomes 32, under the u8 handshake limit. Both are added to `cache_ledger.md`.

As built after F.9 (server, 2026-11-03; supersedes the earlier row with kind, status and ranges): an affix names its
own `item_effects` row, which the `items` resource already carries, so the affix row carries no kind and no values.

`affixes` blob (`serialize_affixes_blob`, little-endian, as the other blobs):

```
u16 row_count, then per row, sorted by id:
  u16 id                       affixes.id
  string internal_name         u16 length + bytes; the loc key entity and the raw fallback
  u8  affix_kind               1 prefix, 2 suffix
  u16 color_id                 the affix's tint; 0 = none
  u16 effect_id                the affix's dedicated item_effects row (an item_effect_cache_row id)
```

- Per row 2 + (2 + name) + 1 + 2 + 2 = 9 bytes + the name (derived). Ten affixes are well under 1 KB.
- `item_classes`, prices, stores and chances stay server-only.
- `items` resource, `item_effect_cache_row` (PM ruling, 2026-11-03): three fields APPENDED to each effect row, for the
  `{chance}`, `{seconds}` and `{status}` placeholders. The row grows from 12 to 20 bytes (derived; a self-test checks
  the size):

  ```
  u16 id, u8 kind, u8 trigger, i32 value_min, i32 value_max      (as before)
  u16 proc_chance        item_effects.proc_chance in TEN-THOUSANDTHS: 1.0000 -> 10000, 0.1300 -> 1300 (the integer the
                         server rolls against); {chance} as a whole percent is proc_chance / 100
  i32 lifetime_seconds   0 = NULL; {seconds}
  u16 status_effect_id   0 = NULL; {status} is that status's loc_status name
  ```

  The effect rows are fixed-length and sit before the item rows in the blob, so an old client cannot read a new blob.
  The blob is content-hashed and the client ships with the server, as for every earlier items-row change.
- `loc_affix`: every `hb_world localization` row in namespace `ns_affix` = `"affix"`: names only
  (`affix.<internal_name>.name`), per locale. `affix.<internal_name>.description` is gone (F.9): an affix's tooltip line
  is its effect's own description (`effect.<kind key>.description`). `ns_affix` is claimed by `loc_affix`, so
  `loc_other` (which takes every unclaimed namespace) stops serving it.
- The name composition keys `item.name.with_prefix` / `item.name.with_suffix` and the tooltip colours are client
  `lang.json` / kit work (plan sect. 8, 10).

### W.7 `attack_event` - APPENDED, +1 byte

New last field `std::uint8_t swing_haste_pct`, after `swing_slow_pct`: the Agile percent this swing applied (E.7),
0 = none. Observers shorten the swing by it with the same shared helper the server uses (`game::hasted_swing_ms`, E.7),
before they stretch by `swing_slow_pct`. The owner gets the event too and adopts it like `swing_slow_pct`
(`adopt_own_swing_slow_pct`), so a client prediction from its own weapon row is corrected by the server's number.
It is set for a melee swing AND a bow shot (user, 2026-11-03: Agile shortens bow attacks too), so observers shorten a
`bow_attack` by it as well (a shot's `swing_slow_pct` stays 0).

### W.8 `world_rules` - APPENDED, +2 bytes

New last field `std::uint16_t attack_swing_floor_ms` (world config `combat.attack_swing_floor_ms`, E.7): the shortest
full swing any haste can reach. The owner predicts its own swing from its weapon row and this floor; observers apply it
to `swing_haste_pct`.

### W.9 Unchanged messages, and when the server resends

- `vitals_update` unchanged: `max_critical_strikes` (u8) already says the cap; it now includes Critical's +N (E.6). The
  server clamps the sum to 255.
- `shop_sell_offers` unchanged: `unit_offer` is computed per copy and now includes the affix's price rule (E.10).
- `combat_stats` unchanged: the totals the server sends now include affix kinds 15-22 (E.3).
- A `/reload` that changes `affixes` or `affix_tiers` rebuilds the `affixes` blob (cache_update push) and resends the
  `inventory_update` of every entered session that holds an affixed copy, so values and `unit_value` stay true (D10).
  A city tax change resends the snapshots of sessions holding an affixed copy for the same reason (`unit_value` is after
  tax). The ground and buy-back views refresh on their next send.

### W.9a Order: the cache before any message naming an affix (client objection 2)

- World entry: `affixes` and `loc_affix` are world-enter resources, so the cache ledger and sync run BEFORE
  `world_enter_request` and the bytes land before `world_enter_response` (`cache_ledger.md` sect. 2, the
  `begin_world_entry` order; `in_game_screen.cpp`, "the item and creature caches still land before
  world_enter_response"). The first `inventory_update`, ground stream-in and buy-back list all follow entry, so every
  affix id they carry is already in the cache.
- `/reload`: the server pushes the rebuilt `affixes` / `loc_affix` `cache_update` FIRST, then the W.9 resends, on the
  same connection, so the update is applied before any message naming a new id (the `script_strings` rule).
- Belt and braces on the client: names and tooltips resolve from the cache at draw time, never baked at receive, so an
  id that is unknown for a frame shows the bare item name and corrects itself once the slice lands. An unknown
  `affix_id` is not an error.

### W.9b GM held-item list (`chat_value_options`) - APPENDED, entry 9 -> 11 bytes (client objection 1)

Each entry `{u32 item_id, u32 quantity, u8 flags}` gains a trailing `u16 affix_id`, so the `/removeitem` style palette
shows "Poisonous Dagger". Entries group by `(item_id, affix_id)`, not `item_id` alone, so a plain dagger and a Poisonous
dagger list apart. `chat_value_entry_wire_size` 9 -> 11; the bound stays `max_inventory_items` (927 x 11 + 7 bytes fits
the frame, derived). The equip-requirement `action_notice`s stay type-only (they name the item type).

### W.10 Bundling and rate (`coding_standards/wire-data-logging.md` sect. 11)

No new message. Every addition rides an existing message at its existing rate: the inventory snapshot is already one
bundle per change, owner-only; the buy-back list is one message per change; `attack_event` grows 1 byte per swing to
observers; `ground_item_appeared` grows 2 bytes per stream-in. No new high-rate message, so no stress test is due.
The chat-command blob is unchanged in size (W.11 flags byte).

### W.11 Chat-command blob (`chat_commands`, id 19) - one byte reinterpreted

Per parameter, the `u8 is_optional` byte becomes `u8 flags` (same position, same size):
- bit 0 `optional` (today's `is_optional`),
- bit 1 `value_optional`: a `--<name>` of this value parameter may stand alone (E.14),
- bit 2 `flag_only`: the parameter is reachable only as `--<name>`; plain words never bind to it (E.14).

`chat_value_kind` gains `affix_spec = 11` (`last_chat_value_kind` 10 -> 11). The parser is ONE shared function both
sides run (`shared/game/chat_command_parse.cpp`), so both sides must deploy together; an old client would read bit 1 /
bit 2 harmlessly, but its `last_chat_value_kind` is 10, so the `affix_spec` row makes it refuse the whole commands
blob: a GM on an old client loses every chat command until updated. Source columns: S.10 Q11 (E.14 asks for them this phase).

### W.12 Questions for the client agent

1. W.2: do you accept resolved i32 values plus `unit_value` on every row, with `color_id` kept as the dye and the tint
   resolved client-side (dye > affix > type)? Or do you want the server to send the resolved tint in a new field?
2. W.3: does any client surface show a ground item's tooltip or values (hover, pickup preview)? If yes, the ground
   message needs the four values too (+16 bytes).
3. W.6: is the whole range per value enough for the tooltip, or does any client surface need each tier's bands?
4. W.6: which client code composes item names today (bag, worn doll, ground label, shop, mail, chat item links, the
   `/createitem` palette)? Each needs the affix id to compose; tell us of any surface that gets an item from a message
   this section does not list.
5. W.7: the swing animation: can the owner's and the observers' attack animations be shortened by a percent (all frames
   evenly), as HB-0775 stretches the wind-up? If the animation can only stretch the wind-up, say so before E.7 is
   built.
6. W.2 / E.9: the tooltip damage line of a weapon with `weapon_damage_bonus`: will you show the type's range plus v1
   (shared `game::affixed_damage_range`), and the max durability from the row (already per copy)?
7. W.11: the parser and blob are shared code. Who edits `shared/game/chat_command_parse.*` - the server (the brief's
   area for shared code serving the servers) with the client consuming it, or the client? Server proposes: server.
8. Mana save prediction: the spell book sums `item_text::mana_save_pct(effect_ids)`; an affixed staff adds its
   kind-4 `affix_value1`. Agreed?

## E - effects and rolls (server)

Status: PROPOSED by server 2026-11-03, not agreed, nothing built. Code citations are file names with the function
(measured 2026-11-03).

### E.1 Shared header and the kind contracts

`shared/game/affix.h` (S.1; the server writes it in step 0 with S.1's names and values, answering S.10 Q1). It also
holds `affix_item_class_of` (E.2), `affix_value_at` (E.5), `hasted_swing_ms` (E.7) and `affix_color_of` (E.11). The new
kinds are appended to `item_effect` in `shared/game/item.h`, `item_effect_last` moves to 31, `item_effect_kinds` and
`item_effect_key` gain them.

The kinds an affix may carry (`affix_effect_kinds`), each with its one trigger and the classes it acts on:

| kind | name | trigger | acts on | v1 | v2 | v3 | v4 |
|---|---|---|---|---|---|---|---|
| 4 | `mana_save` (existing) | on_cast | weapon | % less mana (summed with gear, capped 80, `caster_gear.h`) | - | - | - |
| 15 | `hit_ratio_bonus` (existing) | on_equip | any | + hit points | - | - | - |
| 16 | `dodge_bonus` (existing) | on_equip | armor (ignored on a shield, HB-0770) | + dodge points | - | - | - |
| 17 | `defense_bonus` (existing) | on_equip | armor, shield | + flat defense on that piece | - | - | - |
| 18 | `defense_percent_bonus` (existing) | on_equip | armor, shield | + % of that piece's defense (D12) | - | - | - |
| 19 | `physical_absorb` (existing) | on_equip | any | % absorbed, under the shared absorb cap | - | - | - |
| 20 | `critical_damage_bonus` (existing) | on_equip | weapon | + % on a critical's damage | - | - | - |
| 21 | `block_chance_bonus` (existing) | on_equip | shield | + block points | - | - | - |
| 22 | `block_chance_percent_bonus` (existing) | on_equip | shield | + % on the base block | - | - | - |
| 27 | `weapon_damage_bonus` | on_equip | weapon | + flat damage on the weapon's min AND max | - | - | - |
| 28 | `poison_on_hit` | on_attack | weapon | chance % (1-100) | seconds (>= 1) | tick min (>= 1) | tick max (>= v3) |
| 29 | `critical_strike_capacity` | on_equip | weapon | + max critical strikes (>= 1) | - | - | - |
| 30 | `attack_speed_percent` | on_equip | weapon | + % attack speed (1-99) | - | - | - |
| 31 | `durability_percent` | on_equip | weapon, armor, shield | + % max durability of this copy | - | - | - |

Answers to S.10 Q2: the numbers 27-31 as S.1 has them; Ancient is FLAT (one `weapon_damage_bonus` kind, a higher band
than Sharp), no 32nd kind. Q3: Mana Converting and Righteous are deferred, agreed. The existing kinds 15-22 as affixes
need no new combat code beyond the resolver (E.3).

### E.2 Item classes (S.10 Q4)

**Amended 2026-11-03 (user: "Melee weapons only. We will author poison dipped arrows later ... Bows are a tricky
situation so those can be handled in a separate path"):** a new class `ranged = 8` (a weapon naming an ammo sub-type);
`weapon = 1` now means melee only. Every weapon-class kind admits `weapon | ranged` EXCEPT `poison_on_hit`, which is
`weapon` only, so Poisonous is refused on a bow at load (store entry on a bow item = fault), in `/createitem`, and never
rolls there. Seeds in 0190: Poisonous `item_classes = 1`, the other weapon affixes `9`. Bow poison is a future arrow
effect, not an affix.

`affix_item_class_of(item)` in `affix.h`, from the definition: `item_type` 1 weapon -> weapon; `item_type` 2 with
`item_sub_type` 2 -> shield; any other `item_type` 2 whose `equip_position` is not the neck -> armor; everything else
(clothing 5, accessories 9, the neck pendants of type 2, tools, stackables) -> none. Pendants are jewellery, not armor,
under D7 ("weapons ... armor ... (shield included)"), so they are excluded; this is a PM / user call if a pendant
should roll (flagged in the report). S.4's CHECK (types 1 and 2, `max_stack = 1`) stands; the pendant case is a server
boot fault, since a row CHECK cannot read the equip position.

### E.3 One resolver for every reader

`item_service` gains `resolved_effects(const inventory_item&)` -> up to five `resolved_effect { kind, trigger, named,
values[4] }`: the type's `effect_id1..4` (values = value_min, value_max, 0, 0, as today) plus the affix's (values = the
copy's resolved values, E.5). Every reader moves to it:
- the worn combat profile loop (`world_runtime_combat.cpp`, today `effect->value_min` per `def->effect_ids`): reads v1;
- the caster gear sum (`world_runtime_casting.cpp`, `add_mana_save_pct`): an affixed staff adds its v1;
- the on_attack path (`on_attack_staff_of` / `on_attack_effect_of`): a weapon whose resolved effects hold kind 12 casts
  as today; kind 28 is handled by E.8, never as a cast;
- the critical cap (E.6), the swing (E.7), the damage roll and max durability (E.9).
A broken copy (`max_durability > 0` and `current_durability == 0`) gives nothing, affix included, as today. The
session caches its worn weapon's affix numbers (`worn_affix` on `client_session`: damage bonus, haste, critical bonus,
poison) and refreshes them at every point the worn profile is rebuilt (equip, unequip, break, repair, load, reload), so
the per-swing and per-tick paths do not walk the bag.

### E.4 The roll (plan sect. 5; user rules, 2026-11-03)

`roll_affix(entries, item, rng) -> std::optional<item_affix_roll>`, pure, in the server item service, self-tested.
1. Load (once): each entry's `roll_chance` read as a double and converted to ten-thousandths, rounded to nearest
   (0.2500 -> 2500; S.10 Q7 agreed). Entries whose affix's `item_classes` does not admit the item are left out (only a
   `--store <id>` naming another item's store meets one; E.14).
2. Order: chance ascending; equal chances BELOW 10000 order by `price_multiplier_pct` descending (the plan's "value
   multiplier"), then affix id ascending. Entries at 0 never roll and are skipped.
3. Walk the entries below 10000 in that order: each draws its own r in [1, 10000] and succeeds when r <= its chance. The
   first success is the affix; nothing after it rolls.
4. All of them failed, and there are entries at exactly 10000: ONE pool, rolled last, picks one member uniformly
   (`rng.range(0, n - 1)` over the pool ordered by id). It always succeeds.
5. No success and no pool: no affix (a normal outcome).
6. The affix: pick a tier by weight (`rng.range(1, sum)` over tiers ordered by tier), then a position per value
   `rng.range(0, 10000)` for all four values, used or not, so a later band widening spreads every copy (D10).
Integers only; no float compare. Self-test: S.9's store gives the S.9 effective chances within tolerance over a
seeded 1,000,000-roll run; a 1.0 pool of three gives ~1/3 each and none 0%; a store of only 0 entries gives none.

### E.5 Values from positions, and positions from explicit values

- `affix_value_at(low, high, position)` = `low + (int64(high - low) * position + 5000) / 10000` (round half up; high >=
  low per S.3). A fixed band returns low whatever the position.
- The tier used is the stored tier, or, if that tier is gone, the affix's highest remaining tier (logged once per copy
  at load, S.7).
- `/createitem --affix <id>:<v1>,...` (E.14): the server picks the LOWEST tier whose bands hold every given value, then
  each given value's position `round((v - low) x 10000 / (high - low))` (0 for a fixed band); values not given get a
  rolled position. The server re-derives each value from its position and refuses (`fail.affix_value`) if it does not
  round-trip. A band wider than 10000 cannot represent every integer. Ask to S: a row CHECK `value<n>_high -
  value<n>_low <= affix_position_max` per value, so every authored integer round-trips (objection O4 in the report).

### E.6 Critical: max + N (plan sect. 7.2)

- `critical_strike_cap(const client_session&)` replaces `critical_strike_cap(int level)` (`world_runtime_leveling.cpp`):
  the level cap (or `cap_override`) + the worn, unbroken weapon's kind-29 v1 (`worn_affix`), clamped to 255 (the u8 on
  `vitals_update`). Every caller (regen, `send_player_vitals`, world enter) uses it.
- **Equip grants nothing**: the count is kept; `regen_critical_strikes` adds one per `critical_strike_regen_seconds` up
  to the new cap. The equip path never writes `next_critical_strike_seconds`, so a swap hands no instant strike.
- **Unequip and break clamp at once**: the equip / unequip / break paths call one `clamp_critical_strikes(session)` (the
  clamp in `regen_critical_strikes`, lifted out) and send vitals when the count or cap moved, so no swing spends above
  the new cap between ticks. The regen keeps its own clamp, which also covers a rebalance lowering N.
- **Swap A (+2) -> B (+2)**: same cap, nothing changes. Swap to plain: clamp.
- **World enter**: today the persisted `critical_strikes` is clamped BEFORE the bag loads (`world_runtime_sessions.cpp`,
  "Critical strikes (HB-0424)" block, then "Owned items"). It moves after the bag and the worn cache are built, or a
  relog loses the +N strikes.
- `critical_strikes_unlimited`: the pool equals the new cap. HB-0774's mastery gate is unchanged.
- Self-tests: equip -> count unchanged, cap +N; regen reaches cap + N at the normal rate; unequip -> clamped; A -> B ->
  no gain and the timer unchanged; relog with +N held -> kept.
- As built: `unequip_item` is static (the erase funnel calls it), so it sets `client_session::critical_strikes_stale`
  and `settle_critical_strikes()` clamps on the same 2 ms poll, after `settle_spell_grants`. A `displaced` or
  `load_fixup` unequip sets no flag; the equip clamps at its end. Relog is covered by the moved world-entry clamp, not
  by a self-test.

### E.7 Agile: attack speed (plan sect. 7.3)

- `hasted_swing_ms(swing_ms, haste_pct, floor_ms)` = `max(floor_ms, swing_ms x (100 - haste_pct) / 100)`, shared, one
  integer rounding (floor). `player_swing_seconds` takes the session's haste (`worn_affix`, kind 30 v1) and hastes the
  full swing FIRST, then the STR slow (HB-0775) stretches it, then statuses (`speed_scale`) scale it. The swing floor
  and the impact delay follow, since both derive from `player_swing_seconds`.
- New world config `combat.attack_swing_floor_ms` (worldserver json, `world_config.cpp` key with range and [live]),
  sent in `world_rules` (W.8). Proposed default 300 ms (half the 600 ms swing), a PM / user value. A rebalanced band
  can then never reach 0.
- Haste applies to melee swings AND bow shots (user, 2026-11-03), with the same 300 ms floor for both. Measured: a shot
  is gated by the same swing floor in `handle_attack_request` (`player_swing_floor_seconds`; a bow's slow is 0), so
  the haste of the worn weapon (sword or bow) feeds that one gate. A resource strike is never hasted (it is never
  slowed either).
- `attack_event.swing_haste_pct` carries the applied haste (W.7). Self-tests: 600 ms at 10% = 540; at 60% with floor
  300 = 300; haste then STR slow ordering; the swing floor shortens with it.

### E.8 Poisonous: chance, duration, damage range (plan sect. 7.4)

- On each LANDED melee hit (`attack_hit_landed`; not missed, evaded, dodged or blocked) that did not kill, by a swung
  unbroken weapon with kind 28: draw r in [1, 100]; r <= v1 applies the affix's `status_effect_id` to the target
  (creature or player) through `apply_status` with magnitude = v4, duration = v2 x 1000 ms, tick = the status row's own
  interval, source = the attacker. `apply_status` already refuses an invulnerable creature and an exclusive rival, and
  the status row's `reapply_policy` decides a re-poison (1999 never re-poisoned).
- `active_status` gains `int magnitude_min` (default `status_tick_roll_min`, 1), set to max(1, v3) by this path. The
  tick (`world_runtime_statuses.cpp`, the `m_roll.range(status_tick_roll_min, live.magnitude)` line) rolls
  `[magnitude_min, magnitude]`. Reapply carries `magnitude_min` with whichever application keeps the magnitude
  (overwrite: the arrival's; refresh / stack: the original's; strongest: the winner's). Statuses are not persisted
  (measured: no status table in hb_player), so no column is needed. Every existing poison is unchanged (min 1).
- Discrepancy with the plan (sect. 7.4 says "the row's `status_tick_roll_min`"): measured, `status_tick_roll_min` is one
  global constant (`shared/game/spell_magnitude.h`, 1), not a per-row column. The default above is that constant.
- Resistance: the target's existing status defences apply as they do for a poison spell's status (no new resist rule
  in this phase). As built: no immunity check at landing; the ticks are scaled by the victim's wards, as a spell's.
- As built: an `item_effects` row of kind 28 is a load fault (it never applies): only an affix tier holds four values.
- Self-tests: chance 100 always applies, 0-chance never; a tick never rolls below v3; reapply under each policy keeps
  the right min; a kill applies nothing.

### E.9 Damage, durability and the base-stat kinds (D12)

- Kind 27: the swung weapon's roll range becomes `[damage_min + v1, damage_max + v1]` (melee roll in
  `world_runtime_combat.cpp`, and the bow roll for a bow). One shared `game::affixed_damage_range` so the tooltip
  matches.
- Kind 31: a copy's max durability = `def.max_durability x (100 + v1) / 100`, floor, clamped to 65535; 0 stays
  indestructible. One helper `copy_max_durability(def, affix)` replaces every `max_durability = def.max_durability` site
  (measured: world enter `world_runtime_sessions.cpp`, bag return `world_runtime_inventory.cpp`, mail
  `world_runtime_mail.cpp` x3, content reload `world_runtime_content.cpp`). A new copy starts full at its copy max; a
  rebalance that lowers it clamps `current_durability` (the reload path already does that for a type change).
- Kinds 17 / 18 already act on the piece that carries them, so a defense affix scales only its own piece.

### E.10 Price (D11; taxes stay invisible)

- `copy_value(def, affix)` = `def.value x price_multiplier_pct / 100 + price_flat` (int64, saturated to int). Every
  read of `def.value` for a COPY uses it: the sale quote and payout (`shop_sale_unit_offer` inputs), the repair price
  (`cost_of` in the repair handler, today `taxed_sell_price(*def)`), and the row's `unit_value` (W.2). A new
  `taxed_copy_value(def, item)` = `after_city_tax(copy_value, tax)` sits beside `taxed_sell_price`.
- Buy-back charges the stored `sale_value` (HB-0564); the treasury split is unchanged. Shop listings are plain.
- The client prices exactly what the server charges: the sale is the server's `unit_offer`; the repair is
  `shop_repair_cost(cur, max, unit_value, rates)` on both sides. S.10 Q9: `price_multiplier_pct >= 100` is enough.

### E.11 Tint precedence (plan sect. 9)

One shared `affix_color_of(dye, affix_color, type_color)` -> dye if non-zero, else affix colour if non-zero, else
type colour. Server uses it for `worn_item.color_id` (world `build_worn`, login `character_summary`) and, without the
type step, for `ground_item_appeared.color_id`. The client uses it for its own rows (W.2). The dye itself
(`player_items.color_id`) is never overwritten by the affix; washing a dye (0) shows the affix tint again.

### E.12 Persistence and every transfer path (S.5; S.10 Q5, Q6 agreed)

`game::item_affix_roll { affix_id, tier, std::array<int, 4> positions }` (in `affix.h`), optional on the server's
in-memory copy beside the wire row. Each path reads or writes all six columns together, through one field-map helper
(`affix_columns(roll)` -> the six values or six NULLs), in the same write unit as the row it rides:
- `player_items`: mint (`give_item` / `mint_item_rows`), world enter load, pickup (from `ground_items`), buy-back (from
  `buyback_history`), mail send / take / return (location moves on the same row: nothing to copy), storage moves (same
  row).
- `ground_items`: drop (a new `ground_instance_id`: the six are copied), ground load at boot.
- `buyback_history`: sell (copied), buy-back (copied back, the history row consumed).
- `chat_command_log_items`: `affix_id` (S.5, no key).
An affixed copy never stacks: `give_item` mints one row per copy when `amount > 1` and never tops up an affixed row.
Boot faults, in addition to S.7: an affix id above 65535 (W.1); an item with a store whose class (E.2) is none or whose
`max_stack != 1`; a store entry whose affix does not admit EVERY item that references the store (S.7's first bullet
reads "one of"; the plan's sect. 4.3 means every one); kind 28 values outside E.1's ranges or `value3_high >
value4_low`; kind 30 `value1_high >= 100`; an affix whose trigger is not its kind's (E.1). A faulted affix is not
loaded; a copy that names it loads plain in memory (its columns are kept in the database) and is logged.

### E.13 Cache build (server side of W.6)

The world server's content load builds the `affixes` blob from `affixes` + `affix_tiers` (range = min low, max high
per value over the tiers) and `loc_affix` from `localization` namespace `affix`. `/reload` of affixes rebuilds both
and runs W.9's resend. The localization check (`check_server_lang_keys.py`, PM tooling) should learn that every affix
has `.name` and `.description` (plan sect. 12 Forge check).

### E.14 `/createitem` and the parser (plan sect. 11)

Parameters (role 50, as the command; positions after the existing 0 item, 1 amount, 2 player, 3 force):

| pos | name | kind | flags | meaning |
|---|---|---|---|---|
| 4 | `store` | 2 unsigned_integer | optional, value_optional, flag_only | `--store` = the item's own store; `--store <id>` = that store |
| 5 | `affix` | 11 affix_spec | optional, flag_only | `--affix <id or name>[:<v1>,<v2>,...]` |
| 6 | `tier` | 2 unsigned_integer | optional, flag_only | with `--affix`: that tier instead of a weighted pick |

`--store` takes a numeric id only (the brief's `--store [id]`), which makes the optional value unambiguous: a following
number is the store, anything else is not consumed. An unconsumed word still binds to the next plain slot in order,
so `/createitem dagger --store Bob` puts Bob in amount (`bad_value`, as `/createitem dagger Bob` already does); the
player is named: `/createitem dagger --store --player Bob` (PM ruling 2026-11-03, review A finding 1).
An amount goes before the flag or as `--amount`: `/createitem dagger --store 3` reads 3 as the store. The parameter
description says so.

Parser changes (`shared/game/chat_command_parse.{h,cpp}`):
1. `chat_command_parameter_def` gains `value_optional` and `flag_only` (bools; blob bits 1 and 2, W.11).
2. `read_chat_words`: after `--<name>` of a `value_optional` parameter, the next word is its `flag_value` only when it
   is not dash-shaped (`is_chat_flag`) and passes the parameter's value-kind check; otherwise the flag stands alone.
3. `validate_chat_command`: a `value_optional` flag with no value word is present with `has_value = false` (a new
   `parsed_argument` field, default true) instead of `bad_value`. A `flag_only` parameter is skipped when plain words
   bind (so a fourth plain word is `too_many_arguments`, never a store).
4. `affix_spec`: `<ref>[:<int>(,<int>){0,3}]`, where `<ref>` is the `item_ref` shape (digits, or a lowercase internal
   name) and each int fits i32 (optional '-'); no spaces. Shape only; meaning is the command's. `parsed_argument.text`
   keeps it raw.
5. Self-tests in the parser's own test: `--store` alone, `--store 3`, `--store Bob`, `--store --force`, `--store`
   last, `--affix sharp`, `--affix poisonous:30,8,2,6`, `--affix a:1,2,3,4,5` refused, a fourth plain word refused.
S.10 Q11: the two flag columns (`is_value_optional`, plus `is_flag_only`) and `value_kind` 11 belong to THIS phase,
with the parser and `/createitem`, since the brief puts `/createitem` in phase 1.

Command rules, in order (all GM text keys under `chatcmd.item_create.*`; the args are raw internal names, as the
existing notices):

| check | notice | args |
|---|---|---|
| `--store` and `--affix` both | `fail.store_and_affix` "Use --store or --affix, not both." | - |
| `--tier` without `--affix` | `fail.tier_without_affix` "--tier needs --affix." | - |
| item not a weapon, armor or shield (E.2), or stacks | `fail.item_class` "{0} is not a weapon, armor or shield, so it cannot carry an affix." | item |
| bare `--store`, item has none | `fail.no_store` "{0} has no affix store. Name one: --store <id>." | item |
| `--store <id>` unknown | `fail.store` "{0} is not an affix store." | id |
| store has no entry the item admits | `fail.store_item` "No affix in store {0} can go on {1}." | store, item |
| `--affix` unknown | `fail.affix` "{0} is not an affix." | ref |
| affix's classes exclude the item | `fail.affix_item` "{0} cannot go on {1}." | affix, item |
| `--tier` past the last | `fail.tier` "{0} has {1} tiers." | affix, count |
| more values than the kind uses | `fail.affix_values` "{0} takes {1} values." | affix, count |
| a value outside the range (whole range, or the `--tier` tier's band) | `fail.affix_value` "{0}: {1} is outside {2}-{3}." | affix, value, low, high |

Success (each copy rolled or placed separately, one row each):
- `--affix`: `ok_affix` "Created {0} {1} ({2}) for {3}." (amount, item, affix, player).
- `--store`, every copy plain: `ok_no_affix` "Created {0} {1} for {2}; no affix rolled." (amount, item, player).
- `--store`, at least one affixed: `ok_store` "Created {0} {1} for {3}; {2} rolled an affix." (amount, item, affixed
  count, player). With amount 1 and an affix, `ok_affix` names it instead.
- A partial grant keeps the existing `partial` notice (it already uses all five arguments).
- No `--store` and no `--affix`: exactly today's behaviour, no roll (D4).
These keys are `hb_world localization` rows (sql's 0191) in namespace `chatcmd`, served in `loc_chat_command`.

### E.15 Server work order (after both contracts are agreed)

0. `shared/game/affix.h`, the `item_effect` kinds, the wire structs and blob (W), the parser (E.14), with round-trip
   self-tests: lands first as the contract both sides compile against.
1. Load and boot faults (E.12), the resolver (E.3), the roll (E.4) and values (E.5), the cache build (E.13).
2. Persistence on every path (E.12), price (E.10), tint (E.11), durability (E.9).
3. Combat: damage (E.9), Critical (E.6), Agile (E.7), Poisonous (E.8).
4. `/createitem` (E.14).
Each step's code requires S.8's model change and `0190` (step 1), `0191` (step 4).

## C - client (client agent)

Status: PROPOSED by client 2026-11-03 from the client code as it stands (file:line measured the same day); not built. W
is accepted as written, with the objections in C.3. Nothing here changes S, W or E.

### C.1 Answers to W.12

1. **Accepted.** Resolved i32 values plus `unit_value`, `color_id` stays the dye. The client already keeps the dye apart
   from the tint (`panel_item.color_id` feeds the dye-target test, `in_game_screen_items.cpp:598`), so no new tint field
   is wanted. The client adds `panel_item.tint_id` (resolved once per snapshot: dye > affix `color_id` > type, via a new
   `item_art::color_of_copy`) and the draw sites read it (C.2).
2. **No.** A ground item has no tooltip. `is_hovering_ground_item` (`in_game_screen_interaction.cpp:212`) only swaps the
   cursor, and the Alt label (`in_game_screen_overlays.cpp:152`) shows the name, so `ground_item_appeared` needs only
   `affix_id` (W.3). A pickup preview does not exist; if one is ever built it asks for the values then.
3. **The whole range is enough.** The tooltip needs only "rolled (low-high)" (D9); nothing reads a tier band.
4. **Name sites: 28 `item_text::display_name` call sites in `src/client`; 12 name an item COPY and need the affix** (C.2).
   The other 16 name a TYPE (recipes, ingredients, fish, dyes, set pieces, statistics, chat palette) and stay as they are.
5. **Yes, evenly.** `entity::advance(step, action_time_scale)` (`shared/game/entity.cpp:179`) scales the action and
   animation clocks together, and `player::set_attack_swing_seconds` re-times the swing per instance (`player.h:69`;
   called per remote at `in_game_screen_network.cpp:567`). HB-0775 stretches only the wind-up
   (`advance_player`, `in_game_screen_interaction.cpp:808`). Agile sets the instance's swing period to
   `game::hasted_swing_ms` first, then the existing STR stretch runs on top, which is E.7's order. One client change:
   `advance_player`, `swing_wind_up_extra_seconds` and `own_release_seconds` read the global `m_attack_swing_seconds`
   (`in_game_screen_interaction.cpp:826`, `:788`); they take the instance's hasted seconds instead. The impact delay and
   hit sound sync (`:890-894`, `in_game_screen_audio.cpp:286`) follow from the same number.
6. **Yes.** The Damage row shows `game::affixed_damage_range` (type range + kind 27 v1), with the affix line saying
   "Adds N damage". Durability reads the row's `max_durability`, already per copy (`in_game_screen_network.cpp:1437`).
7. **The server edits `chat_command_parse.{h,cpp}`** (it validates with it and builds the blob; client-only shared edits
   are the client's, this is not). The client consumes it and edits its own users: the blob read in `content_cache.cpp`
   (flags byte), `chat_command_input.cpp` (the "value flag waiting for its value" cut at `:207-217` must treat a
   `value_optional` flag as complete; `value_candidates` at `:256-260` gains `affix_spec`), `ui_command_palette.cpp:38-44`
   (bracket and `--` label for `flag_only` / `value_optional`) and the provider at `in_game_screen.cpp:224`. All in the
   same change set as the parser.
8. **Yes.** `worn_mana_save_pct` (`in_game_screen_spell_book.cpp:147`) adds the worn, unbroken affixed piece's `mana_save`
   v1 beside `item_text::mana_save_pct(effect_ids)`, into the same `add_mana_save_pct` fold. The kind comes from the
   `affixes` cache row.

### C.2 Client work list

**Cache.** `cache_resource::affixes = 31` and `loc_affix = 32` (the name switch at `content_cache.cpp:103`, the blob parse,
`content_cache::affix_of(id)`), world-enter phase. `loc_affix` joins the localization slices, so
`localization().resolve(ns_affix, internal_name, field_name, internal_name)` returns the name, raw until delivered. The
tooltip cache key (`inventory_panel.cpp:346`) adds `affixes`, `loc_affix` and `loc_status` to `generation_of`, so a `/reload`
push rebuilds a visible tooltip.

**Data on the item.** `panel_item` gains `affix_id`, `affix_values[4]`, `unit_value`, `tint_id`; `ground_item` gains
`affix_id`. One helper `apply_affix_block(panel_item&, wire row)` fills them for every builder of a panel_item from a wire
row: the bag snapshot (`in_game_screen_network.cpp:1426`), mail (`in_game_screen_mail.cpp:133`) and the buy-back rows.
Shop wares stay plain.

**Name composition.** One `item_text::instance_name(content, internal_name, affix_id)`: the type name, then the affix
name (raw `internal_name` fallback) through `lang.json` `item.name.with_prefix` ("{prefix} {name}") or
`item.name.with_suffix` ("{name} {suffix}"; the suffix text already carries "of"). Both server texts go in as data and are
escaped for rich text. The 12 copy sites:
- `inventory_panel.cpp:357` (tooltip title: bag, worn, shop, buy-back, mail, path choice);
- `ui_item_row.cpp:121` (shop and mail rows);
- `shop_confirm_dialog.cpp:107`; `shop_dialog.cpp:763` and `:1131` (repair);
- `in_game_screen_items.cpp:312` (drop prompt); `in_game_screen.cpp:1015` (cooldown notice);
- `in_game_screen.cpp:1320` (pickup feed: the ground item's `affix_id` captured with `m_pending_pickup_name`,
  `in_game_screen_interaction.cpp:386`); `in_game_screen_overlays.cpp:201` (ground label);
- bridge labels `inventory_dialog.cpp:705`, `character_sheet_dialog.cpp:1209`, `alchemy_dialog.cpp:998`; the bridge item
  rows (`in_game_screen_agent.cpp:1451`) also report `affix_id` and the values (`DEF_CLAUDE_TESTING`).
A grep gate after the change: no `display_name(` on a `panel_item` / ground item outside `instance_name`.

**Tooltip lines.** After the type's effect rows (`add_effect_rows`, `inventory_panel.cpp:187`), one affix line:
`item_text::affix_markup` takes the cached `loc_affix` description, escapes it, and fills `{value1}`..`{value4}` with the
copy's value in the existing bold effect figure style, followed by the range through lang key
`item.tooltip.value.range` (`{value} ({low}-{high})`, from the `affixes` cache range; a one-number range shows alone).
`{status}` takes the status's `loc_status` name (`status_effect_of`). The "<trigger>:" lead and the line colour
(`ui_colors::tooltip_effect`) reuse `effect_markup`'s tail, which is lifted into one shared helper rather than copied.
The Damage row uses the affixed range (C.1 q6). All new text keys go into `lang.json` in the same change.

**Tint.** `item_art::color_of_copy(content, item_id, dye, affix_id)`: dye, else the affix `color_id`, else the type
(extends `color_of_piece`, `item_art.cpp:44`). Worn and ground colours arrive resolved (W.3, W.4) and keep
`color_of_piece`. The bag-row sites switch to `tint_id`: `inventory_dialog.cpp:189`/`:572` (drag payload),
`character_sheet_dialog.cpp:415/501/628`, `portrait.cpp:110`, `drag_broker.cpp:132`, `in_game_screen.cpp:1445`.
`panel_item.color_id` remains the dye for the dye-target test.

**Repair and price.** `shop_repair_cost(cur, max, price, rates)` reads `unit_value` when it is non-zero, else
`sell_price` (`in_game_screen_shop.cpp:240`, `shop_dialog.cpp:397`). One accessor `panel_item::repair_value()`. The sale
line still uses the server's `unit_offer`.

**Combat feel.** Agile (C.1 q5), also `attack_event.swing_haste_pct` stored on the remote beside `swing_slow_pct`
(`in_game_screen_network.cpp:865`) and `adopt_own_*` for the owner; `world_rules.attack_swing_floor_ms` into the
prediction. The ranged gate exempts a bow from the slow only: haste applies to bow shots too (user, 2026-11-03; W.7),
with the same floor. Critical's cap comes from
`vitals_update` unchanged.

**Chat command input.** C.1 q7; affix candidates for `affix_spec` come from the `affixes` cache (name + id).

**UI kit.** No new kit piece. Reused: `rich_text` (escape, template), the tooltip `row_kind::line` and `ui_colors`
(`tooltip_effect`), `item_text::filled` value figure, the `lang::inject` placeholders, `appearance::item_color`. Client
self-tests cover name composition, the range display, `color_of_copy` precedence and repair from `unit_value`.

### C.3 Objections and notes on W

1. **W misses two surfaces (not blocking).** The `chat_value_response` held-item list (GM item pickers,
   `in_game_screen.cpp:3921`) and the equip-requirement notices (`cached_item_name`, `in_game_screen.cpp:929/979`) carry
   only an `item_id`, so they name the bare type. The client accepts that. If the server wants the held list to show the
   affix, `chat_value_entry` needs an `affix_id` (u16).
2. **W.9 ordering.** The `affixes` / `loc_affix` slices must be delivered before the first inventory snapshot, or a
   tooltip shows the raw internal name until the cache arrives (it rebuilds on the generation change; no fault).
3. **W.6 `affixes` blob** carries `item_classes` and `trigger`, which the client does not read; harmless, kept for
   one shape. The client reads `affix_kind`, `effect_kind`, `color_id`, `status_effect_id` and the four ranges.
4. **E.7 (superseded, PM 2026-11-03, review B finding 13):** the old "Agile on a bow does nothing" predates the user's
   ruling that Agile shortens bow shots. The client exempts a bow from the slow (`own_swing_slow_pct`, `:769`) but NOT
   from haste; the server sends `swing_haste_pct` on shots.
5. **No objection** to the 53-byte row, `unit_value`, the `swing_haste_pct` byte or the `world_rules` floor.
