# object footprints: per-object tile layout, and object blocking out of the map files (DESIGNED, HB-0321)

_Status: BUILT (HB-0321 done; `src/shared/game/object_footprint.h`). Designed 2026-10-03. Research by a read-only planning agent over the 79 `stage/shared/maps/*.map`
files, the `gameobjects` / `maps` / `map_teleports` sections of `stage/server/db/world/data/0005_seed_world_content.sql`
and `working/reference/analysis/map_data/object_registry.json`. User request (2026-10-03): "we need to author a json
specifically for gameobject tile positions and layout, so that when we spawn them in game, they take up the space they
are supposed to based on the point of origin ... This would also need to include modifying the map files to remove the
existing gameobject unwalkable tile positions."_

## 1. Today

- Blocking is ONE bit in the map file: `map_flags::blocked = 0x01` (`src/shared/game/map_file.h:64`), from the 1999
  `.amd` byte-8 bit `0x80`. Terrain and object blocking share it; there is no per-tile reason and no object plane. In 1999
  objects had no footprint: authors painted blocking by hand and objects were only drawn.
- Readers all go through `map_data::is_blocked / is_walkable / is_passable`: server step validation, spawn/login checks,
  NPC A* and the region map (built once at boot), spell/field/teleport landings, boot self-check; client click-to-move A*,
  rain masking, debug tints; `load_probe`. The minimap is baked art and reads none of it.
- Placed objects (`hb_world.gameobjects`) block NOTHING at runtime: the server loads them only to stream them
  (`map_service.cpp:258-277`), the client only draws them.

Measured (79 maps, 50,794 placements, 3,122,376 tiles, 1,912,935 blocked):
- Anchors on blocked tiles: trees 99.5%, buildings 100%, props 72%, decals 13.9% (background level).
- Trees blocked exactly their anchor tile (41 of 42 tree ids infer to `(0,0)`); buildings show a stable diamond core.
- Footprints inferred at >= 90% blocked over >= 3 placements: 253 prop ids (largest 21 tiles), 8 building ids; 98 prop ids
  block nothing consistently (walk-over); 22 "decal" ids block their anchor (likely mis-categorised); 241 ids with < 3
  placements need hand review.
- The union of footprints covers 17,629 blocked tiles (0.92%); 144 footprint tiles are walkable today and would become
  blocked; 1 teleport source tile lies inside a footprint (elvfarm 158,229).
- Floor art cannot separate the two kinds (dominant floors are mixed: floor 0 is 40% blocked, 300 is 73%).

**Method:** derive each object's footprint from its placements, review it, then strip exactly the blocked footprint tiles
(excluding water) from the map files, recording what was stripped.

## 2. Data

> **Superseded table design (user, 2026-10-03):** "if we instead create a store of gameobjects and rename the current
> gameobjects to gameobjects_spawned - we can then link each gameobject by id to the client and footprint and spawned
> seamlessly." Name ruled: `gameobject_spawns` (matches `creature_spawns`). So hb_world gets:
> - `gameobjects` - NEW catalog, one row per object type; its own `id`, a UNIQUE `display_id` (the client art id the
>   server streams; no wire change), `category` (`gameobject_category` in `shared/game/gameobject.h`) and 0/1 flag columns
>   (v1: `footprint_reviewed`). BUILT 2026-10-03 (baseline 0006 + before_schema 0007).
> - `gameobject_spawns` - today's `gameobjects` renamed (placements: map, x, y), `gameobject_id` FK -> `gameobjects.id`.
> - `gameobject_footprints(gameobject_id FK, dx, dy, PK all three)` - BLOCKED tiles only, offsets from the placement tile.
> Authoring is a local web tool in this repo (render the sprite at its pivot over the tile grid, click each covered tile
> blocked / walk-behind, pre-filled from map data), saving to the authored JSON that generates the data migration. The
> `object_shapes` / `object_shape_tiles` names below are replaced by these; the rest of this section stands.
>
> **Client side (user, 2026-10-03):** "on the client we can create a object_displayid value for each client side object,
> and in the gameobjects table we can add a column specifically for "object_displayid"" -> the catalog `id` is its own
> key and `gameobjects.display_id` (column name ruled `display_id`, UNIQUE for v1) is the client display id the server streams. "That would be good for a json
> inside tiles.hba" -> the client keeps its own object registry as a JSON in `tiles.hba`, keyed by display id: the
> sprite sheet + frame it draws, and per-object art facts (tree, casts shadow, light) - replacing the `objects_per_sheet`
> arithmetic in `object_display_ids.h` and the generated `object_tree_table.h` / `object_shadow_table.h` (HB-0323). Client
> owns it; the server never reads it.
> `light_emitters.json` STAYS (user: "Some light_emitters won't be gameobjects, so it needs to stay, just adapt"): it
> already keys lights by display id (`"object_id"`) or ground tile (`"tile_id"`, torch art baked into tiles). Adapt it:
> rename `"object_id"` to `"object_display_id"`, validate each against the client registry at load, and remember its
> positions are art-local px, so re-authoring a lit object's frame moves its lights.


