# Item affixes (prefix / suffix) - plan, no code written

Status: DESIGN 2026-11-03, no code or migrations. Ticket: to be filed (sect. 12). User request 2026-11-03: "the
original game had a specific prefix and suffix system - lets analyze that into a ticket and see if we can work on
modernizing it and making it configurable with data points". User direction folded in the same day: affix STORES on
the item type, `/createitem --store [id]` / `--affix <id>` (mutually exclusive), one name key and one description
key per affix, the name key's kind decides front or back.

Contents: 1 what 1999 did - 2 what we have - 3 the model - 4 rolling - 5 per-instance storage - 6 effects -
7 names - 8 tooltip - 9 /createitem - 10 tooling, wire, cache, wiki - 11 open questions - 12 ticket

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
**"Agile" was 1999's attack-speed affix** (one speed step faster), which matters for Light (sect. 11 Q2).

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

## 3. The model (hb_world, all integer ids)

### 3.1 `affixes` - the catalog

One row = one affix = exactly ONE effect (one kind, one trigger, its named references, up to four rolled values),
one name key, one description key. A 1999 two-effect affix (Ancient: damage + durability) becomes two affixes or
keeps one effect; keeping one effect per affix keeps the name, the template and the roll one-to-one.

| column | meaning |
|---|---|
| `id` | key, >= 1 |
| `internal_name` | lowercase snake_case, unique; the localization entity (`affix.<internal_name>.name` / `.description`) |
| `affix_kind` | 1 prefix, 2 suffix (new enum `game::affix_kind`) |
| `effect_kind` | a `game::item_effect` (existing or new, sect. 6) |
| `trigger_type` | a `game::effect_trigger` |
| `spell_id`, `status_effect_id` | named references, NULL when unused (as `item_effects`) |
| `name_order` | sort key inside its kind for name composition (sect. 7); ties break by id |
| `exclusive_group` | 0 = none; two affixes of one non-zero group never sit on one item (Sharp vs Ancient) |

### 3.2 `affix_tiers` - the value bands

At least one tier per affix. A tier is a weight and four `[low, high]` bands; `low = high` is a fixed value; an
unused value is 0/0. Tiers reproduce the 1999 13-step curve where wanted, or one tier gives a flat uniform band.

| column | meaning |
|---|---|
| `affix_id`, `tier` | key (tier 1..n) |
| `weight` | >= 1, relative pick chance among this affix's tiers |
| `value1_low` .. `value4_high` | the bands; CHECK `low <= high` per value |

What each value means is the effect kind's contract (sect. 6), stated once in `item.h` beside the kind.

### 3.3 `affix_stores` and `affix_store_entries`

User: "Items would get a affix_store_id which is a list of affixes, and chances for it to roll on drop".

`affix_stores`: `id`, `internal_name`, `max_prefixes` (0-2), `max_suffixes` (0-2) - the slot caps a roll from this
store obeys.

`affix_store_entries`: `store_id`, `affix_id` (key pair), `roll_chance` in basis points 1-10000 (1999 rolled out of
10000). The store is the ALLOW LIST: an affix can land on an item only through a store that lists it (or by GM
`--affix`, sect. 9).

`items.affix_store_id`: nullable reference to `affix_stores`; NULL = this item never rolls affixes. Only items with
`max_stack = 1` may name a store (a table CHECK cannot see another column of another table, so the server refuses
boot on a stackable item with a store, and the Forge blocks it).

Boot validation (server faults, like `unresolved_effects`): an affix whose trigger cannot fire on the items that
reference its stores (an `on_attack` affix in a store used by armor), a store entry naming a retired affix, two
entries of one store in one `exclusive_group` with caps that allow both is fine (the roll skips the second).

## 4. Rolling

`roll_affixes(store, rng)`, in `shared/game` or the server item service, pure and self-tested:

