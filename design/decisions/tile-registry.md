# map tile registry + single tile_id encoding (2026-06-13)

_Split out of `design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves._


Map tile storage is decoupled from the original sprite load order via a stable **tile
registry** (the same indirection the item system uses for `"full_helm"`-style ids). User
directive: 1:1 faithful `.amd -> .map`, a registry that is the single source of truth, and
a conversion table so converted maps stay true to the source.

- **Tile registry (source of truth), built MAP BY MAP (user directive).** The registry
  (`reference/analysis/map_data/tile_registry.json`) is the persisted, **append-only** source of truth,
  grown one map at a time rather than in a single global sweep. Processing a map enumerates
  its distinct ground tiles - a distinct tile = a unique `(original floor_id, frame)` pair -
  and appends any newly-seen pairs as the next free **`tile_id`** (reusing ids for pairs
  already registered, so tiles dedup across maps). Each entry is
  `tile_id -> { floor_id, frame, pak, sprite, category }`; the `pak`/`sprite` (provenance) is
  resolved from the original load order (a clean-tile band table mirroring `MakeTileSpr`).
  Stability comes from the file being persisted - existing `tile_id`s never move; new maps
  only append. This replaces the 1999 client's hardcoded load-order array with explicit,
  ownable data. (Totals across all 79 maps, now converted: 256 distinct floor sprites, 43,245
  distinct `(floor_id, frame)` pairs registered; `default` alone uses 20 floor ids / 2,131 pairs.)
- **32x32 only; non-32x32 ignored (user directive).** Only frames that are exactly 32x32
  are tiles. A floor cell whose source sprite is not a 32x32 tile - a building/object part
  the original chopped into the floor layer (e.g. the `Tile370-381 / 382-387 / 422-429`
  building paks) - is **ignored**, stored as `tile_id` 0 ("no tile"), and revisited when
  objects are tackled. The clean-tile band table excludes the object/tree/shadow ranges and
  those building paks. (The `Tile462-473 / 474-478 / 479-488 / 523-530 / 531-540` bands are kept
  as active clean tiles, per the band table in `map_convert.cpp`.) `default` has zero ignored cells.
- **Single `tile_id` per tile in the `.map`.** The compiled `.map` stores ONE `tile_id`
  (u16) per tile instead of the original two values (`floor_id` u16 + `floor_frame` u16) -
  lossless via the registry, and **2 bytes smaller per tile**. `u16` suffices (43,245 used
  pairs < 65,536). The attributes plane (blocked/farm/water) is unchanged; water is still
  baked from `floor_id == 19` at conversion time (the converter still sees the source
  floor_id before mapping to `tile_id`).
- **`.amd -> .map` conversion table.** The registry is itself the
  `(floor_id, frame) -> tile_id` table the converter uses. Conversion is provably faithful:
  the round-trip test maps every `.map` `tile_id` back through the registry to
  `(floor_id, frame)` and compares to the source `.amd` tile-for-tile (ignored / `tile_id` 0
  cells excepted, by design).
- **Why a single id + a registry: a RUNTIME per-map GPU atlas (user directive).** The GPU
  only ever holds the **active map's** tiles. On map load the client collects that map's
  distinct `tile_id`s, decodes just the source cells they need, **grid-packs** them (trivial
  - every tile is a uniform 32x32) into one RGBA buffer, and uploads it as a SINGLE texture;
  every visible tile then samples that one texture -> one GPU batch (no multi-batching). On
  map change the atlas is freed and rebuilt. No pre-baked global atlas asset; re-skinning is
  picked up at the next map load. The dense `tile_id` is the atlas cell handle. (`default`'s
  2,131 tiles -> ~8.7 MB atlas vs ~179 MB for a global one.)
- **Re-working tile art is then a pure registry/art job.** The 256 underlying tile sprites
  can be re-skinned or reorganized without touching any map: maps key on stable `tile_id`s,
  the registry binds `tile_id -> (sprite, frame)`, and only the art binding (and the atlas)
  changes. Maps never break; `tile_id`s never move.

**H1 BUILT (2026-06-13).** The shared `tile_registry` module (append-only load/save +
`(floor_id,frame)<->tile_id` lookup, `category` field) and the registry-driven `.amd -> .map`
converter are done; the `.map` format is now HBM1 v2 (single `tile_id` plane). `default` is
converted map-by-map: 28,900 tiles, 2,131 registered, 0 ignored, round-trips tile-for-tile,
283 KB -> 14.2 KB (95% smaller). Gated by `src/tools/scripts/map_convert_verify.ps1`.

**Full map set converted - BUILT (2026-06-14).** All **79** original maps
(`reference/original/Files/MAPDATA/*.amd`) are now converted to `.map` + sidecars in one batch via
`src/tools/scripts/map_convert_all.ps1`, which follows the exact same per-map path as the first
`default` conversion - `assetc map <amd> <internal_name> <out.map> <registry> <tiles_dir>` with the
built-in round-trip verification - over the whole set in deterministic order, growing the single
append-only registry (`default`'s `tile_id`s did not move). **Internal name = the `.amd` stem
lower-cased** (the original capitalisation is stylistic; the lowercase name is the in-file identity and
the `.map` filename, e.g. `Abaddon.amd -> abaddon.map`, `CmdHall_1.amd -> cmdhall_1.map`). Result:
**79/79 round-trip-verified, 0 failures**; the registry grew from `default`'s 2,131 tiles to **43,245**
(256 distinct floor sprites); all `.map` files total **~1.3 MB** (vs ~31 MB of source `.amd`).
**14,556** floor cells across 8 maps are non-32x32 building/object parts stored as `tile_id` 0 (ignored
by design, revisited with objects) - the town maps have a few (`aresden` 54, `elvine` 48), the
battle/arena maps many (`btfield` 4934, `fightzone8` 3092, `huntzone1` 1868); most maps have zero. The
**52,240** object tiles and **838** teleport tiles went to the per-map `*.mapobj.json` /
`*.maptele.json` sidecars. Largest map: `middleland` 524x524.

The pipeline is complete and the maps are usable:
- **`tiles.pak` is rebuilt as part of the conversion pipeline** - `map_convert_all.ps1` always runs
  `assetc tiles` after converting, so the runtime tile art covers every registered tile, not just the
  first map's. It now holds all **43,245** tiles in **44** sheets, **~121 MB** (each re-verified 32x32 +
  opaque). This is a large binary that intersects the open assets-tracking (LFS vs untracked) decision.
  Verified a non-`default` map renders from it: `aresden` builds a 6,925-tile per-map atlas and draws the
  town (`ingame-test:aresden`).
- **Every map is registered ACTIVE in `world.db` with its initial spawn points** - migration
  `stage/server/db/world/0003_seed_all_maps.sql`, generated by `src/tools/scripts/gen_map_seed.ps1`. The
  spawn points are **parsed from the original 1999 per-map configs** (`reference/original/Files/MAPDATA/<map>.txt`,
  `initial-point = <index> <x> <y>`): **98** points across the 78 non-`default` maps (some carry several
  indexed points, like the original) plus `default`'s from v2, so every map has at least one initial
  spawn. The originals carry no facing, so direction defaults to south (4), the entity default. Verified:
  the world boots with **79 active map(s)** loaded and the starting spawn valid (`world_boot_verify.ps1`).

Remaining per-map content (not blocking): map **entry requirements** (level gates), day/night, BGM zone,
and mob generators from the per-map `.txt` are still unported. The object layer IS imported and rendered -
objects now live in the `world.db` `gameobjects` table and stream to the client (see *game objects in
world.db + client/server asset split*); the teleport layer (`.maptele.json`) is still unported.

**H2 BUILT (2026-06-13).** Runtime tile art is one compact pak (`stage/client/sprites/tiles.pak`)
built from the registry by `assetc tiles <registry> <out.pak> [tiles_dir]`: exactly the
registered tiles, in `tile_id` order, each a 32x32 **opaque** cell (no colorkey - tiles are
solid ground), split across sprites of at most `tiles_per_sheet` (= 1000, the pak frame cap)
and grid-packed. A `tile_id` resolves to its `(sprite, frame)` cell arithmetically via
`hb::shared::game::tile_sheet_cell_of` (shared by the tool and the client, in `tile_registry.h`)
- no extra table. Chosen over an opaque 1:1 copy of whole source paks because that shipped the
non-tile cells we explicitly ignore (~32 MB vs ~6.6 MB; e.g. `maptiles4` carried ~3 MB to
deliver just 36 tiles). `default`: 2,131 tiles across 3 sheets, 6.6 MB (smaller than the 8.7 MB of
raw tile pixels, thanks to PNG), every `tile_id` verified to round-trip to a 32x32, fully
opaque, pixel-identical cell. Gated by `src/tools/scripts/tile_art_verify.ps1`.

**H3 BUILT (2026-06-13).** The client draws the ground. `tile_atlas` (client) builds the per-map
GPU atlas: from `stage/client/sprites/tiles.pak` and the distinct `tile_id`s a map uses, it decodes
just those 32x32 cells (via `tile_sheet_cell_of`) and packs them into ONE texture uploaded once
(`default`: 2,131 tiles -> a single 1504x1472 / ~8.4 MB texture). `in_game_screen` loads the
`.map` locally on spawn (the static tile layout is a client asset; the server stays authoritative
for positions) and each frame draws the ground in a **circular radius of 14 tiles** around the
player, the player's own tile centered on the foot anchor. Per the user's clarification the
radius is a RENDER margin, not a visible edge: 14 tiles reaches past every screen corner (~12.7
tiles), so the whole view is always covered and the drawn boundary stays off-screen - headroom for
multi-tile objects and smooth scrolling. No edge fade/cutoff is needed (the boundary is never
seen). A missing map or tile pak is non-fatal (player still drawn, no ground). Verified by
`src/tools/scripts/client_enter_verify.ps1`: the enter-world run lands the character standing
on `default`'s town ground (screenshot `build/screenshots/enter_world.png`). Movement, the camera,
objects, and other entities are later slices.

**H3 debug diagnostics (DEF_CLAUDE_TESTING only).** Three debug aids on the in-world screen, all
debug-build only: a tile-seam grid + player-tile outline (toggle `g`, default on); a top-left perf
overlay showing the frame rate (current / average / 1% low, refreshed once per second over a rolling
frame-time window so the readout is stable), the real per-frame *draw* time measured inside `render()`
(uncapped by vsync, so it reflects true cost), and the tile-draw count; and a whole-map overview
(toggle `v`, default off) that scales the entire map to fit via a new debug-only renderer
`set_render_scale` (SDL_SetRenderScale) and draws every tile - the worst case. Perf finding on
`default` (170x170): normal radial play draws 613 tiles in ~0.32 ms; the whole map is 28,900 tiles
in ~15.6 ms (~0.54 us/tile, ~47x tiles -> ~49x time, i.e. linear in unbatched draw calls). So the
radial viewport has ~50x headroom, and the whole-map worst case nearly fills a 60 Hz frame - a flag
that batching would matter only if a single frame ever needs to draw on that scale (it does not).

**Minimap (REBUILT 2026-06-15; supersedes the 2026-06-14 runtime-bake design).** A player-centered,
zoomable corner minimap backed by **pre-baked per-map LOD pyramid paks** - the runtime no longer bakes
anything. The earlier design box-averaged a coarse overview from the tile atlas incrementally at map
entry; once the maps were composited offline (the missing-terrain fix exposed the full ground) that
whole machinery was deleted and replaced with a thin pak viewer.

- **Per-map pyramid pak (assetc `minimap` -> `minimap-pak`).** `assetc minimap` composites each map's
  ground + streamed objects to a 16 px/tile PNG (`build/minimaps`, inspection only); `assetc minimap-pak`
  turns each into a **4-level LOD pyramid pak** at `stage/client/sprites/minimaps/<map>.pak`. The
  **finest level is fitted by DIMENSION to 2096 px** (the larger side), NOT by px/tile - a px/tile cap
  shrinks small maps into uselessness, whereas a dimension cap lets big maps land near 4 px/tile
  (middleland 8384 -> 2096) while small maps keep proportionally more detail (a base already under the
  cap is left alone; the only upscales are a couple of maps ~9% under). The other three levels are
  2096/2, /4, and **the whole map at the 170 px widget size** (full zoom-out). Each level is one whole
  image (a pak sprite); **NO chunk grid** - chunking stored as frames into one image gives no streaming
  benefit (you still upload the whole level), and a true tile quadtree blows the pak's 1000-frame cap on
  the big maps (middleland's finest would be 64x64 = 4096 tiles). Real per-tile streaming is deferred to
  the future full-screen pan/zoom view, which will re-bake the base as separate tile images.
- **Runtime is a thin LOD viewer (`minimap.h/.cpp`), no bake.** `load` decodes the three minimap levels
  (1048/524/170 for a 2096-finest map; sprite 0, the full-view level, is skipped - the corner widget
  never needs it) to GPU textures. `draw` blits a **clamped source sub-rect** of the chosen level
  (sliding source, never chunks; the source is clamped to the level bounds because `draw_scaled` does
  not clamp). Three zoom modes - **+/- keys** (and the wheel over the widget) cycle them: zoomed-in
  (finest level, a widget-size window), mid, and full-out (the whole-map level). The **player marker
  stays centered and the view slides under it**, sliding to the player's real spot only at map edges
  (where the window clamps) and re-centering fluidly when the player moves back in - one clamped window
  expresses all of that. A map with **no pak (an interior) loads empty and the widget is hidden entirely**
  - `draw` is a true no-op (not even the framed box), and the input hit-tests gate on `is_empty()` so that
  corner is just part of the world: the wheel/+/- do not zoom and a click there walks the player as normal.
- **Why 4 levels / 2096 finest / dimension cap:** the finest level doubles as the source for the future
  full-screen pan/zoom map (user-confirmed 4 px/tile is acceptable for middleland, the biggest map);
  the corner widget itself only uses the three coarser levels. The full set is large (~663 MB across 47
  maps, dominated by the 2096 full-view levels) - **tracked/committed** (`stage/client/sprites/minimaps/`,
  per the user decision; regenerable from the maps if ever needed), shipped to `bin/client` by the normal
  client deploy (those run-side copies ARE gitignored). Verified on `default` (full / mid / max-zoom
  captures) and the end-to-end client enter; only the 47 exterior maps have paks (interiors degrade to no
  minimap).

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
(these 5 ids = 21 placements total). `reference/analysis/map_data/object_registry.json` is the persisted table.

**O2 BUILT - objects.pak + screenshot test.** `assetc objects` (`main.cpp`, the analog of `assetc
tiles`) bakes every registered object into one compact pak in display_id order: each a variable-size
cell cropped at the source frame rect, the per-sheet **colorkey (first pixel) baked to alpha 0** (the
'keyed' class - the original's PutSpriteFast rule; RGB kept under), carrying the source pivot, shelf-
packed (`pack_sheet`) into sprites of `objects_per_sheet`=256 so `object_sheet_cell_of` resolves each.
It self-verifies every display_id round-trips to a cell of the right size + pivot + pixel-identical
bake. Result: 1,462 objects in 6 sheets -> `stage/client/sprites/objects.pak` (~17 MB). **Automated
screenshot test** (`object_gallery_verify.ps1` + a DEF_CLAUDE_TESTING `objects-test:<category>`
gallery screen): renders each object class on a magenta backdrop so the keyed transparency is obvious.
Verified visually - trees, buildings, props and decals all render with correct transparency + pivots
(a few low-id ground decals are solid opaque patches; per-pak colorkey tuning from
`reference/pak_editor_settings` is a later refinement).

**O5 in-world render - BUILT (server-streamed).** `in_game_screen` loads objects.pak once (the object
ART) and fills `m_map_objects` purely from the server's `object_appeared` / `object_vanished` stream -
the client NEVER loads object placements from files. (The earlier client-local feed that read
`.mapobj.json` was removed once O3/O4 landed; the client deployment carries NO `.mapobj.json`,
`.maptele.json`, `object_registry.json`, or db migrations - those are server / asset-pipeline data.
The per-side `deploy_assets` split now keeps `bin/client` clean BY CONSTRUCTION - see *game objects in
world.db + client/server asset split* - so the client tree holds just `.map` tiles + the art paks +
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
corner; corrected.) Verified in-world: `ingame-test:aresden` (1,938 objects) and
`ingame-test:middleland` (14,808 objects) render the world's trees/buildings/props correctly seated
on the ground (screenshots in `build/screenshots`).

**O3 + O4 BUILT - server-streamed objects (world.db-backed since 2026-06-14).** The world server
OWNS and STREAMS map objects. **O3 (server load):** `map_service` loads each active map's objects at
boot with a single `SELECT object_id, x_pos, y_pos FROM gameobjects WHERE map = <name>` against
`world.db` - the stored `object_id` IS the single store id (streamed verbatim as the display_id);
each gets a server instance id from a high `map_object_id_base` = 0x40000000 (so object ids never
collide with the low entity ids; the client keys both streams by one uint32). NO sidecar and NO
object registry is read anywhere in the running server. Verified counts: default 868, 2ndmiddle
1,957, middleland 14,808. (See *game objects in world.db + asset split* below for the full pipeline.)
**O4 (streaming):** new protocol `object_appeared` (0x0086: object_id, display_id, x, y) and
`object_vanished` (0x0087) - objects never move so there is NO object_moved. `world_runtime` keeps a
per-session `known_object_ids` set parallel to the entity `known_ids`; `stream_objects` reconciles it
against the objects in the player's AOI (`object_aoi_radius_tiles` = 30, past the client's object
render radius at the locked 1.25x zoom - see *camera zoom*), called on enter (`announce_enter`) and
after each accepted step (`broadcast_move`).
The interest CENTER is the player's own authoritative tile (anti-maphack, same as entities).
**Client:** the networked path no longer loads objects locally (that is gated to the server-less
`ingame-test` harness only); `m_map_objects` is filled by `object_appeared` and drained by
`object_vanished`, keyed by server object id, then drawn by the existing render. **Verified end to
end** by `client_enter_verify`: a real client entered the world and rendered the spawn's objects -
and because the networked client never loads objects locally, every object on screen was streamed by
the server.

**Remaining (refinements, not blocking):** a server-side spatial bucket index (the AOI query is a
linear scan for now); full Y-sort of objects against all entities (currently a player-row split);
per-pak colorkey tuning for a few solid decals; animated/additive objects (deferred from v1).
