## Ore item types

### Project

**Added**

- `item_sub_type::ore = 35` (a mined ore or coal; the metal is the material) and `material_type::rock = 10` (non-metal mined matter) in `src/shared/game/item.h`, sent to the wiki session.

**Changed**

- Item Forge drafts 187-193 (Coal, Silver, Iron, Gold, Bronze and Mithril Ore, Crystal) take the 1999 `Item2.cfg` values (|price|: 50, 200, 100, 300, 160, 50, 300) and are typed resource / ore (metal, coal rock); Crystal is resource / gem; they stay drafts until a data migration adds them.
- Item Forge: 52 drafts already live in hb_world marked completed, with the raw fish values and the Fishing Pole's profession_id synced from the game.

Summary: Added the ore sub-type and rock material to the shared item enums, and brought the Item Forge in line with the game and the 1999 ore values (2026-10-22)