1. Shuffle the store's entries (so entry order never biases the caps).
2. For each entry: skip it when its kind's slot cap is full or its `exclusive_group` is already taken; otherwise roll
   `roll_chance` / 10000; on success pick a tier by weight, then each value uniformly in its band; if a value pair is
   a min/max (poison damage), order it so min <= max.
3. Result: 0..(max_prefixes + max_suffixes) rolled affixes. Zero is a normal outcome.

Global hard cap: **2 prefixes + 2 suffixes** (`affix_slots_max = 4`), the wire and storage size.

Hooks, all calling the same function on the item's `affix_store_id`:

| hook | when | status |
|---|---|---|
| `/createitem --store` | GM grant | first consumer (sect. 9) |
| creature drop | the future drop system (HB-0132) | waits for it; the drop system decides IF an item is "magic", the store decides WHAT |
| `drop_tables` grant | a gathering yield (HB-0659) | free once the hook exists; a log has no store, so nothing changes until data asks |
| craft / recipe output | profession recipes (HB-0834 and kin) | optional per recipe: `recipes.rolls_affixes` flag, later |
| upgrade / reroll | none planned | 1999 never re-rolled; out of scope |

## 5. Per-instance storage

An affixed copy carries its rolled affixes for life; values are never re-rolled. Storage follows the instance
wherever it lives, so each carrier table gets a child table of the same shape (the three carriers live in two
databases and the guid does not survive a ground drop):

| table (db) | key | columns |
|---|---|---|
| `player_item_affixes` (hb_player) | `guid`, `slot` | `affix_id`, `tier`, `value1`..`value4`; FK guid CASCADE |
| `ground_item_affixes` (hb_gamedata) | `ground_instance_id`, `slot` | same; FK CASCADE |
| `buyback_item_affixes` (hb_gamedata) | the buyback row, `slot` | same, so a bought-back item is the item sold |

`slot` 1-4. `affix_id` references `hb_world affixes` cross-schema with NO ACTION (as `items`): an owned affix
cannot be deleted; retire it by removing it from every store. Mail attachments are `player_items` rows (location 3),
so they need nothing extra; trade moves `player_items` rows.

In C++ one value type, `game::item_affix_roll { affix_id, tier, std::array<int, 4> values }`, and
`item_affixes = std::array<item_affix_roll, affix_slots_max>` + count, copied by every transfer path (drop, pickup,
sell, buyback, mail, trade, split refused because affixed items never stack). `give_item` must never top up onto an
affixed row, and must create a separate row per copy when `amount > 1`.

Alternative weighed and not proposed: inline columns on each carrier (`affix_id1..4` + 16 value columns, x3 tables):
no joins, but 20 columns per carrier and three copies of the slot CHECKs.

## 6. Effects: how an affix acts

The server resolves an instance's effects as `type effects (items.effect_id1..4) + affix effects`. One resolved
shape, `resolved_effect { kind, trigger, named, values[4] }`, built from an `item_effects` row (values = value_min,
value_max, 0, 0) or from an affix roll (values = the rolled four). Every reader moves to it: the combat profile loop
(today `effect->value_min`), `caster_gear` (mana save), the `on_attack` path, the critical cap, the swing time. The
client mirrors it for the tooltip and its own predictions (mana cost).

### 6.1 Per affix: 1999 behaviour -> our proposal

Names are placeholders for the user to settle (Q1). "new" = a new `item_effect` kind, appended at 27+ (the CHECK
widens with a `retire_check`, item.h `item_effect_last`).

