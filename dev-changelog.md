## Ore and gemstone item types

### SQL

**Added**

- hb_world data migration 0135 (`0135_ore_and_gemstone_items.sql`) adds the seven ore and crystal items 187-193 with their enUS name rows, and sets the 30 gems 157-186 to material gemstone (11).

**Changed**

- hb_world data migration 0136 (`0136_mining_drop_tables_and_hit_ratio.sql`) sets the gem values by rank (Crude 1000 doubling to Perfect 16000) and Mithril Ore to 600. It adds mining drop tables 9-28 (150 entries, weight = 48000 / value so each item pays the same on average; T1 coal/iron, T2 adds silver/gold/crystal and the rock's crude gem, T3 bronze, T4 mithril, T5 crystal plus all six crude gems) and repoints rocks 1033-1037 and 1039-1056 to them; gem tables 1-7 stay, unreferenced.
- 0136 hit ratio: drop chance 300 permille at the requirement to 800 at skill 400 (T5 1036 flat 500), multiplied by the existing harvest roll, so a strike drops about 3% of the time at a new tier and 80% at skill 400.

### Client

**Added**

- `sound_bindings`: an `event_sounds.json` binding may be an array of variants, and `event_random()` picks one per call (`event()` keeps the first). `play_mining_swing` plays `event_random("mining_hit")` at the rock on every local swing (`strike_object`) and, for viewers, on the existing `attack_event` broadcast. Both are gated to mining nodes (`action_kind == profession_mining_id`), and the swinger is excluded from the viewer path; there is no wire change.
- `sounds.hba`: nine clips `sounds/world/mining_hit_1..9.ogg` (ids `effect_mining_hit_1..9`, levels as supplied) and the world event `mining_hit`.

- The item tooltip names the gem and ore sub-types and the rock and gemstone materials (`item_text.cpp` `sub_type_name` / `material_name`; lang keys `item.subtype.gem`, `item.subtype.ore`, `item.material.rock`, `item.material.gemstone` in `general.hba` `data/lang.json`).

### Project

**Added**

- `item_sub_type::ore = 35` (a mined ore or coal; the metal is the material), `material_type::rock = 10` (non-metal mined matter) and `material_type::gemstone = 11` (cut or raw gemstone) in `src/shared/game/item.h`, sent to the wiki session.

**Changed**

- Item Forge items 187-193 (Coal, Silver, Iron, Gold, Bronze and Mithril Ore, Crystal) take the 1999 `Item2.cfg` values (|price|: 50, 200, 100, 300, 160, 50, 300), are typed resource / ore (metal; Coal rock) with Crystal resource / gem / gemstone, and are completed with their open proposals cleared now 0135 is live.
- Item Forge: the sub-type and material pickers offer ore, rock and gemstone, and gems 157-186 are material gemstone; forge_drift shows only the Dye draft left.
- Item Forge: 52 drafts already live in hb_world marked completed, with the raw fish values and the Fishing Pole's profession_id synced from the game.

Summary: Added the ore sub-type and the rock and gemstone materials (shared enums, client tooltip), world migration 0135 for the seven ores and the gem material, and synced the Item Forge to the game (2026-10-22)
