# authored light fixtures, and a light painter (BUILT: HB-0720 done; plan as written 2026-10-22)

HB-0720. Investigated 2026-10-22 in a side session of the water shader branch (`dev-27-water-shader`, HB-0714).
The user asked for: "start a side conversation looking into lighting and how we can add lighting to tiles similarly
to how we are adding the water shader? We already have a lighting system, so we just need to tap into it. Some light
fixtures are objects, some are tiles. I want to be able to author them like we are doing here."

**The aim, in the user's words:** "Similar to the water shader - I want to be able to designate a light source, and
adjust it's intensity, fitting nicely into the system already in place." And: "Try not to invent the wheel."

**The short version.** The lighting system, its data file and its loader already exist: `data/light_emitters.json`
in `tiles.hba` feeds `gather_object_lights`. Today it has two fixtures, and both were placed by typing pixel offsets.
What is missing is mostly the tool: the water painter's frame, with a gizmo that places a light and an intensity
slider. The client changes are listed in sect. 5.

## Contents
0. Decisions (user, 2026-10-22)
1. What already exists (reused as-is)
2. Findings: the fixtures in the art
3. Data model: the existing file, a few additions
4. The tool: the water painter's frame, a light gizmo
5. Client changes
6. Phases
7. Open questions for the user

## 0. Decisions (user, 2026-10-22)

1. **A separate tool.** "Separate tool woudl be best."
2. **Lamps stay as they are.** "Lamps will be an authored type, such as they are now." Lamps are authored entries in
   `light_emitters.json`, as today, with no new type system ("Try not to invent the wheel").
3. **Painted-on lighting is decided case by case.** "We will address case by case basis, what I would want you to do
   is gather up what looks like painted on lighting, and we can go from there." The gathered cases are in sect. 2.
4. **Animated sources follow their frames.** "Campfire would follow it's frames. Any animated object or item would
   follow it's designated lighting source."
5. **No cap until measured.** "Uncapped until measured."
6. **Tile fixtures move to objects.** "They have been authored to an object, so we can remove them and add them to an
   object now." The dungeon wall lamps turned out to be tile art (sect. 2); decision 10 lights them as tiles, so
   this decision covers the fixtures that are already objects.
7. **Indoor maps are out of scope.** "We can ignore indoor maps which are documented in a json file", because "Indoor
   environments do not get lighting to allow for the natural map light to take effect." The maps on `indoor_maps` in
   `map_environments.json` are skipped everywhere.
8. **A light tile carries its neighbours.** "When we grab light tiles, we grab the tiles around it as well." A painted
   lamp spans several tiles; the glow spills over its borders. The finder grows each hit over the neighbouring lit
   tiles, and the tool treats that cluster as one fixture.
9. **Dungeon wall fixtures are in scope.** "Dungeon maps also have lighting fixtures on their wall. So broaden your
   search." Done: sect. 2.
10. **Lights are keyed by tile, or by map position.** "If we can enhance how we do light_emitters, by tile or by map
   tile position and pixel position on said map, so if another map uses that same tile, it gets the same effect?"
   Yes. A `tile_id` entry lights that tile on every map that uses it. A `map` entry lights one spot (map, tile x/y,
   pixel offset) for the one-offs. Sect. 3 has the details. This settles open question 1 toward tiles.
11. **Objects are the simple case; tiles get the special handling.** "For objects, it should be fairly straight
   forward. Tiles are the only ones that will need special handling." Objects use today's `object_id` path, and only
   authoring is new. The tile-only work is:
   - the neighbour cluster (decision 8)
   - one anchor tile per cluster
   - offsets that reach into neighbouring cells
   - the map-load scan
   - `map` overrides
   - a check that flags an anchor tile placed outside its cluster, which would light a spot that has no lamp painted
12. **The ground pool is controllable on its own.** "We also want to be able to control the light pool" / "On the
   ground". The pool is the light the fixture lays on the ground, apart from its flame and halo. Most of its controls
   already exist; two are added (sect. 3, "the ground pool").
13. **Shadows follow the pool, and the flame hides behind sprites everywhere.** "Shadows follow the pool, and the
   flame depth test applies to every lamp, including 480 and 583." The shadow claim reads the pool's strength
   (`pool_scale`), not the flame's. The halo and core are depth-tested for every light, so the two existing lamps
   change too. Their phase 1 check becomes "unchanged in a night capture with nobody in front; hidden by a player in
   front".
