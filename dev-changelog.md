## Wings, Gods Hand and a new mailbox

### Client

**Changed**

- Mailbox art: display ids 1031 (sw) and 1032 (se) draw from a new 25x50 own sheet `sprites/dynamic_objects/mailbox/mailbox` in `tiles.hba` through `object_art.json`, pivots (3,-22) for both (the old se frame sat 4 px lower, an authoring slip); sheet 04 frames 6-7 are now unused; footprint, DB and server unchanged.

### SQL

**Added**

- Trial wing items added and withdrawn (the art did not reach the wanted quality): world 0231 seeded items 310-312 (display 459-461); player 0012 clears their `player_items` copies and world 0232 deletes the items and their enUS rows in a later boot (the player 0004 / world 0089 order). Net world content is unchanged: 0232's content sha256 56ff1563... equals 0230's.

Summary: New mailbox art.