- **Runtime store: hb_world** (the server is authoritative and reads no `.hba`): `object_shapes(display_id PK,
  shape_flags)` + `object_shape_tiles(display_id FK, dx, dy, PK(display_id,dx,dy))`. Int keys only. A shape with zero
  tiles = reviewed, intentionally walkable.
- **Client gets it through the cache**: new structure resource `object_footprints = 7` (`protocol.h` ids 7-9 are free),
  served by `cache_service` - one owner, per the string/data ownership rule.
- **Authored JSON** (the human source) in the sql area, proposed `stage/server/db/world/authoring/object_footprints.json`;
  a generator emits `stage/server/db/world/data/NNNN_object_footprints.sql`, and `--export` dumps hb_world back to JSON so
  the two never fork. Check first that the migration runner ignores non-`.sql` files (`deploy_assets.ps1:96` mirrors
  `server/db`).

```json
{ "version": 1, "objects": [
  { "display_id": 212, "flags": 1, "tiles": [[0,0]] },
  { "display_id": 1015, "flags": 1, "mask_origin": [-7,-4],
    "mask": ["....####....", "..###@####.."] },
  { "display_id": 9, "flags": 0, "tiles": [] },
  { "display_id": 1032, "mirror_of": 1031 } ] }
```

- Offsets are relative to the placement anchor (`gameobject_spawns.x_pos/y_pos`). `tiles` for small shapes; `mask` +
  `mask_origin` for buildings (`#` blocked, `.` free, `@` anchor blocked, `o` anchor free; the validator checks `@`/`o`
  sits at `-origin`). `mirror_of` (dx negated) is authoring sugar the generator expands.
- Flags: `blocks_movement = 1` in v1 (enum in a new `shared/game/object_footprint.h`); `blocks_sight` and `depth_row`
  reserved.
- **Missing entry = no runtime blocking and no strip**, so a forgotten id behaves exactly as today. A coverage report lists
  placed non-decal ids with no entry (about 606: 547 prop, 42 tree, 17 building) until it is empty.
- **Proposer** `src/tools/scripts/propose_object_footprints.py` (read-only): >= 3 placements -> offsets blocked in >= 90%
  with per-tile frequencies and the disagreeing placements; < 3 -> the 8-connected blocked area holding the anchor, clipped
  to the sprite rect, `confidence: low`, or `needs_hand_authoring` when it merges with terrain (city halls inside walls).
  Reports tiles explained per map, the newly blocked tiles, teleport/spawn overlaps and embedded placements. The user
  reviews in game with a footprint tint.

### 2.1 Covered vs blocked (user, 2026-10-03)

> "Specifically the places where the object would overlap a tile which we should be able to render and calculate.
> Buildings will be difficult because some buildings are not as uniform and they have specific angles and overlapping
> tiles that are actually walkable because we are simulating being behind said object. Not all objects are constrained
> to their own tile. Some overlap others, to give depth."

So a footprint has two layers, and they differ on purpose:
- **covered** - every tile the drawn sprite overlaps at its anchor + pivot. COMPUTED from the art (sprite rect, alpha,
  pivot), never authored; it is what depth/occlusion work can use later (e.g. fading an object the player stands behind).
- **blocked** - the subset the object actually stands on. AUTHORED. Tiles that are covered but not blocked are
  **walk-behind**: the player walks there and is drawn behind the object. For trees and small props blocked is usually
  the base tile(s); for buildings it is an irregular, angled shape and must be hand-authored.

The JSON stores only `blocked` (plus flags); `covered` is derived at load or bake time from the same art the client
draws. The review sheet renders, per object: the sprite at its pivot over the tile grid, covered tiles outlined, the
proposed blocked tiles filled, and the map-data frequency per tile, so a reviewer sees walk-behind directly.

### 2.2 The draft rule (user, 2026-10-03)

