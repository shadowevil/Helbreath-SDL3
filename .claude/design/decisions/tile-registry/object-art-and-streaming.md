# map objects: the object registry, the art pak, in-world render and streaming

_Split out of `.claude/design/decisions/tile-registry.md` to keep lookups cheap; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._

**Objects - world objects (IN PROGRESS, 2026-06-14).** The map object layer (the `.amd` object
ids/frames, split to the `<name>.mapobj.json` sidecars at conversion) gets the SAME treatment as
tiles: an append-only **object registry** (stable source of truth), objects referenced by a stable
**display id** decoupled from the original `object_id` load order (mirroring the item system); a
compact **objects.pak** (the tile-pak analog); the server **streams** objects to clients in their
AOI; the client renders them. Phased O1-O5.

**Crucial finding:** objects are NOT a separate sprite space - in the original, `object_id` indexes
the SAME `m_pTileSpr[1000]` array `floor_id` does (one `MakeTileSpr` load order, Game.cpp 3482-3532).
So the object->(pak,sprite) table IS the tile band table, just without the 32x32 floor filter and
with the tree/object/building bands the floor path drops; `sprite = object_id - band.base`.

**Decisions (user, 2026-06-14):** (1) **Shadows excluded** - the maps never place shadow ids (the
original derived tree shadows at draw time at id+50, plus a tiny per-id projected-shadow case); the
object band table omits TreeShadows (base 150) and the structures1 shadow slots (51/55), so nothing
shadow is registered, packed or streamed. (2) **Ground decals included** - the dominant low ids
6/7/9 (grass/flowers/decals, ~80% of placements) stream as normal objects. (3) **Animated objects
deferred** - v1 is static keyed (colorkey->alpha) sprites; the additive/animated class (fires, lit
windows) is a later slice.

**O1 BUILT - object registry + translation table.** Shared `object_registry`
(`shared/game/object_registry.{h,cpp}`): append-only, keyed on (object_id, frame) -> a dense stable
`display_id`, each entry recording source pak/sprite + per-frame width/height/pivot + category
(objects are variable-size and pivoted, unlike uniform 32x32 tiles, so size/pivot are persisted;
`object_sheet_cell_of` gives the runtime (sheet, frame) by the same arithmetic tiles use,
`objects_per_sheet`=256). The `assetc objreg` command (`object_build.cpp`) scans every
`<name>.mapobj.json`, resolves each (object_id, frame) via the object band table (full load order
minus shadows; last band wins on overlap), reads the cell size/pivot from the source pak, and grows
the registry - the translation table from raw 1999 object ids to display ids (raw sidecars left
untouched as provenance). On all 79 maps: 53,110 placements -> **1,462 distinct objects** registered
(object 573, decal 424, building 423, tree 42). 69 placements are unresolved and drawn as nothing,
faithful to the original's null guard (out-of-range tree frames + a few building ids). Degenerate
frames are skipped: some building pak frames store a **negative** width/height (e.g. Tile382-387
sprite 0 frame 0 = height -382) that rolls over to ~65000 read unsigned - read signed and skipped
(these 5 ids = 21 placements total). `working/reference/analysis/map_data/object_registry.json` is the persisted table.

