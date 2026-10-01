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

## rationale filed from server code (2026-09-28, server batch G2)

_Moved verbatim (condensed) from `world_runtime.cpp`'s `handle_world_enter` comments by the 2026-09-28
short-comments sweep._

- **Durability initializes once, at load, and is written back.** `current_durability` on an owned-item row
  is uninitialised (NULL, the column default) until the item is first loaded at world entry; on that first
  load it takes the definition's `max_durability` ONCE and is written back, so every later wear counts down
  from a concrete number instead of re-rolling full on every login. Any other stored value is clamped into
  `[0, max]`. Indestructible definitions (`max_durability` 0) stay `0/0`, and the client shows no durability
  bar for those (`shop-dialog.md` phase 2a is the durability design this implements).
- **A broken item is never worn, enforced at load, not just at the point of breaking** (user, 2026-09-08:
  "The auto-unequip should be at system level because we don't want players walking around with broken
  armor and still using them"). `wear_item` already force-unequips the instant durability reaches zero, so
  no in-game wear path can produce a worn 0-durability item - but the DATABASE can: a row edited by hand, a
  migration that lowered a definition's `max_durability` below what a character already wore, or a
  character saved by a build older than the auto-unequip rule. `handle_world_enter` repairs this at load,
  the one place data enters from outside the server's own control, so every reader downstream (defence, the
  weapon pick, the worn overlay, the client's own bag) sees one consistent world in which a broken item
  simply is not equipped, instead of each of them having to remember to ask. `player_defense` (a worn
  armor's defense is 0 for anything not currently equipped) and `handle_attack`'s weapon-range pick (a
  broken weapon swings as bare hand) are the other half of the same system rule - written explicitly rather
  than left as something that merely happens to be unreachable today.

## durability wear (server batch G3, 2026-09-28)

_Moved verbatim (condensed) from `world_runtime.cpp`'s Armor Break / `apply_armor_wear` comments._

- **Durability wear is never grazed, even from an area effect.** The partial-occupancy straddle test used
  elsewhere does not apply: durability loss is a STATE CHANGE, not a quantity of damage, so a player split
  across two tiles takes full wear on whichever side resolves it - the same distinction `ground_fields.md` 5
  draws for field occupancy vs the beat graze (spell-resolution-mechanics.md's Armor Break section has the
  percent-of-max arithmetic this floor protects).
- **A percent-of-max durability outcome floors at 1 point whenever it landed and the percent is non-zero** -
  a 25% bite off a 3-durability item must not round to 0 and make the spell look broken on the cheapest gear.
- **`apply_armor_wear` collects the worn DESTRUCTIBLE defensive pieces (armor/clothing) and wears one at
  random on a landed hit**, so a full set spreads its damage instead of one boot being ground to dust alone.

## sex restriction numbering (filed 2026-09-30, HB-0168 wave 3)

`items.sex_restriction` (mirrored into the item cache; the server rejects a wrong-sex equip and the client blocks the
attempt up front) is numbered (appearance sex + 1) for the restricted sexes (male appearance 0, female 1) with 0 =
any, so the check is a plain compare against the wearer's appearance. From `shared/game/item.h`.
