## Wings, Gods Hand and a new mailbox

### Client

**Changed**

- Mailbox art: display ids 1031 (sw) and 1032 (se) draw from a new 25x50 own sheet `sprites/dynamic_objects/mailbox/mailbox` in `tiles.hba` through `object_art.json`, pivots (3,-22) for both (the old se frame sat 4 px lower, an authoring slip); sheet 04 frames 6-7 are now unused; footprint, DB and server unchanged.

### SQL

**Added**

- World data migration 0231 adds three cosmetic back-slot wing items, 310 `nightbrand_wings`, 311 `ossuary_wings`, 312 `seraph_wings` (display 459-461), patterned on the Aresden Cape with no stats, no affixes, not dyable, no faction, value 0 and not sellable, obtainable only via GM `/createitem`; enUS names and descriptions; content sha256 e1bfe40e... measured from a fresh chain.

Summary: New mailbox art; wing items in the item data.