**O2 BUILT - objects.pak + screenshot test.** `assetc objects` (`main.cpp`, the analog of `assetc
tiles`) bakes every registered object into one compact pak in display_id order: each a variable-size
cell cropped at the source frame rect, the per-sheet **colorkey (first pixel) baked to alpha 0** (the
'keyed' class - the original's PutSpriteFast rule; RGB kept under), carrying the source pivot, shelf-
packed (`pack_sheet`) into sprites of `objects_per_sheet`=256 so `object_sheet_cell_of` resolves each.
It self-verifies every display_id round-trips to a cell of the right size + pivot + pixel-identical
bake. Result: 1,462 objects in 6 sheets -> `stage/client/sprites/objects.pak` (~17 MB).
Verified visually - trees, buildings, props and decals all render with correct transparency + pivots
(a few low-id ground decals are solid opaque patches; per-pak colorkey tuning from
`working/reference/pak_editor_settings` is a later refinement).

**O5 in-world render - BUILT (server-streamed).** `in_game_screen` loads objects.pak once (the object
ART) and fills `m_map_objects` purely from the server's `object_appeared` / `object_vanished` stream -
the client NEVER loads object placements from files. (The earlier client-local feed that read
`.mapobj.json` was removed once O3/O4 landed; the client deployment carries NO `.mapobj.json`,
`.maptele.json`, `object_registry.json`, or db migrations - those are server / asset-pipeline data.
The per-side `deploy_assets` split now keeps `bin/client` clean BY CONSTRUCTION - see
`../world-objects.md` - so the client tree holds just `.map` tiles + the art paks +
fonts/lang.) Objects draw through the camera in a circular radius of
**1.5x the tile render radius (21 tiles vs the ground's 14)** - a large object (tall tree, building)
whose anchor tile is past the ground edge can still overhang far into view, so it is drawn before its
anchor enters the tile radius, otherwise it blips in as the player nears (user directive). Each draws
at the **same tile anchor the original used** plus the sprite's own per-frame pivot, with alpha, in a
painter's depth split by the player's row (objects on/behind the
player drawn before it, the rest after). The whole objects.pak (6 sheets, ~44 MB GPU) is resident -
no per-map atlas needed (objects.pak is small, unlike the 121 MB tiles). **Anchor (from the original
source):** the floor and the object share the anchor - `DrawBackground` draws the 32x32 floor at
`ix-16` (then blits with a `+sModX/+sModY` source offset) and `DrawObjects` draws the object at
`ix-16`, so both resolve to the floor tile's top-left; the object's pak pivot then positions it. In
our coords that is `origin + tile*32` (the floor tile's top-left, the same point draw_map uses) - no
extra offset. (A first cut wrongly subtracted another half-tile and floated objects onto the 4-tile
corner; corrected.) Verified in-world: `aresden` (1,938 objects) and `middleland` (14,808 objects)
render the world's trees/buildings/props correctly seated on the ground.

**O3 + O4 BUILT - server-streamed objects (world.db-backed since 2026-06-14).** The world server
OWNS and STREAMS map objects. **O3 (server load):** `map_service` loads each active map's objects at
boot with a single `SELECT object_id, x_pos, y_pos FROM gameobjects WHERE map = <name>` (since HB-0321: `gameobject_spawns`
{gameobject_id, x_pos, y_pos} per map, the display id resolved through the `gameobjects` catalog) against
`world.db` - the stored `object_id` IS the single store id (streamed verbatim as the display_id);
each gets a server instance id from a high `map_object_id_base` = 0x40000000 (so object ids never
collide with the low entity ids; the client keys both streams by one uint32). NO sidecar and NO
object registry is read anywhere in the running server. Verified counts: default 868, 2ndmiddle
1,957, middleland 14,808. (See `../world-objects.md` for the full pipeline.)
**O4 (streaming):** new protocol `object_appeared` (0x0086: object_id, display_id, x, y) and
`object_vanished` (0x0087) - objects never move so there is NO object_moved. `world_runtime` keeps a
per-session `known_object_ids` set parallel to the entity `known_ids`; `stream_objects` reconciles it
against the objects in the player's AOI (`object_aoi_radius_tiles` = 30, past the client's object
render radius at the locked 1.25x zoom - see `../camera-zoom.md`), called on enter (`announce_enter`) and
after each accepted step (`broadcast_move`).
The interest CENTER is the player's own authoritative tile (anti-maphack, same as entities).
**Client:** the networked path never loads objects locally - `m_map_objects` is filled by
`object_appeared` and drained by
`object_vanished`, keyed by server object id, then drawn by the existing render. **Verified end to
end** by `client_enter_verify`: a real client entered the world and rendered the spawn's objects -
and because the networked client never loads objects locally, every object on screen was streamed by
the server.

**Remaining (refinements, not blocking):** a server-side spatial bucket index (the AOI query is a
linear scan for now); full Y-sort of objects against all entities (currently a player-row split);
per-pak colorkey tuning for a few solid decals; animated/additive objects (deferred from v1).

**Adding object art safely (filed 2026-09-30, wave 3 batch w3c3; from `src/client/object_display_ids.h`).** An object
`display_id` is DERIVED BY ARITHMETIC from the cell its art was baked into (`object_sheet_cell_of`), not stored in any table,
and the build-time tool that minted these ids (`assetc objreg`, above) is no longer in the tree, so nothing else in tracked
source says what an id draws; `object_display_ids.h` is the durable record of the named ones and a name is added there when
art is. **Append to the END of the LAST object sheet only.** Inserting earlier silently renumbers every later object, and
`world.db` holds about 50,794 `gameobject_spawns` rows that reference these ids by number; the arithmetic also assumes every
earlier sheet is exactly full, so measure the frame counts before appending (1030 was the last id in use before the
mailboxes: sheets 00-03 hold 256 each, 04 holds 6, then two mailbox frames took 1031 and 1032 - `art-derivations.md`). The
per-id shadow and tree tables are generated from the data (`src/tools/scripts/gen_object_shadow_table.ps1`,
`gen_object_tree_table.ps1`) and are sized to the last id they were generated for; an id past them takes the defaults.