| 1999 | 1999 behaviour | ours: name, kind | trigger | values | notes |
|---|---|---|---|---|---|
| P7 Sharp | dice range +1 | Sharp (prefix), new `weapon_damage_bonus` | on_equip | v1 = flat damage added to min and max | user: "increased damage by N"; weapons only |
| P9 Ancient | dice range +2, durability | Ancient (prefix), `weapon_damage_bonus` | on_equip | v1 (higher band than Sharp) | same `exclusive_group` as Sharp; durability part dropped or a second affix |
| P6 Light | weight -16..52% | Light (prefix), new `attack_speed_percent` | on_equip | v1 = % shorter swing | user: "author for attack speed increase by N%"; sect. 6.3 |
| P2 Poisoning | poison level v*5, 1d(level)/12 s until resisted | Poisonous (prefix), new `poison_on_hit` | on_attack | v1 chance %, v2 seconds, v3 tick dmg min, v4 tick dmg max | user: "chance to poison the target for N seconds ... a damage range"; sect. 6.4 |
| P1 Critical (weapon) | +v damage on a critical | (rename, Q1) existing `critical_damage_bonus` (20) | on_equip | v1 = % critical damage | HB-0770 made crit damage a %; flat is 1999-like if wanted |
| P12 Critical (armor) | hit -> v% chance +1 strike | Critical (prefix), new `critical_strike_capacity` | on_equip | v1 = +N max strikes | the user's design; sect. 6.2 |
| P10 Special (staff) | +v*3% cast success | of Mana Save (suffix), existing `mana_save` (4) | on_cast | v1 = % less mana | magic failure is unbuilt (HB-0261); mana save is the user's named example |
| P11 Mana Converting | v% damage taken -> MP | Mana Converting (prefix or "of Conversion"), new `damage_to_mana` | new trigger `on_struck`, or on_equip read at damage | v1 = % | cap as a world config (1999: 13) |
| P8 Strong | +v*7% max durability | Strong (prefix), new `durability_percent` | on_equip | v1 = % | per-instance max durability already rides `inventory_item.max_durability` |
| P5 Agile | speed step -1 | Agile, see Q2 | - | - | collides with Light-as-speed |
| P3 Righteous | + dmg vs negative-rep players | Righteous, new `damage_vs_criminals` | on_equip | v1 = flat | needs the criminal / PK rule to be final; later |
| S2 Hitting Prob. | +v*7 hit | suffix "of Accuracy", `hit_ratio_bonus` (15) | on_equip | v1 | no new code beyond sect. 6 |
| S3 Defense Ratio | +v*7 | suffix "of Evasion", `dodge_bonus` (16) | on_equip | v1 | HB-0770: dodge took 1999's defense-ratio seat |
| S8 Physical Abs. | +v*3% | suffix "of Absorption", `physical_absorb` (19) | on_equip | v1 | under the shared absorb cap |
| S1 / S7 / S9 resistances, S4-S6 regen, S10 combo, S11 exp, S12 gold | as 1.3 | later suffixes, each a new kind when its system exists | - | - | magic resist/absorb wait for the magic pass; gold waits for HB-0132 |

### 6.2 Critical: max + N without an exploit

User: "increase available critical strikes by N. Drops back to maximum without it equipped, when it equips it
regens up to your max + N. To make sure it's not exploitable."

- `critical_strike_cap(session)` = `level / 10` (or the override) + the sum of worn `critical_strike_capacity` v1.
  It takes the session, not the level, and reads the resolved worn effects.
- **Equip grants nothing.** The pool keeps its count; `regen_critical_strikes` already adds one per 60 s up to the
  cap, so the extra N refill at the normal rate. Equip must NOT reset `next_critical_strike_seconds` (that would hand
  an instant +1 on every swap).
- **Unequip clamps at once.** `regen_critical_strikes` clamps every tick today; the equip-change path also calls the
  clamp and `send_player_vitals`, so no swing can spend above the new cap in the gap.
- Swap-farming: wearing A (+2), filling, swapping to B (+2) keeps the count (same cap), never adds. Two items stack
  their N (or not: Q5).
- Login: the persisted `critical_strikes` is clamped only AFTER the worn profile is built, or a relog loses the
  extra strikes (a loss, not an exploit, but a bug).
- `critical_strikes_unlimited` mode: the pool equals the cap, as today. HB-0774's mastery gate is unchanged.
- Self-tests: equip -> count unchanged; regen to max + N; unequip -> clamp; swap A->B -> no gain; relog -> kept.