> "Is it possible to keep what is currently walkable today? But only the tiles that contain some percentage of the
> object?" ... "tree's only get 1 block tile, the trunk."

Every draft the user reviews in the footprint editor comes from this rule; nothing the rule drafts was walkable today:
- **Trees**: the anchor tile only. It is the trunk: blocked at 98-100% of placements for every tree type.
- **Everything else**: a tile is blocked when the art covers at least **25%** of it (alpha >= 128) AND it is blocked
  at **every** placement today.
- **Never** a tile that is a teleport source or destination or a spawn point at any placement (building 56, d1027:
  three gate tiles freed).

Result (1,032 placed types): 4,602 blocked tiles, with 0 tiles newly blocked. Measured cut-offs, as tiles blocked /
types that block: any pixel 5,271 / 469; 10% 4,919 / 448; 25% 4,596 / 383; 50% 4,088 / 281. At 50% most trees lose
their trunk tile, so 25% was chosen. An agent's art-first drafts came first and are kept in backup set
`20261003-213047-hb0321-agent-drafts`; its list of 257 uncertain objects is in HB-0321.

## 3. Runtime

- **Server** (`map_service::load`): after `load_map_objects`, set a runtime-only bit `map_flags::object_blocked = 0x10` on
  each footprint tile; `is_blocked` tests `blocked | object_blocked`, so every call site picks it up unchanged. The region
  map is built after, so it includes them. A lazily allocated u8 ref-count plane handles future spawn/despawn; a
  `place_object` / `remove_object` updates bits and rebuilds that map's region map.
- **Validation at boot**: refuse when a footprint covers a teleport source or spawn point, or a stripped tile has no
  covering footprint; warn on shapes for unplaced ids, oversized offsets, off-map tiles.
- **Cost**: about 18k tile writes at boot; no hot-path change.
- **Client (required)**: read cache 7, apply the bit on `object_appeared`, keep until map change. Without it a stripped
  map makes click-to-move plan through trees and loop on server rejects. Footprint tint in `draw_tile_tints` for authoring.
  Limit: knowledge is the 30-tile object AOI.
- **Packets**: none new; one cache contract (resource id 7 + blob layout) agreed by client and server first.

## 4. Map file migration

- No `.map` writer exists (files come from the user's hb-mapworkshop): add `save_map` to `shared/game/map_file` with a
  round-trip test, and a console tool `src/tools/map_footprint_strip/`.
- Strip per map: `S = (blocked AND F) minus water`, `F` = union of that map's `blocks_movement` footprints. Clear `blocked`
  on `S`, recompute `content_hash`, write a new section 4 `strip_record` with the indexes of `S`.
- Verify: tile plane byte-identical; attributes identical except bit 0x01 on `S`; `S` subset of `F`; effective blocking
  after = before plus exactly the reviewed newly-blocked set; `--unstrip` restores the original planes; re-running is a
  no-op; boot hashes and region counts pass; tester walks into trees and buildings.
- Rollback: `--unstrip` from the record, a `backup.py` set of the 79 maps (~1.1 MB), git.

## 5. Phases

| phase | work | owner |
|---|---|---|
| P0 | decision doc; agree the server-sql table shape and the client-server cache contract | PM |
| P1 | proposer + report; user review of ~606 ids | PM (tool) + user |
| P2 | the two tables in `world_model.cpp`, generator -> data migration, `extract_world_seed.py` learns them | sql |
| P3 | `object_footprint.h`, runtime bit, load + validation, cache resource 7, self-tests | server |
| P4 | client consumes cache 7, applies on appear, footprint tint | client |
| P3+P4 | lands with no behaviour change beyond the reviewed newly-blocked tiles | test |
| P5 | `save_map` + strip tool; backup; run; commit maps | server (shared writer) + PM |
| P6 | section 4 verification, in-game walk test | test |

## 6. Risks

- Anchor, pivot and footprint are coupled: moving a building anchor N tiles (the legacy 0054 method) must shift its
  footprint `dy` by -N; the boot strip check catches a forgotten shift.
- Teleport inside a footprint (elvfarm 158,229) - boot refuses until resolved.
- Embedded buildings (3,202 placements touching other blocking) need hand-authored footprints.
- 144 newly blocked tiles (19 of them tree anchors) are each a deliberate decision.
- hb-mapworkshop re-saves may drop section 4 or re-paint blocking: the workshop should keep unknown sections (user's repo).
- The proposer reads gitignored `working/reference/...` data a fresh clone lacks.
