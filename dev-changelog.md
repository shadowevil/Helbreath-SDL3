## Ore and gemstone item types

### Client

**Added**

- The item tooltip names the gem and ore sub-types and the rock and gemstone materials (`item_text.cpp` `sub_type_name` / `material_name`; lang keys `item.subtype.gem`, `item.subtype.ore`, `item.material.rock`, `item.material.gemstone` in `general.hba` `data/lang.json`).

### Project

**Added**

- `item_sub_type::ore = 35` (a mined ore or coal; the metal is the material), `material_type::rock = 10` (non-metal mined matter) and `material_type::gemstone = 11` (cut or raw gemstone) in `src/shared/game/item.h`, sent to the wiki session.

**Changed**

- Item Forge drafts 187-193 (Coal, Silver, Iron, Gold, Bronze and Mithril Ore, Crystal) take the 1999 `Item2.cfg` values (|price|: 50, 200, 100, 300, 160, 50, 300) and are typed resource / ore (metal; Coal rock); Crystal is resource / gem / gemstone; they stay drafts until a data migration adds them.
- Item Forge: the sub-type and material pickers offer ore, rock and gemstone, and gems 157-186 are material gemstone there (hb_world still has 0 until a data migration).
- Item Forge: 52 drafts already live in hb_world marked completed, with the raw fish values and the Fishing Pole's profession_id synced from the game.

Summary: Added the ore sub-type and the rock and gemstone materials to the shared item enums and the client tooltip, and brought the Item Forge in line with the game and the 1999 ore values (2026-10-22)
