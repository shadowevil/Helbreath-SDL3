## Ore and gemstone item types

### SQL

**Added**

- hb_world data migration 0135 (`0135_ore_and_gemstone_items.sql`) adds the seven ore and crystal items 187-193 with their enUS name rows, and sets the 30 gems 157-186 to material gemstone (11).

### Client

**Added**

- The item tooltip names the gem and ore sub-types and the rock and gemstone materials (`item_text.cpp` `sub_type_name` / `material_name`; lang keys `item.subtype.gem`, `item.subtype.ore`, `item.material.rock`, `item.material.gemstone` in `general.hba` `data/lang.json`).

### Project

**Added**

- `item_sub_type::ore = 35` (a mined ore or coal; the metal is the material), `material_type::rock = 10` (non-metal mined matter) and `material_type::gemstone = 11` (cut or raw gemstone) in `src/shared/game/item.h`, sent to the wiki session.

**Changed**

- Item Forge items 187-193 (Coal, Silver, Iron, Gold, Bronze and Mithril Ore, Crystal) take the 1999 `Item2.cfg` values (|price|: 50, 200, 100, 300, 160, 50, 300), are typed resource / ore (metal; Coal rock) with Crystal resource / gem / gemstone, and are completed with their open proposals cleared now 0135 is live.
- Item Forge: the sub-type and material pickers offer ore, rock and gemstone, and gems 157-186 are material gemstone; forge_drift shows only the Dye draft left.
- Item Forge: 52 drafts already live in hb_world marked completed, with the raw fish values and the Fishing Pole's profession_id synced from the game.

Summary: Added the ore sub-type and the rock and gemstone materials (shared enums, client tooltip), world migration 0135 for the seven ores and the gem material, and synced the Item Forge to the game (2026-10-22)