14. **No item gives light; the campfire is authored, the crystals are not.** "At this time no item gives light.
   Campfire yes, crystals no." There is no `item_id` key. The campfire (1038) is authored, per frame, ready for
   placement. The crystals (1033-1036) get no light. Decision 4's "or item" waits until an item needs one.

## 1. What already exists (reused as-is)

| piece | where | what it gives |
|---|---|---|
| authored light | `light_emitters.h:39-71` `light_source_def` | flame point (`x`, `y`), pool centre (`ambient_x`, `ambient_y`), pool radii in tiles, `brightness` (the intensity, capped at 4 for cost), `tint`, `flicker`, sway, cone, halo |
| loader | `light_emitters.cpp:107-117` | parses `object_id` and `tile_id` entries (tile entries load, but nothing reads them yet: `find_tile` has no caller) |
| object gather | `in_game_screen_lighting.cpp:262-328` | art origin = `tile_x*32 - object_anchor_offset + frame.pivot_x`; lit at night >= 0.35, out below 0.28 |
| the emitter | `light_controller.h:26-79` | radial pool, beam and field tiers, shadows (`produces_shadows`), occlusion by sprites in front |
| day and night | `light_source.h:128-155` | `time_strength`; `map_environments.json` pins indoor maps to noon and always-night maps to midnight |
| tile-light design | `decisions/shadows/placed-lights.md:86-92` | the 2026-07 scan, removed on 2026-07-28: one grid scan per map, view-culled per frame, positions relative to the 32 x 32 cell |
| test hooks | `hb_set_time_of_day` (`agent_mcp.py:1510`); pivot live reload (`helbreath_game.cpp:168,412`) | look at night on demand; the model for a live light reload |
| tool frame | `src/tools/water_painter/` | server on 127.0.0.1 with fixed routes and a write header; queue with groups; 35 x 35-tile area editor; game-view panel; Save all; the `export.py` pattern (sect. 4 says how much of it really carries over) |
| art and maps | water painter `painter_data` | tile sheets through hbacli (cached), `load_map` |
| placements | footprint editor `footprint_data.load_world` | object placements from hb_world (SELECT only), falling back to the seed |

**Cost:** about 0.12 ms per lit lamp, measured in Debug (5 lamps 2.00 ms, 15 lamps 3.33 ms;
`lighting-rework.md:96-131`). There is no emitter cap. Object lights are not view-culled.

## 2. Findings: the fixtures in the art

The scan ran 2026-10-22 over every object frame and ground tile, and every hit was checked by eye. The sheets are in
`build/lighting_candidates/` (gitignored), together with the scripts that made them, which are the starting point
for the tool's finder:
- `outdoor_candidates.png`: the outdoor groups
- `dungeon_wall_lamps.png`: the dungeon clusters A-I
- `tile_clusters.png`: neighbour grouping

**Outdoors, objects:**

| group | ids | placed (hb_world) | note |
|---|---|---|---|
| lamps (authored) | 480, 583 | 480: elvine 33, aresden 22. 583: default 7, druncncity 4, inferniaa 1 | as today |
| braziers | 725, 727, 728 | godh 45 | glowing bowl on a stone pillar |
| lit windows | 1024, 1025, 1028, 1029 | aresden 1 and elvine 1 for each pair | needs the glow mask (phase 4), case by case |
| crystals | 1033-1036 | unplaced | **no light** (decision 14) |
| campfire | 1038, 8 frames | unplaced | embers only; the light supplies the fire, per frame; **authored** (decision 14) |

**Dungeons, objects** (all 682 display ids placed on the dungeon maps were reviewed):

| ids | what | where |
|---|---|---|
| 143, 288, 289 | iron fire stand (bowl on a tripod) | icebound |
| 637 | green fire stand | druncncity |
| 646 | green lamp post | druncncity |
| 879, 911 | skull-bowl brazier on bone legs | inferniaa, inferniab |
| 583 | glass lamp post | druncncity 4 |

**Dungeons, wall lamps, in the tile art.** Each lamp is a cluster of 2 to 15 tiles (decision 8):