### 6.3 Light: attack speed

`attack_speed_percent` v1 shortens the swing: `player_swing_seconds` x (1 - sum / 100), the sum capped by a new
world config `combat.attack_speed_bonus_cap_pct` (proposed 25). It applies before the STR slow (HB-0775) and the
status stretch, and feeds `player_swing_floor_seconds` and the impact delay the same way. Wire: the client animates
a player swing from its own constant today; the effective swing ms must be streamed (to the wearer for input timing,
to observers for animation), as creatures already stream `attack_delay_ms`.

### 6.4 Poisonous: chance, duration, damage range

`poison_on_hit` names a status (`status_effect_id`, the poison row). On each landed melee hit: roll v1 %; if the
target does not resist, apply the status for v2 seconds with tick damage `[v3, v4]`. That needs one status change:
`active_status` gains `magnitude_min` (default: the row's `status_tick_roll_min`, so every existing poison is
unchanged), and the tick rolls `[magnitude_min, magnitude]`. Reapply follows the status row's `reapply_policy`
(1999: never re-poison a poisoned target). The tooltip shows all four rolled values (sect. 8).

## 7. Names

User: "Each affix would require a prefix or suffix localization string which gets appended the end or inserted at the
front."

- Text: `affix.<internal_name>.name` in `hb_world localization`, a new namespace `ns_affix` in
  `shared/game/localization.h`, delivered in a new `loc_affix` cache slice. Server content, never `lang.json`.
- A prefix's text is the word ("Sharp"); a suffix's text carries its own connective ("of Mana Save"), so each locale
  decides its own grammar per affix.
- Composition on the client: prefixes sorted by `name_order` then id, joined by a space; the item name; suffixes
  sorted the same way. The joining pattern is CLIENT UI text in `lang.json`: `item.name.affixed` =
  `{prefixes} {name} {suffixes}` (a locale may reorder), so "Sharp Poisonous Long Sword of Mana Save of Accuracy".
  Two suffixes read awkwardly in English; Q4 asks for a cap of one, or a connective key `item.name.suffix_join`
  (" and ") turning the second into "and Accuracy" with its own `.name_joined` text.
- Order is by data, never by roll order: two copies with the same affixes read the same.
- The upgrade "+N" (if it comes back) stays after the whole name. A missing affix string shows the RAW internal name,
  as items do.

## 8. Tooltip

User: each affix "carries a localization key for its description or effect string", a template taking the rolled
values, "Poisons the target for {} seconds, dealing {}-{} damage".

- Key: `affix.<internal_name>.description`, in `loc_affix` beside the name.
- **Placeholders are named, not `{}`**: `{value1}`..`{value4}`, plus the kind's named references already in use
  (`{spell}`, `{status}`). Positional `{}` cannot be reordered by a translator, which the project rule forbids
  (`spell_text.h`). The example becomes "Poisons the target for {value2} seconds, dealing {value3}-{value4} damage
  ({value1}% chance)".
- Substitution reuses `item_text.cpp effect_markup`: escape the server text, inject each value bold in the
  `item.tooltip.value.effect` style (penalty style for a negative kind), then wrap in `item.tooltip.effect` with the
  trigger label - one line per affix.
- Placement: in the effects section AFTER the type's own effect lines, in name order (prefixes, then suffixes), with
  the affix lines in a distinct named colour (`text_colors.json` "affix", a kit colour, not a literal). The item NAME
  takes an "affixed" colour too (1999 drew rare names in a highlight). The section uses the existing sectioned
  tooltip (ui-kit), no new widget.
