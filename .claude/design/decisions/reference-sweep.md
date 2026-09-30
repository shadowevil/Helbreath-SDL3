# the boot reference sweep (BUILT 2026-09-16, RETIRED 2026-09-29)

**RETIRED at MySQL P5 (commit 79d2940):** `reference_sweep.*` is deleted. The cross-schema foreign keys X1-X13
enforce the cross-database references at write time, and the `npc_offerings` CHECKs the single-schema rule; the
`status_effects.display_id` rule waits for Schemata R37, and `items.effect_id` is a load-time warning in
`item_service::load`. Everything below is history.

_Part of the decisions ledger. Index: `.claude/design/decisions.md`. Code: `src/server/reference_sweep.h/.cpp`. The planned MySQL move (`plans/`, memory `mysql-transition`) gives the cross-database references real foreign keys, which retires most of this sweep's reason to exist - revisit it then._

_Moved verbatim from source comments by the 2026-09-28 short-comments sweep (server batch G1); the code keeps a one-line summary._

### the boot reference sweep design spec - PM: consider filing as a design doc, not just a rationale note, given the policy table (`src/server/reference_sweep.h`)

THE BOOT REFERENCE SWEEP (standards wave, user decisions 2026-09-16).

SQLite enforces a foreign key only inside one file, and this server keeps three: player.db (accounts,
characters, their belongings), gamedata.db (the running world's state) and world.db (authored content).
They reference each other by id and by name - an owned item names a world.db item, a ground item names a
player.db character - and a reference that crosses a file is checked by nothing unless something checks
it. This is that something: ONE pass per boot, after the schema is brought into line and the content
services have loaded, and BEFORE any socket opens, the creature population is resumed or a ground item
is loaded - so nothing downstream ever meets a dangling row it has to decide about on its own.

It also checks the world.db rules a column type cannot state (the kind -> typed key rule of
npc_offerings, the NULL-never-empty rule of status_effects.display_id, the 0-or-a-row rule of
items.effect_id), which are single-file but are not constraints SQLite holds for us.

THE POLICY FOLLOWS WHAT THE TABLE HOLDS, and it is the whole design:

  reference                                         resolves against                 when it does not
  ------------------------------------------------  -------------------------------  ----------------------
  player.player_items.item_id                       world.items.id                   REPORT
  player.character_position.map_name                world.maps.internal_name         REPORT
  player.character_spells.internal_spell_name       world.spells.spell_name          REPORT
  gamedata.buyback_history.item_id                  world.items.id                   DELETE the row
  gamedata.buyback_history.(character_id, account)  player.characters (id, account)  DELETE the row
  gamedata.ground_items.item_id / .map              world.items / world.maps         DELETE the row
  gamedata.ground_items.owner_character_id          player.characters.id             CLEAR owner + window
  gamedata.spawned_creatures.spawn_id / creature_id world.creature_spawns / creatures DELETE the row
  gamedata.sky_state.map                            world.maps.internal_name         DELETE the row
  world.npc_offerings typed keys                    the row's own kind               REPORT
  world.status_effects.display_id                   NULL or a non-empty key          REPORT
  world.items.effect_id                             0 or world.item_effects.id       REPORT

PLAYER.DB IS NEVER WRITTEN BY THE SWEEP. It is the one database nothing can rebuild, and a world.db row
that vanished may be coming back (a bad deploy, an authoring mistake being reverted): a character's
property is reported and left alone. World entry keeps its own narrower rules - an unknown owned item is
not served, and a book row naming a spell that no longer exists is deleted (spells.md 4.14).
GAMEDATA.DB IS REGENERABLE RUNTIME STATE, so a row that references nothing is removed - except a ground
item whose only fault is an owner who no longer exists, which loses the owner and keeps the item.
WORLD.DB IS AUTHORED CONTENT whose fixes belong to a migration, so its rules are reported, never healed.

A REPORT IS NOT A FAILURE: the boot continues. The sweep refuses the boot only when a table does not
have the shape this code reads (a missing column, a cell of the wrong type) - the rest of the server
would meet the same mismatch a moment later, with a worse message.

### `handle_shop_buyback` and the buyback_history policy (server batch G3, 2026-09-28)

`handle_shop_buyback` refuses a buy-back whose item definition failed to load rather than deleting the
`buyback_history` row itself - left to the boot reference sweep, whose policy the standards wave reversed:
`gamedata.buyback_history.item_id` now resolves against `world.items.id` and is DELETED when it does not,
replacing the earlier "the row stays" policy (reflected in the table above). A definition `item_service`
dropped at load while its world.db row exists is an authoring fault, not a sale to destroy at runtime.

**A failed read must not look like an empty table (server batch G4, 2026-09-28).** `database::select` answers both a failed read and a genuinely empty table with no rows, so an empty answer is double-checked with `COUNT(*)`. Without it a failed items read would empty the catalog and the sweep would delete every ground item and buy-back row as "dangling".
