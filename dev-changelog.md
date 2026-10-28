## Tile Editor: a debug tool to author client-side teleport and blocked-tile overrides

### SQL

**Changed**
- `hb_world` data migration `0144_teleport_fixes.sql` (release 0.4.5-alpha) applies the user's Tile Editor teleport fixes: 16 pads deleted and 17 added across elvine, cityhall_2 and wzdtwr_2 (shop, warehouse, city hall, guild hall and wizard tower doors).
- `0145_object_footprints.sql` replaces gameobject type 51's footprint (132 -> 136 tiles) from the Object Editor, and `authoring/object_footprints.json` marks it reviewed. Hand-built, because `gen_object_footprints_migration.py` regenerates the whole table and would drop types 1033-1056, which the authoring JSON lacks.

- `0146_teleport_fixes_2.sql`: the user's second Tile Editor batch (gshop_2 and wrhus_2 exits, the elvine warehouse door; 8 pads removed, 6 added).
- `0147_object_footprints_match.sql`: the Aresden city hall and cathedral (types 54, 57) take the Elvine footprints (53, 58) whole, 318 and 481 tiles; `object_footprints.json` matches.
- `0148_teleport_match.sql`: every building matches Elvine (user rule, 2026-10-28) - each interior's exit pads and each town door pad in aresden, arefarm and elvfarm move to Elvine's positions relative to the building's own anchor, and every warehouse takes wrhus_2's exits (141 pad tiles); every destination checked walkable.

