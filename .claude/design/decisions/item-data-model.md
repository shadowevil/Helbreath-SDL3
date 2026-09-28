# item system direction: the data model, load and sync

_Split out of `.claude/design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._

- **Item data model: definitions in world.db, instances in player.db** (2026-06-28): the gameplay item
  system is three tables plus shared enums. `world.db items` holds the base DEFINITION (item_name,
  display_id, equip_position, material_type, item_type, item_sub_type, is_equippable, max_stack; gameplay
  stats deferred), with localized text split into a tall `item_localization` (one row per item/field/locale;
  field 0 name, 1 description) so locales grow without widening the table. `player.db player_items` holds
  each owned INSTANCE (guid PK, account_id + nullable character_id where NULL = account-wide storage,
  item_id, quantity, location, pos_x/y/z, UTC-ms timestamps), cascading with the character. The enum CODES
  the int columns store live in `shared/game/item.h` (equip_position numbered to match the 1999 equip slots
  AND the client paper-doll anchors), the one source of truth for both sides. `item_id` is a CROSS-DATABASE
  reference (player.db -> world.db) so it is NOT a SQLite FK - the server validates it at load, keeping an
  unknown row in the db but not serving it (logged). `display_id` is the CLIENT display catalog and never
  server-validated (visual only; the client draws a magenta 8x8 placeholder for an unresolved one). Owned
  items are durable in player.db; `gamedata.db` tracks only transient GROUND items, never inventory.
  Deletion is hard (non-recoverable) for now; a timed final-deletion store is a later decision. The first
  two seeded items exercise the enum space across both axes: the Dagger (weapon / dagger / metal, right-hand)
  and the Wooden Shield (armor / shield / wood, left-hand). The left-hand slot is labeled "Off-Hand" in
  lang.json rather than "Shield", since the slot can hold non-shield off-hand items - the slot is the
  equip position, the sub_type carries the "is a shield" fact.
- **Inventory load + sync: boot cache, login load, full-snapshot push** (2026-06-28): `item_service`
  (server) loads all item definitions + localization into memory at boot, mirroring `creature_service`
  (the static-definition layer). At world entry the world server loads the character's `player_items`,
  resolves each item_id to its display_id via the cache, and holds the ready-to-send shape on the session.
  It then pushes a single `inventory_update` message (server->client, u16-count list of items) right after
  the world-enter response - a FULL snapshot the client replaces its whole bag from, not a delta; deltas
  can come later if churn ever warrants. The client renders inventory-located items free-floating on the
  inventory panel by their display_id (the pack icon), at panel-relative pos_x/pos_y, scaled with the
  panel; the bag persists across map warps (the server does not re-send it on warp).