| | cluster | tile ids | placed | maps |
|---|---|---|---|---|
| A | 2 x 2, torch on rock | 9475, 9476, 9496, 9497 | 63 | aresdend1 20, elvined1 18, middled1x 12, middled1n 7, dglv2 6 |
| B | 2 x 2, lamp on brick | 15808, 15809, 15817, 15818 | 25 | toh2 16, dglv4 5, dglv2 2, dglv3 1, elvined1 1 |
| C | 2 x 2, lamp on brick | 15728, 15735, 15736 | 24 | dglv4 8, dglv3 6, toh2 5, elvined1 3, dglv2 2 |
| D | 3 x 5, torch on stone wall | 38125-38127, 38161-38163, 38200-38202, 38248, 38249, 38296, 38297 | 39 | toh1 |
| E | 3 x 2, torch on stone wall | 38167, 38168, 38205-38207 | 24 | toh1 |
| H | 3 x 2, green lamp on brick | 39134-39136, 39185, 39186 | 9 | toh3 |
| I | 2 x 3, green lamp on brick | 39139, 39140, 39189, 39190, 39233 | 6 | toh3 |

That is 190 wall lamps.

Clusters F and G on toh1 (61 placements) show a lit wall with no fixture in view. **They are left as painted**
(user: "If there is no visible lamp we can leave it for now"), like any lit wall without a visible fixture. False hits were rejected by eye: abaddon's pale stone, maze doors, and
2ndmiddle grass and rock.

**Outdoors, tiles:** the fightzone4 orb (24877, and the 2 x 2 at 25222/25223/25272/25273) and inferniab's lava (a
lit field, not a fixture).

**The finder's limit:** it misses pale lit glass, such as the head of the 583 lamp post. The tool's finder keeps the
bright-against-dark halo test used here (`halos.py`) as well as the colour test.

## 3. Data model: the existing file, a few additions

**No new file.** Entries stay in `light_emitters.json` with the existing per-light keys. An entry is keyed one of
three ways (decision 10):

| key | lights | positions (`x`, `y`, `ambient_x`, `ambient_y`) are px from | used for |
|---|---|---|---|
| `object_id` | every placement of that object, on any map (as today) | the frame's top-left | lamps, braziers, fire stands |
| `tile_id` | every cell that holds that tile, **on every map** | the cell's top-left; a value past 32 or below 0 reaches into the neighbouring tiles, which is how one light covers a 2 x 2 or 3 x 5 cluster | the dungeon wall lamps: clusters A-I are 7 entries covering 190 placements |
| `map` + `tile_x`, `tile_y` | one spot on one map | that cell's top-left | one-offs: a painted light whose tile is reused elsewhere unlit, or an extra light the art lacks |

```jsonc
{ "light_emitters": [
	{ "object_id": 727, "lights": [ { "x": 20, "y": 10, "ambient_x": 20, "ambient_y": 120, "brightness": 1.2,
		"ambient_x_width": 8.0, "ambient_y_height": 4.0 } ] },
	// cluster A (torch on rock): authored once on its anchor tile; every map with tile 9476 gets it
	{ "tile_id": 9476, "lights": [ { "x": 6, "y": 18, "ambient_x": 6, "ambient_y": 52, "brightness": 0.8,
		"ambient_x_width": 6.0, "ambient_y_height": 3.0 } ] },
	// a one-off: this spot only
	{ "map": "toh1", "tile_x": 45, "tile_y": 23, "lights": [ { "x": 40, "y": 20, "ambient_x": 40, "ambient_y": 70,
		"ambient_x_width": 6.0, "ambient_y_height": 3.0, "brightness": 1.0 } ] }
] }
```

**Required keys on every light:** `x`, `y`, `ambient_x`, `ambient_y`, `ambient_x_width`, `ambient_y_height` and
`brightness`. Today's loader reads them with `.at()` (`light_emitters.cpp:47-57`), and one missing key fails the whole
file: every light goes dark, 480 and 583 included (`:138-142`). The exporter refuses an entry that lacks any of them.

**How the key types fit together:**
- **One anchor tile per cluster.** The light goes on one tile of the cluster, the one holding the flame, never on all
  of its tiles; otherwise a 2 x 2 lamp would burn four times.
- **The map is named, not numbered.** The map's name is resolved once at load, which the integer-key rule allows for
  manifests (memory: int keys except localization). The client has the map name; the `.map` header carries it.
- **A one-off can switch a tile light off.** A `map` entry with `"lights": []` turns off the `tile_id` light at that
  one spot, for when the tile is reused somewhere it should stay dark.
- **Precedence is most specific first:** a `map` entry, then a `tile_id` entry.

"Designate a light source" means writing `x`, `y` and `ambient_x`, `ambient_y`. "Adjust its intensity" means
writing `brightness`. What is added, besides the `tile_id` and `map` keys above and the pool keys below:

| addition | why | shape |
|---|---|---|
| `frames` (optional, per light) | decision 4: the campfire and any animated object follow their frames | `[{"frame": 0, "brightness": 0.9}, {"frame": 1, "x": 31}]`; keys override the light for that animation frame; an unlisted frame keeps the light as written |
| `casts_shadows`, `hidden_by_sprites` (optional) | the emitter already has `produces_shadows` and `occludable`, but nothing authors them; a wall lamp may want neither | bool, both default true (today's behaviour) |
| `depth_row` (optional, tile and map lights) | the row a sprite must stand south of to be in front of a wall lamp (sect. 5.5); default the wall's own row | integer, in tiles, relative to the anchor tile |
| `glow_rows` (optional, phase 4 only) | lit windows, case by case (decision 3) | the hex-row bit mask `water_tiles.json` `painted` already uses |

**The ground pool (decision 12).** The pool is the ellipse of light the fixture lays on the ground. Every control
below except the last two exists today (`light_emitters.cpp:47-94`) and only needs a handle in the tool:

| control | key | the tool's handle |
|---|---|---|
| where it lies | `ambient_x`, `ambient_y` | drag the pool centre on the ground |
| how far it reaches | `ambient_x_width`, `ambient_y_height` (tiles) | the ellipse's rim handles; Shift keeps the 2:1 ground ratio |
| which way it throws | `cone_degrees`, `cone_facing_degrees` | the wedge's arc and edges; hidden at 360 |
| how sharp the throw is | `cone_softness` (0 a wash, 1 a defined beam) | slider |
| its colour | `tint` | swatch |
| how it breathes | `flicker`, `flicker_sway_degrees`, `flicker_seconds` | sliders |
| **how bright the pool is on its own** | new `pool_brightness`; default = `brightness` | slider beside the intensity slider |
| **soft gradient or a lit disc with a rim** | new `pool_rim`, mapping the emitter's existing `hard_edged`; default true (today) | toggle |

Today `brightness` becomes the emitter's single `intensity`, and four draws read it:
- the pool share (`pool_intensity`, `in_game_screen_lighting.cpp:42-46`)
- the beam rim's rung (`beam_rung_for`, `:36-40`)
- the shadow claim (`:145`)
- the halo and core (`in_game_screen.cpp:2880, :2898`)

So `pool_brightness` is a new `pool_scale` on `light_emitter`, read by `pool_intensity` and `ground_light_for`. **The
pool owns its rung and the shadow claim** (the shadow is cast by the light on the ground), and the halo and core keep
`brightness`. It is clamped to `flame_brightness_max`. A light whose `brightness` is 0 still lays its pool:
`push()` must keep an emitter with a positive pool (`light_controller.h:95`).

**`pool_rim` is not only an edge.** Off (`hard_edged = false`) also folds the beam tier into one soft tier
(`in_game_screen_lighting.cpp:77-83`), so the pool reads dimmer. The tool's game view shows that, and the toggle's
hint says it.

**`hidden_by_sprites` covers the pool only.** `occludable` gates the pool's depth compare (`in_game_screen.cpp:2684`);
the halo and flame core draw over the finished frame with no depth test (`:2856-2909`). A player standing in front of a
wall lamp would get its bloom painted over their body. Phase 1 depth-tests the core on the light's row, using the stamp
the pool already uses, so a sprite in front hides the flame too.

Tool-only state (the queue, labels and drafts) stays in the tool's `painted_lights.json`, as the water painter keeps
`painted_tiles.json`. No item gives light (decision 14), so there is no `item_id` key.

## 4. The tool: the water painter's frame, a light gizmo

`src/tools/light_painter/` runs on port 18550. **What really carries over** (review, 2026-10-22) is the frame, not
the panels:

| reused as-is | from |
|---|---|
| server skeleton: fixed routes, write header, pid file, `--stop`, Save all | `water_painter/serve.py` |
| tile sheets through hbacli, `load_map`, `read_jsonc` | `water_painter/painter_data.py` (`tile_art_cache`, `load_map`; not `painter_model`, which loads the water table) |
| object art and placements | `footprint_editor/footprint_data.py` (`build_art_cache` `:341`, `load_world` `:226`) |
| the queue panel's layout, pan, zoom, Fit | `water_painter/app.js` |
| the candidate finder | `build/lighting_candidates/` scripts (`scan.py`, `halos.py`, `cluster.py`) |

| new | why |
|---|---|
| the area editor's object layer | the water editor draws ground only |
| the light preview in the game view | the water game view is a water-only shader (`app.js:1049-1070`); the light layer (glow bake, beam ladder, cone masks, depth) is ported from the client, as the water pass was |
| the gizmo | below |
| a key-merging export | the water `export.py` rewrites the whole file, moves comments to the top, and refuses unknown keys (`export.py:33-36, 58-79`) |

**The gizmo:**
- Click the art to designate the source: that sets the flame point.
- Drag the second handle for the pool centre. The dashed line between the two is the height the client derives.
- An **intensity slider** writes `brightness`, and a **pool slider** writes `pool_brightness`.
- The ellipse's rim handles set the pool radii.
- The rim toggle sets `pool_rim`.
- Colour and flicker are a swatch and a slider.
- Cone and halo handles show only when used.
- For a tile light, a **depth line** sets the row a sprite must be south of to stand in front of it (sect. 5.5).
- For an animated object, a frame strip writes `frames`.

```
+-- queue -----------+-- area editor -----------------------------------+-- game view ------------+
| > braziers (godh)  |              ___                                  |  night, lit:            |
|   727  36 placed   |             | * |  <- click: the light source    |  world x (moon + pools) |
| > dungeon walls    |             | | |                                 |  + halo + flame core    |
|   A 9475.. 63      |       (  .  | o |  .  )  <- drag: pool centre     |                         |
|   D 38125.. 39     |     (   .   .   .   .   )  rim: pool size         |  time [====o----]       |
| > campfire  1038   |   - - - - - - - - - - - -   depth line (tiles)    |                         |
| [Save all]         |  intensity [--o--] pool [---o-] rim [x] colour [#] |  [Check in client]      |
+--------------------+----------------------------------------------------+-------------------------+
```

**The export merges by key** (`object_id`, `tile_id`, or `map` + `tile_x` + `tile_y`):
- It replaces only the entries the tool authored, and keeps every other entry's text and comments where they are.
- It refuses duplicate keys. The loader would silently keep the first one (`emplace`, `light_emitters.cpp:117`).
- It refuses an entry that lacks a required key.
- It parses the result with the same rules as the client before writing.

**A cluster is one fixture (decision 8):**
- The queue lists cluster A, not tiles 9475, 9476, 9496 and 9497 separately.
- The editor frames the whole cluster, and the light is authored once, on the anchor tile.
- **The anchor check (decision 11).** For each candidate anchor, the tool counts the placements that have the full
  cluster around them against those that do not. It suggests the tile that only appears inside the cluster as the
  anchor. For stray placements it offers `map` entries with no lights (off at that spot).
- Cluster C has 3 ids in a 2 x 2: one tile repeats inside the cluster. The repeated tile is never the anchor.

**"Check in client"** writes the exported file to the live-reload path (sect. 5.6), sets `hb_set_time_of_day` when a
PM-run client is attached, or else names the value to set.

## 5. Client changes (owner: `client`)

1. **The loader first, so data never darkens the world** (review blockers):
   - Switch on the entry's key (`object_id` / `tile_id` / `map`).
   - Skip and warn on a malformed entry instead of failing the file. Today one bad entry clears every light
     (`light_emitters.cpp:107-110, 138-142`).
   - Range-check ids (`get<std::uint16_t>` wraps silently).
   - Warn on unknown keys.
   - This ships before any data that uses the new keys: an older client reading new data must not go dark.
2. **View-cull object lights.** Today every map object is visited every frame. **As built (2026-10-23, PM decision):**
   the cull is at the draw (`light_box_in_view`), not the gather: an off-view lamp still owns the shadow claim of a
   caster near the view edge, and dropping it at the gather would hand that caster to the moon and change visible
   shadows, which the user's "nothing in the lighting in-game has changed" goal forbids. The per-object gather visit
   stays; tile lights do cull at the gather, with a caster margin.
3. **`frames`:**
   - The gather calls `object_frame_now` (`in_game_screen_world_draw.cpp:121-130`) with the same time the draw uses.
     `gather_object_lights` gets `extra_seconds` passed in, as the draw does (`in_game_screen.cpp:2392`); otherwise
     the light lags the art.
   - Positions use the current frame's pivot, not the first frame's (`in_game_screen_lighting.cpp:282`).
   - `frame` counts from the animation's first cell.
   - Overrides are resolved into a table at load.
4. **The pool and flags** (sect. 3):
   - a `pool_scale` on `light_emitter`, read by `pool_intensity` and `ground_light_for`, which owns the beam rung and
     the shadow claim
   - `push()` keeps an emitter whose pool is positive
   - `casts_shadows`, `hidden_by_sprites` and `pool_rim` map to `produces_shadows`, `occludable` and `hard_edged`
   - the halo and core are depth-tested on the light's row, so a sprite in front hides the flame
5. **Tile and map-position lights (decision 10).** Wire the existing `find_tile` through the 2026-07 scan design:
   - On map load, scan the grid once into a row-sorted `(tile_x, tile_y, lights)` list. Run the scan only if
     `any_tile_lights()` is true or a `map` entry names this map, and never on an indoor map (decision 7).
   - `map` entries win over `tile_id`, and an empty `map` entry removes that spot.
   - Each frame, view-cull by row. The margin covers the widest pool **and** the farthest offset outside the cell.
   - **Depth:** a tile light gets a `depth_row_override`. Ground and wall tiles are never stamped, so the compare row
     decides who stands in front, and the default (the pool centre) would leave every player on the lit floor south
     of it dark (`in_game_screen_lighting.cpp:110`). The default is the wall's own row (the anchor tile's row plus
     its cluster's height), and an optional `depth_row` key holds the tool's depth line.
   - One `make_emitter(def, art_left, art_top, depth)` helper serves both gatherers.
   - The scan logs its cost (ms against map size) only past a named threshold.
6. **Live reload, `DEF_CLAUDE_TESTING` only.**
   - There is no loose file today: lights load once, from the archive, at the loading screen
     (`helbreath_game.cpp:213`).
   - Add a named override path under the runtime root, polled like the pivot reload (`pivot_reload.h:99-121`).
   - Parse into a temporary store and swap it in only on success, then re-run the current map's tile scan.
   - `hb_reload_lights` does the same. The bridge's `agent_mcp.py` side is PM tooling; the C++ side is the client's.
7. **Phase 4 only: `glow_rows`.**
8. **No cap (decision 5).** Measure godh (45 braziers) and toh1 (63+ wall lamps) at night, in Debug and Release.

## 6. Phases

| phase | what | owner | done when |
|---|---|---|---|
| 1 | Client items 1-6 | client, then a review agent | see the checks below |
| 2 | The tool (sect. 4) | PM (tooling), then a review agent | the user designates a light, sets its intensity and pool, sees it in the game view and in game |
| 2m | Measure godh and toh1 at night | test | Debug and Release numbers recorded (decision 5) |
| 3 | Authoring, case by case: braziers, dungeon wall lamps A-I, dungeon fire stands, campfire (no crystals, no items) | the user in the tool; `client-assets` writes `tiles.hba` | entries in `tiles.hba`, read back from disk; new keys and values to the wiki |
| 4 | Optional: window glow | client + PM | chosen windows glow |

**Phase 1 checks** (the test agent, after build and deploy):
- 480 and 583 unchanged in a night capture with nobody in front, and their flame hidden by a player in front (decision 13)
- a test light on 1038 follows its frames
- a `tile_id` light on cluster A shows on toh1 and on a second map that uses the tile
- a `map` entry with no lights turns one spot off
- lights are off by day on a cycle map, never on an indoor map, and always on in a night map
- a file with one bad entry keeps every other light
- live reload picks up an edit
- a player in front of a wall lamp hides its flame

**Writing `tiles.hba`** follows CLAUDE.md:
- take a `backup.py` change set first
- the Workbench stays open, one archive at a time
- pass `archive` explicitly to `save_archive`
- verify by re-reading the entry from disk
- `client-assets` owns the write

No server, SQL, protocol or lang change (confirmed by review). The new keys go to the `hba-documentation` session
with phase 1.

## 7. Open questions for the user

1. **Answered by decision 10:** the dungeon wall lamps are lit as tiles (`tile_id`, on every map), with `map`
   entries for the one-offs. Decision 6 now covers only fixtures that are already objects.
2. **Answered:** toh1 clusters F and G are left as painted for now. User, 2026-10-22: "If there is no visible lamp we
   can leave it for now." The same holds for any lit wall without a visible fixture.
3. **Answered by decision 14:** no item gives light.
4. **Answered by decision 14:** the campfire is authored now; the crystals get no light.
5. **Answered by decision 13:** shadows follow the pool.
6. **Answered by decision 13:** the flame depth test applies to every lamp, 480 and 583 included.