**Added**
- `maps.layout_map_id` (nullable self-FK + index; NULL = the map's own file) and `0149_map_layouts.sql`, which points 16 instance maps at 8 shared layouts (HB-0752). No row CHECK: MySQL refuses a CHECK naming an AUTO_INCREMENT column (3818); the loader refuses self-reference and chains.
- `0151_map_layouts_barracks.sql` points 9 more byte-identical maps at a layout: arebrk11/12/21/22 -> elvbrk11/12/21/22, arejail -> elvjail, resurr2 -> resurr1, fightzone2/3/9 -> fightzone1.
- HB-0757 tile flags: `tile_flag_kinds` (1 = no_damage, 2 = farm) and `map_tile_flags` (PK map_id, x, y, flag_id). `0150_tile_flags_farm.sql` moves every farm tile out of the `.map` files (8079 rows: arefarm 3315, aresden 956, elvfarm 2660, elvine 1148; strict inserts).

### Maps

**Changed**
- HBM1 format v3 (HB-0757): the attribute plane holds only 0x01 blocked and 0x04 water; the game refuses v2 and any other bit. All 63 maps converted by `src/tools/map_footprint_strip/convert_v3.py` (dry run by default, verifies each written file); `hbm_file.py` reads v2 only on request. Farm (0x02) and no damage (0x08) are now server data; 0x10 object blocking is runtime only.
- HB-0752: the 16 instance maps (the Aresden twins, the farm variants, elvwrhus and arewrhus) no longer have their own `.map` files; they load bsmith_2, gshop_2, wrhus_2, cath_2, cityhall_2, cmdhall_2, gldhall_2 or wzdtwr_2. The retired files are archived in `working/reference/historical/deprecated_maps/`. With 0151, 9 more files retire the same way (54 `.map` files remain).
- Town door areas copy Elvine's blocked tiles around each door, relative to each building (aresden 18 tiles, arefarm 8, elvfarm 10).
- The user's second blocked batch: elvine (91,175); gshop_2 blocks (49,36), (50,36) and opens (58,42), (60,42), (58,43), (59,43), (60,43); wrhus_2 blocks (54,33), (53,34), (54,34).
- The Tile Editor's blocked-tile fixes are written into `stage/shared/maps`: elvine unblocks (228,113), (226,113), (119,130); cityhall_2 blocks (59,41), (59,42); wzdtwr_2 blocks (41,35), (42,35), (40,32), (41,32), (40,33) and unblocks (42,38), (44,39). The Aresden twins are unchanged.

### Project

**Fixed**
- `deploy_assets.py` deleted every loose `.json` in the client's `data/` but `logistics.json`, so each build wiped the debug editors' `*.local.json` overrides; those are now kept.

### Server (login/world)

**Added**
- Shared map layouts (HB-0752): a map with `layout_map_id` loads its tiles from the layout map's file into its own copy; id, name, teleports, spawns, objects and regions stay per map. Boot refuses a dangling or chained layout and a missing layout file. Self-tests cover two maps on one layout and the loaded world.
- `world_enter_response` and `world_warp` carry a trailing `layout_name` (fixed 32 bytes, empty = the map's own name) and then `u32 map_id`; `server_window` is read only on `clock_skew`, so it no longer swallows the trailing fields.
- Tile flags (HB-0757): boot loads `map_tile_flags` into a per-map `tile_flag_bits` plane (a bad row is skipped with one warning per map); `game::is_no_damage_tile` gates damage. Object blocking keeps its own count plane (`object_block_counts`). Cache resource 29 `map_tile_flags`, keyed by map id, sends the flags to the client. Flags are boot-only: a flag migration needs a restart.
- `debug_teleport_query` 0x0237 (empty) -> `debug_teleport_table` 0x0238 (map id; rows x, y, dest map id, dest x/y with -1/-1 = destination spawn; every loaded map's id, name, width, height), all inside `DEF_CLAUDE_TESTING`. Read-only, answered for an entered session, capped at 1000 rows and 200 maps; over-cap counts, short and trailing bodies are refused.
- `map_service::teleports_of` and `world_runtime_debug_teleports.cpp` (handler plus self-test for round trips, refusals, the reply and the not-entered case).

### Client

**Added**
- The `.map` file loads from the server-sent `layout_name` (empty = the map name); minimap, lights, grass, music, weather, the holiday overlay and the editors' overrides stay keyed on the map name.
- `tiles.hba` `data/object_shadows.json` merges the user's 23 shadow edits (22 replaced, 1 new).
- `tiles.hba` `sprites/tiles_christmas`: the 648 warehouse cells are replaced from the user's new Christmas warehouse art.
- Tile flags from cache resource 29 drive the H tints (gold no damage, amber farm) and the farm checks; the `.map` attribute bits no longer do.
- Object Editor (HB-0755, `DEF_CLAUDE_TESTING` only; setting `debug_object_editor`) replaces the shadow editor, with Shadow and Footprint tabs. Shift+left-click always picks an object with a pixel-accurate pick (`object_pick_filter::opaque`); a Shift+click that misses never walks.
- Footprint tab: a plain world click within +-32 tiles of the picked object's anchor toggles that tile in its catalog type's footprint, applied live to every streamed placement of the type (blocking, path planning, walk-behind columns, building placement). 1 px outlines and an anchor mark show the type's tiles even with the tints off.
- Footprint overrides persist in `data/object_footprints.local.json` (`{"version":1,"objects":[{"gameobject_id","tiles","base"}]}`), strict load, with Revert type and Clear all (with a confirm); the server is unchanged until the PM applies them to `object_footprints.json` and a migration.
- The editor never turns the H tints on; while it is open with an object picked, the tints draw once after the light pass, in front of objects, instead of on the ground.
- `write_text_atomic` / `write_authored_json_atomic` in `shared/util/config` (scratch file, rename, scratch removed on failure), now used by the tile, footprint and shadow override saves.
- Tile Editor (HB-0753, HB-0754; `DEF_CLAUDE_TESTING` only): Shift+T or the Settings Debug row toggles it and switches the H tile tints on (and off again only if it turned them on). A left click picks a tile instead of walking; tabs switch between Teleports and Tile flags.
- Teleports mode: Move, Remove, Add and Edit destination on single tiles. The destination chooser keeps the map dropdown, x/y digit boxes and map-spawn checkbox always editable; teleports within 4 tiles are labelled suggestions that fill the fields. Fields are validated against the map's size.
- Tile flags tab (HB-0757): Blocked, No damage and Farm toggles on single tiles; flag edits persist as a `flags` list (`op` add/remove, `flag` no_damage/farm) for the PM to migrate. Blocked: Add block / Remove block on single tiles, flipping the client map's terrain bit (the original is restored exactly on undo or Clear). The pick says why a tile is blocked (map, override, object footprint); object-footprint tiles refuse edits, and a saved entry on one is undone and skipped, logged once, whenever a footprint lands.
- All overrides are client-only (the server's warps and blocking never change): tints, cursor, smoke and path planning follow them, and they re-apply on every map entry. Outlines: green teleport added, faint red teleport removed, orange block added, magenta block removed, gold picked.
- Overrides persist in `data/tile_overrides.local.json` as `{"teleports": [...], "blocked": [...], "flags": [...]}` (authored JSON, map name and id, written via scratch file and rename). A file that does not parse, has foreign keys, out-of-range coordinates, or an entry the editor did not write is left untouched and saving refuses. Clear (with a confirm) empties all three lists.
- `tile_overrides.{h,cpp}`, `tile_editor_dialog.{h,cpp}`, `in_game_screen_tile_editor.cpp`; `tile_editor.*` and `teleport_editor.*` lang keys in `general.hba`.

**Fixed**
- `dropdown::set_options` clamped the selection to `size - 1` before checking for an empty list, so an empty list asserted in Debug (`std::clamp` with low > high); the editor hit it by opening before the table arrived.
- A GM's middle click turned the player toward the clicked tile before the server answered, so with `/teleport` off it changed a running player's direction; the turn now happens in `begin_warp`, only when the GM teleport is granted.
