## Tile Editor: a debug tool to author client-side teleport and blocked-tile overrides

### Server (login/world)

**Added**
- `debug_teleport_query` 0x0237 (empty) -> `debug_teleport_table` 0x0238 (map id; rows x, y, dest map id, dest x/y with -1/-1 = destination spawn; every loaded map's id, name, width, height), all inside `DEF_CLAUDE_TESTING`. Read-only, answered for an entered session, capped at 1000 rows and 200 maps; over-cap counts, short and trailing bodies are refused.
- `map_service::teleports_of` and `world_runtime_debug_teleports.cpp` (handler plus self-test for round trips, refusals, the reply and the not-entered case).

### Client

**Added**
- Tile Editor (HB-0753, HB-0754; `DEF_CLAUDE_TESTING` only): Shift+T or the Settings Debug row toggles it and switches the H tile tints on (and off again only if it turned them on). A left click picks a tile instead of walking; a mode dropdown switches between Teleports and Blocked tiles.
- Teleports mode: Move, Remove, Add and Edit destination on single tiles. The destination chooser keeps the map dropdown, x/y digit boxes and map-spawn checkbox always editable; teleports within 4 tiles are labelled suggestions that fill the fields. Fields are validated against the map's size.
- Blocked mode: Add block / Remove block on single tiles, flipping the client map's terrain bit (the original is restored exactly on undo or Clear). The pick says why a tile is blocked (map, override, object footprint); object-footprint tiles refuse edits, and a saved entry on one is undone and skipped, logged once, whenever a footprint lands.
- All overrides are client-only (the server's warps and blocking never change): tints, cursor, smoke and path planning follow them, and they re-apply on every map entry. Outlines: green teleport added, faint red teleport removed, orange block added, magenta block removed, gold picked.
- Overrides persist in `data/tile_overrides.local.json` as `{"teleports": [...], "blocked": [...]}` (authored JSON, map name and id, written via scratch file and rename). A file that does not parse, has foreign keys, out-of-range coordinates, or an entry the editor did not write is left untouched and saving refuses. Clear (with a confirm) empties both lists.
- `tile_overrides.{h,cpp}`, `tile_editor_dialog.{h,cpp}`, `in_game_screen_tile_editor.cpp`; `tile_editor.*` and `teleport_editor.*` lang keys in `general.hba`.

**Fixed**
- `dropdown::set_options` clamped the selection to `size - 1` before checking for an empty list, so an empty list asserted in Debug (`std::clamp` with low > high); the editor hit it by opening before the table arrived.
- A GM's middle click turned the player toward the clicked tile before the server answered, so with `/teleport` off it changed a running player's direction; the turn now happens in `begin_warp`, only when the GM teleport is granted.