- Ranges: a copy shows its ROLLED values. The authored bands (all tiers' low-high) are for the Forge and, optionally,
  a GM-only "(range a-b)" suffix (Q6); players never see tiers.
- No raw keys: every new `lang.json` key (`item.name.affixed`, the colour name, notices of sect. 9) lands with the
  change that uses it; `check_lang_keys.py` gates it.

## 9. `/createitem`

User: "expand the createitem command to allow us to author affixes onto items manually, by passing the store";
`--store <id>` and `--affix <id>`, mutually exclusive; bare `--store` uses the item's own store.

```
/createitem <item> [amount] [--player <name>] [--force]
            [--store [<store>]]                  roll from a store (bare = the item's affix_store_id)
            [--affix <affix>[:<v1>,<v2>,...]] ...  place specific affixes, repeatable
            [--tier <n>]                         with --affix: force that tier instead of a weighted pick
```

- `--store` and `--affix` together: refused, `chatcmd.item_create.fail.store_and_affix` "Use --store or --affix,
  not both."
- Bare `--store` on an item with no store: `chatcmd.item_create.fail.no_store` "{0} has no affix store. Name one:
  --store <id>."
- Unknown ids: `fail.store` "{0} is not an affix store", `fail.affix` "{0} is not an affix".
- An affixed item that stacks (`max_stack != 1`): `fail.stackable` "{0} stacks, so it cannot carry affixes."
- `amount > 1` with either flag: each copy rolls (or is placed) separately, each its own row.
- `--affix` repeats up to `affix_slots_max` (4); beyond it, or past 2 of one kind, or the same affix twice, or two of
  one `exclusive_group`: `fail.affix_slots` "{0} cannot go on: {1}" with the reason key. `--affix` does NOT require
  the affix to be in the item's store (a GM authors freely) but still refuses a trigger the item can never fire
  (an on_attack affix on a helm), with `fail.affix_item`.
- Values for `--affix`: by default a tier by weight, then values in its bands. `--tier <n>` forces the tier (refused
  past the affix's last tier). Explicit values `sharp:5` or `poisonous:30,8,2,6` set them outright; each must sit
  inside the union of that affix's tier bands (`fail.affix_value` "{0}: {1} is outside {2}-{3}"), the tier stored is
  the lowest tier whose bands hold them.
- The ok notice names the composed affixes ("Created Sharp Dagger of Mana Save for Bob").

**Parser changes** (`shared/game/chat_command_parse.cpp`, HB-0734 rules). Checked 2026-11-03, the parser has
neither:

1. **Optional-value flag.** Today `--<name>` of a value parameter must be followed by its value ("a --<name> with no
   value word is bad_value"). Add a parameter attribute `value_optional`: the next word becomes the value only when
   it is not a flag and fits the value_kind; otherwise the flag is present with no value (`parsed_argument.present =
   true`, empty text, a new `has_value = false`). Ambiguity: `/createitem dagger --store 3` reads 3 as the STORE;
   an amount goes before the flag or as `--amount 3`. The palette hint must say so.
2. **Repeatable flag.** Today a parameter named twice is `too_many_arguments`. Add `max_repeats` (default 1); a
   repeatable parameter's arguments arrive as a list (`parsed_argument.repeats`, or a span the command reads by
   parameter index). Only flagged use may repeat; a positional never does.
3. **A value kind for `--affix`**: `affix_spec` (id or internal name, optional `:` and comma-separated integers),
   validated for shape by the parser, for meaning by the command. Plain `item_ref` refuses the colon.

All three are `hb_world chat_command_parameters` columns (a migration) and cross the client cache blob (the per-param
`is_optional` byte grows a flags byte or two new bytes: a blob format change, so the client parser moves in the same
change). Mutual exclusion stays the command's check, not the parser's.

## 10. Tooling, wire, cache, wiki

- **Forge**: an Affix page (catalog + tiers, live preview of the composed name and filled description at a tier's
  low/high), a Store page (entries with roll chance, slot caps, an "expected affixes per roll" readout), and an
  `affix_store_id` picker on the item page (hidden for stackable items). Forge state stays in the Forge's files;
  game truth is the DB (tools-know-the-game).
- **`forge_schema_check.py`** gains: `affix_kind`, the affix-capable `item_effect` subset and its per-kind value
  contract (value1-4 meanings), the store and affix id lists, the `affixes` named-column map, and a localization
  check that every affix has `.name` and `.description`. `forge_drift.py` covers the four new tables.
- **Wire**: `net::inventory_item` APPENDS a fixed affix block: `u8 affix_count` + 4 x (`u16 affix_id`, `u8 tier`,
  4 x `i16 value`) = 1 + 4 x 11 = 45 bytes per row (measured from the proposed layout, not built). Fixed size keeps
  `inventory_item_wire_size` constant; `max_inventory_items` per frame must be rechecked against the frame limit.
  The same block rides the ground-item spawn, shop buyback rows, trade offers and mail attachment rows - every place
  an instance is shown. Alternative: a separate `item_affixes_update` keyed by guid, as `item_durability_update`.
- **Cache**: a new `affixes` catalog slice (`id`, `internal_name`, `affix_kind`, `effect_kind`, `trigger`,
  `name_order`, optional tier bands for GM range display) and the `loc_affix` text slice; both into
  `cache_ledger.md`. Stores stay server-only (the client never rolls).
- **Wiki** (fire and forget, `hba-documentation`): `affixes.affix_kind` 1 prefix / 2 suffix; the new `item_effect`
  kinds 27+ with each value1-4 meaning; `affix_store_entries.roll_chance` in basis points; `affix_tiers.weight`;
  `exclusive_group` 0 = none; `items.affix_store_id` NULL = never rolls; the new chat parameter columns.
- **Migrations**: append-only, `-- release:` header; world (catalog, stores, items column, chat parameters), player
  (`player_item_affixes`), gamedata (ground + buyback). The sql agent owns them; server <-> sql agree the schema
  contract first, client <-> server the wire block.

Work split (team rules): sql = sect. 3, 5 tables and the chat-parameter columns; server = roll, resolver, effects,
crit cap, swing, poison, `/createitem`, boot faults; client = composition, tooltip, cache slices, parser blob,
swing animation; PM = Forge and its checks, wiki, docs.

## 11. Open questions for the user

1. **Names.** 1999 used "Critical" twice and "Poisoning" (you wrote "Poisonous"). Keep Critical for max + N, and
   what does the old weapon "Critical" (crit damage) become, if anything?
2. **Agile vs Light.** 1999's Agile WAS the attack-speed affix; Light was weight. With Light as attack speed, does
   Agile retire, or become dodge (`dodge_bonus`) or movement?
3. **Store chances**: each entry an independent chance (proposed, matches "chances for it to roll"), or a weighted
   pick of N affixes (1999: one primary always, then 40% for a second)?
4. **Slots**: 2 prefixes + 2 suffixes, or 1 + 1 (1999 had one named affix)? Two suffixes need a connective.
5. **Stacking**: do two worn `critical_strike_capacity` items add up? Same question for attack speed (proposed: sum
   under one cap).
6. **Ranges in the tooltip**: rolled value only (proposed), or "(5-9)" too, for everyone or GM only?
7. **Rebalancing**: when a tier's band changes later, do existing copies keep their numbers (proposed, simple), or
   store a 0-1 fraction of the band so they follow?
8. **Economy**: does an affix raise the sell price (1999 multiplied it by type and value) and the repair price?
9. **Tint**: 1999 tinted a rare weapon by its primary affix. Keep that (an affix `color_id`), or never touch colour
   (dyes own it now)?
10. **Durability affix**: Strong raises max durability per copy; acceptable that two copies of one item show
    different max durability?

## 12. Ticket

**HB-xxxx: Item affixes - data-driven prefixes/suffixes rolled per instance from an item's affix store, with
`/createitem --store [id]` / `--affix <id>`** (design: `.claude/design/plans/item_affixes.md`; needs per-instance
affix storage on player/ground/buyback items, new effect kinds 27+ for damage, attack speed, poison-on-hit and
critical capacity, a `loc_affix` cache slice, and two chat-parser features: optional-value and repeatable flags).
