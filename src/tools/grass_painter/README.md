# grass painter (HB-0741)

A local browser tool to author per-tile grass masks and to simulate "blades of grass" on real map areas before
anything goes into the client. Phase 1 is a simulation only: nothing here touches `src/client`, a `.hba` or `bin/`.

Contents: 1 run - 2 what it does - 3 files and formats - 4 occlusion (the client's depth rule) - 5 performance -
6 proposed client design - 7 the grass classifier - 8 open questions.

## 1. run

```
python -u src/tools/grass_painter/serve.py --foreground     # http://127.0.0.1:18560/
python src/tools/grass_painter/serve.py --stop              # stops the instance recorded in build/grass_painter/serve_18560.pid
python src/tools/grass_painter/classify_tiles.py            # classifies every tile (about 15 s; incremental after)
python src/tools/grass_painter/classify_tiles.py --dry-run  # what would run; also --sheets 0,4-6 --limit N --force --jobs N
```

Options: `--port N` (default 18560), `--hbacli <path>` (or `HB_HBACLI`), `--world auto|mysql|seed`. Bound to 127.0.0.1,
Host-checked; every write needs the `X-Grass-Painter` header (a cross-site page cannot send it without a refused
preflight). Caches go to `build/grass_painter/`. The data layers are shared, not copied: `painter_data` (water painter:
tile art through hbacli, `.map` loading, the 32-row hex mask format) and `footprint_data` (footprint editor: object art,
world placements, authored footprints), both imported with their cache dirs redirected.

## 2. what it does

- **Editor (main workspace)** - a port of the water painter's editor: Area mode (default; paint every tile in view at
  once) and Tile mode (only the selected tile id), wheel zoom, Space / middle-drag pan, Fit (32 x 32 tiles round the
  view's centre), the occurrence picker. A map opens WHOLE (HB-0826): its tiles, objects and masks are loaded and the
  view pans anywhere on it; there is no area to pick, the view is the selection. The ground (from the map's tile atlas),
  the objects and the mask layer are drawn per 8 x 8-tile chunk, each made when it first shows and kept (192 of each).
  Classes 1 Grass / 2 Bare (right button paints the other one) and 3 Dense
  (right button erases Dense and keeps the grass), Brush / Wand
  (limited to the view, and the wand to 35 x 35 tiles round the click, said in the status line when it cuts; Shift =
  every match in view) / Snap, Square / Circle, `[` `]`, Shift+click line, Shift+drag straight stroke,
  per-stroke undo / redo, Save all / Discard all, Alt+click select, Ctrl+click centre the view there, H hide, N / P next / previous,
  L fold the list, `?` the key overlay. Added: Y mark reviewed, G blades on/off, O objects over the ground.
  Masks are stored per TILE ID: a stroke on one placement changes every placement of that tile, live.
  **Dense** is a second per-pixel layer on top of the grass mask (user, 2026-10-23: "That means another brush"). A
  pixel is bare, grass, or grass + Dense: Dense lands only on grass (painting it on bare does nothing), Grass keeps a
  Dense pixel Dense, Bare clears both, erase-Dense turns Dense back into plain grass. The mask overlay shows Dense in
  blue. Undo / redo, Save all and Discard all cover it (they snapshot the whole layered mask).
  Whole-tile buttons: Suggest (the classifier's mask, at any confidence), All grass, All bare, Invert, Revert tile, Remove painting.
  Ported, not imported: `water_painter/app.js` is one file bound to its own DOM, its four water classes and its WebGL
  water shader, so sharing it would mean refactoring the water painter into a module (a follow-up outside this tool).
  The data layers ARE shared (sect. 1). The editor here draws with a 2D canvas.
- **Tile list (left)** (user, 2026-10-23: "a large list of all of the map tiles grouped by map"): the REVIEW QUEUE
  first (its header counts each reason), then one collapsible group per map (sorted by how many grass tiles it has; the
  header gives its tile count and grass count), then "(unplaced)" for tiles no map places. Groups load when opened, 200
  rows at a time. A row: thumbnail, id, uses on that map, the classifier's confidence; under 75 % it is greyed and grows
  nothing until painted; the tooltip is the classifier's decision ("context: flowers in grass, flowers left bare").
  Clicking a row selects the tile and jumps to its best placement (an unplaced tile is shown alone). The filter narrows
  open groups by id prefix; Go selects any tile id. Reviewed (Y) takes a tile out of the queue (stored in
  `grass_reviewed.json`, never in `painted_grass.json`); painting it does too. A painted tile always uses its painting;
  an unpainted one grows its auto-mask only at 75 %+ (sect. 7).
- **Game view (pinned, right)** - the blade simulation, following the editor's view (capped at 640 x 640 px; Follow
  off = the whole grass window). Grass is baked and held only in the GRASS WINDOW (HB-0826, user: "exactly what the
  client already does"): 4 x 4 client chunks (8 x 8 tiles each, `grass_bake.h` chunk_tiles) = 32 x 32 tiles round the
  view, under the 35 x 35 cap. As the view moves the window follows a chunk at a time, leaning the way the pan goes;
  chunks entering it bake on Web Workers (`sim_worker.js`, nearest the view's centre first) and chunks leaving it are
  freed. A look change or a stroke re-queues the chunks it touches, and each keeps drawing its last bake until the new
  one lands, so baked grass never blanks; "baking N" in the game bar counts the chunks still on their way. A bake that
  throws is retried 3 times (250 ms backoff, doubling), then shown as "N chunks failed" and skipped until the next look
  change, stroke or map. The ground tint's sliders (`bald_tint`, `mound_shade`) never rebake: a chunk carries the
  tint's inputs (grow and dome per pixel) and the page makes the tint from them. A blade swaying past the window's edge
  reads no occluder there (the depth window is toroidal; it never reads the opposite side). A chunk bakes
  as an area of itself plus the margin its values read (1 tile; for connected bald its reach: 4 / 7 / 18 tiles at bald
  size 96 / 200 / 512, as the client's halo), so it holds exactly what a whole-area bake holds there (sect. 5).
  No Workers (a blocked script, an old browser): the chunks bake on the page, one per task. Blades on/off, a Smooth blades dropdown (view option, remembered in localStorage, never saved in the look: Pixel blades / Smooth 2x AA = drawn at 2x as thin sub-pixel strokes then box-downsampled / Smooth 2x hi-res = shown at 2x), Night (the client's moon fill at 0.8), Wind,
  Capture (3x nearest-neighbour PNG to `build/screenshots/grass_view_<time>.png`), and debug overlays: mask, roots,
  depth rows (each occluder pixel tinted by its row, labelled with the client's column rows), footprints.
- **Look** - a Preset dropdown, then the global keys (Wind speed, Gusts, Colour variance, Base
  darken, Tip lighten, Edge fade, Feet cover 0-16 px), then the PASS tabs (Normal / High density) with per-pass on, solo, "Grows on"
  (every grass pixel / painted Dense only), "patchiness noise" on/off, and the pass's own sliders: Grass density
  (0-100 %), Tuft size (1-12), Tuft spacing (2-16 px), Tuft fan-out, Height min / max (1-32 px), Sway, Blade flicker,
  Patchiness, Patch size, Patch seed offset. Also Colour (stretch source pixels up / root pixel colour), decals rule,
  "no roots under decals", "no roots under object art". Save look stores the globals and every pass's block in
  `painted_grass.json` as the proposed client defaults (solo is a view toggle and is not saved).
  - **Shared look file (HB-0823, HB-0827).** The Preset dropdown lists the presets of `bin/client/dev/grass_look.local.json`,
    the file the Debug client's grass look menu also reads and writes (format: `.claude/design/plans/grass_look_menu.md`).
    The file's active preset is selected and applied on load; picking another sets `active` in the file. Save look
    overwrites the selected preset, Save as new adds a named one (it becomes active). With the file present, Save look
    writes only that file; `painted_grass.json` keeps its own look for the export until the merge. With no file the
    dropdown shows the built-in starting points and Save look writes `painted_grass.json` as before; Save as new makes
    the file. `--look-file <path>` on `serve.py` points the server at another copy.
  - **Writer rule.** Each write re-reads the file, refuses if its `revision` is not the one the page last read (the page
    takes the disk state, keeps the edits unsaved and says to save again), changes one thing, adds 1 to `revision` and
    renames `grass_look.local.json.painter.tmp` over the file (tab indent, LF, no empty lines). A file that does not
    parse or is not format 1 is never overwritten; saving stays off and the note under the dropdown says why.
  - **Live refresh.** The page polls the file's write time with `/api/health` (`looks`). A clean page applies the active
    preset at once; a page with unsaved slider edits keeps them and shows a notice with a Reload button.
  - **Blade height (HB-0827).** Blades run up to 32 px: each pass's cap is `clamp(Height max, 12, 32)` exactly as the
    client (`grass_bake.cpp`), and the clip margin uses 32. Feet cover is stored and exported (`globals.feet_cover`, default
    7) but this page draws no bodies, so it has no visible effect here; the client applies it.
- **Passes** (user, 2026-10-23: "We can have multiple passes, normal and high density grass"): each pass is a full
  parameter block and bakes its own tufts; all passes share the masks and the occlusion and draw together.
  - Normal (default): density 55, tuft 4, spacing 7, height 2-5, fan 0.4, sway 1.6, flicker 0.3, patchiness 0.3 / 128 px,
    seed 0, grows on every grass pixel: a sparse, even base cover.
  - High density (default): density 95, tuft 9, spacing 4, height 4-8, fan 0.6, sway 2, flicker 0.2, patchiness 1.0 /
    96 px, seed 1, grows only on painted Dense. Its own noise varies the clumps inside the painted area (strength 1 is
    a true gate: no clumps where the noise is low); "patchiness noise" off fills the painted area evenly.
- **Clumps and bald spots** (per pass; user, 2026-10-23, from a patchy-lawn photo: "bald spots but controllable bald
  spots, where the setting forces grass blades to clump together with a more circular dome shape length wise"):
  - Clumps (toggle): mound centres on a jittered world-space grid (stable per map seed, crossing tile edges).
    `clump_radius` (mean, px) and `clump_variance`; `clump_merge` packs the centres closer so neighbours overlap (the
    highest dome wins, so overlapping mounds merge). A blade's length is `height_max x dome(d / r)` at its own root;
    `dome_shape` runs flat-topped (0) to smooth cosine (0.5, default) to cone (1); `dome_lean` leans blades outward.
  - Bald spots: a smooth two-octave world noise on rotated axes (never tile-shaped). `bald_coverage` is the measured
    share of bald ground (the threshold is the field's own quantile), `bald_size` its scale, `bald_edge_softness` the
    edge width, `stray_blades` sparse short blades inside bald ground, densest near its edge.
  - "Bald spots: grow through connected grass" (`bald_mode: "connected"`, HB-0816; no key = the noise sheet): patches
    grow from seeds through the pass's mask only, so one stops at a cliff edge, path or footprint tile instead of
    running across it. Same sliders; design, cost and the client port: `.claude/design/plans/grass_bald_connected.md`.
    Painter only so far; the client still draws the noise sheet.
  - "Dense overrides bald" (toggle): painted Dense ignores the bald field and forces a mound (a lush patch).
  - Ground layer (globals): `bald_tint` blends bald ground toward dirt, and `mound_shade` darkens the ground by
    `1 - dome`, so mounds read as domes. The ground art under bald spots is grass, so without the tint a bald spot is
    invisible. In the client this is a ground-tint pass drawn before the objects, which is a design point to decide.
    Here it skips object-covered pixels, costs about 1.3 s on the first frame after a look change (whole 35 x 35
    area, JS), and is then cached.
  - Defaults: clumps off, clump_radius 10, variance 0.4, merge 0.3, dome_shape 0.5, dome_lean 0.4, bald_coverage 0,
    bald_size 96, softness 0.5, stray_blades 0.3, Dense overrides bald on; bald_tint 0.6, mound_shade 0.5.
  - Presets: "Patchy lawn (photo)", "Healthy lawn" (little bald, merged domes), "Worn path" (heavy bald with strays).
- **Tufts** - grass grows in tufts, not single pixels. Tuft sites sit on a jittered world-space grid `spacing` px
  apart; each kept site grows up to `tuft size` blades rooted within a small radius (squashed in y, the ground's slant),
  so bare ground shows between tufts. Blades at a tuft's centre stand taller than its rim, and each blade leans outward
  from the centre by `fan` plus a little jitter; the whole tuft also shares one lean.
- **Blades** - each root takes its OWN pixel (dry grass grows dry blades) and extends upward. "Stretch source" copies
  the 40 % of ground pixels above the root stretched over the blade, which reads as the art itself rising. The base is
  darkened and the tip lightened.
- **Wind** - a shared travelling wave nudged per tuft; a per-tuft sway phase and amplitude (0.6-1.4x); a narrow gust
  band that travels across the field (about 480 px apart, about 70 px/s at speed 1) whose strength varies per tuft; a
  small flutter; and flicker: a `flicker x 30 %` share of blades twitch fast for a moment now and then.
- **Density** maps 1:1 to a future player Graphics slider "Grass density 0-100 %": a tuft site is kept where its
  fixed hash is below `density x patch x edge`. Lowering the setting removes whole tufts and never reshuffles the ones
  that stay.
- **Patchiness** is a smooth, periodic (256-cell) two-octave value noise in WORLD pixels. Its seed is FNV-1a of the
  map name, so the same map always gets the same clumps, and the clumps cross tile edges. It drives tuft PLACEMENT
  (dense patches keep more sites), tuft fullness (more blades) and height. Strength 0 is uniform. Patch size is the
  noise scale.
- **No tile squares** - the masks follow the art's own colour edges. The edge fade thins and shortens blades over the
  last few pixels of a mask (a blurred mask). Roots, heights and clumps all come from world coordinates.

Live refresh: the page polls `/api/health`. A change to `painted_grass.json` (another tab, a hand edit) is patched in
place, and tiles with unsaved paint are kept. A `style.css` change is swapped in place. A script change shows a banner
with a Reload button, never an automatic reload.

## 3. files and formats

| file | written by | what |
|---|---|---|
| `serve.py` | - | the server (routes listed in its docstring) |
| `grass_data.py` | - | data layer: the whole map + its tile atlas (HB-0826), the 35 x 35 area (kept as the bake reference), tiles, the per-map list, the review queue, the store |
| `grass_classify.py` | - | the per-pixel classifier, the context decisions, the hand-check overrides |
| `classify_tiles.py` | - | the batch run over every tile (CLI, multiprocess, incremental) |
| `index.tpl`, `app.js`, `style.css` | - | the page (`.tpl`: an edited `.html` auto-opens a preview tab) |
| `grass_core.js` | - | the bake (no DOM): an area's stamp, masks, fields and blades, and one chunk's bake (`bakeChunk`) |
| `sim.js` | - | the page's simulation: the map, the grass window's chunk store and its workers, the drawing (WebGL2 / CPU) |
| `sim_worker.js` | - | a chunk bake worker (loads `grass_core.js`) |
| `build/grass_painter/classified/` | `classify_tiles.py` | generated: `sheet_NN.json` (per tile: art hash, version, context signature, confidence, own confidence, match, grass px, decision and reason, mask rows), `review.json`, `summary.json` |
| `grass_overrides.json` | hand checks | authored: per tile `verdict` (grass, not_grass, not_auto, confirmed) and `reason` |
| `grass_reviewed.json` | the page | the tiles marked Reviewed |
| `painted_grass.json` | the page | the user's work: look, `object_displacement` (display id -> weight 0..1, the user's edits only; HB-0745) and painted masks (accepted, rejected, queue: kept empty, from the retired survey) |

`painted_grass.json` is authored JSON (tab indent, no empty lines, LF):

```
{
	"version": 1,
	"look": {
		"globals": {"base_dark": 0.5, "edge_fade": 0.7, ...},
		"passes": [
			{"density": 55.0, "mask": "grass", "name": "normal", "noise": true, "on": true, ...},
			{"density": 95.0, "mask": "dense", "name": "dense", "noise": true, "on": true, ...}
		]
	},
	"accepted": [],
	"rejected": [],
	"queue": [],
	"tiles": [
		{"id": 432, "rows": ["ffffffff", ... 32 rows ...]},
		{"id": 440, "rows": [...], "dense": ["00ff0000", ... 32 rows ...]}
	]
}
```

A mask row is the water painter's format: 32 rows of 8 hex digits, top row first, bit (31 - x) set = pixel x grows grass.
`dense` is optional, in the same format: the Dense layer, counted only where the grass bit is also set. A tile saved
without Dense omits it. The first single-pass look (every key flat) still loads, as the "normal" pass.

## 4. occlusion: the client's depth rule, mirrored

Read only, from the client (`src/client`, 2026-10-23):

| rule | where |
|---|---|
| draw order: band, then `tile_y`, then `tile_x` (stable sort) | `in_game_screen_world_draw.cpp:568-579` |
| an object's depth row is its anchor tile centre: `tile_y + 0.5` | `in_game_screen_lighting.cpp:1021-1022`, `depth_tile_center_row` at `in_game_screen.h:999` |
| a large object stamps each tile column at its own row `tile_y + front_dy[col] + 0.5`, `front_dy` = the front-most (largest dy) footprint tile in that column, else the nearest column's (tie: the nearer-front one); only when the art spans more than one column, has a footprint, at most 64 columns, and some `front_dy != 0` | `in_game_screen_occlusion.cpp:102-173` (derivation), `:212-224` (rows), `:305-313` (column clamp); `column_depth_max_columns` at `renderer.h:107` |
| the stamp is written back to front, so a pixel keeps the row of the visible (front-most drawn) art | `in_game_screen_lighting.cpp:993-1036` (`draw_world_depth`) |
| a subject's row is its own world y / 32 (a light: `world_y / tile_pixels`) | `in_game_screen_lighting.cpp:112-116` |
| the subject is hidden where the stamp's row is nearer (greater) than its own | `in_game_screen_occlusion.cpp:278-280` (`nearest > row`) |
| art is placed at the anchor tile's top-left plus the frame pivot (anchor offset 0) | `in_game_screen.h:866`, `in_game_screen_occlusion.cpp:59-62` |
| decals and ground items sort with tie 0, as objects | `in_game_screen_world_draw.cpp:475-476, 530` |

How the tool applies it (`sim.js`):

1. **Stamp:** objects are drawn in the client's order and stamped into a per-pixel occluder-row buffer, using the
   per-column rows for large objects.
2. **Roots:** none on footprint tiles (the authored footprints in
   `stage/server/db/world/authoring/object_footprints.json`, read only; an object with no authored entry blocks its
   anchor tile). By default there are also none where an object's art covers the ground: steps and porches (see the
   note below). Tree canopies are exempt (user, 2026-10-23: do not clear grass under tree canopies): grass grows
   there, and the depth test hides the blades behind the trunk's row. Measured at arefarm 38,84: 5,755 root pixels
   under tree art, 0 under any other art.
3. **Each blade pixel** is written only where the stamp is empty or its row is not nearer than the blade's own row,
   which is its root's world y / 32. The blades are drawn after the objects, so grass in front of a wall draws over the
   wall's base, while grass behind it is hidden. This is what the user asked for: "after objects were placed not
   before".

Why "no roots under object art" exists: the footprint covers only the tiles an object blocks. Steps and porches are
walkable, so they are outside it, but the ground under their art is still grass. A blade rooted there sits in front of
the building's column row, so the depth test correctly draws it over the steps, and it reads as grass poking out from
under the building (measured on arefarm: grass specks over both stairways, fixed by this rule). With per-pixel roots
the rule removed 38,510 of 204,726 roots in the arefarm 38,84 area.

Screenshots (arefarm around 38,84, building 1022):
- `build/screenshots/grass_arefarm_tufts_depth_debug.png`: 3x, the per-column rows 86.5-89.5 labelled on the building.
- `build/screenshots/grass_presets.png`: 4 panels at 2x of a 300 x 200 px crop in front of the steps (current
  default, Patchy lawn (photo), Healthy lawn, Worn path), each labelled with its values.
- `build/screenshots/grass_sway.gif`: the default in motion, 16 frames at 80 ms, 2x.

## 5. performance

Measured in the in-app browser, in JavaScript on the CPU, on this machine (2026-10-23). These numbers prove the shape
of the work, not the client's cost.

| measured | value |
|---|---|
Tufts (default look: density 70, tuft size 6, spacing 6, patchiness 0.55), arefarm 38,84, 35 x 35 area:

| measured | value |
|---|---|
| roots (blades) | 73,775 over the area (~52 B each in this layout: 3.8 MB) |
| full bake, 1,225 tile cells | 44-47 ms (~0.04 ms per tile cell) |
| area setup (object stamp) | 129-132 ms |
| frame, whole area in view (1120 x 1120 px) | 73,775 blades, 285,427 px written, 29,447 hidden by depth: 18.4 ms median of 20 |

**Painting** (superseded by HB-0826 below: a stroke now re-queues the chunks whose bake reads its tile ids, baked on
the workers; the editor half is unchanged) (2026-10-23; user: "Whenever I paint it lags", "it paints to the world sim real time instead of until I
lift my mouse"). The simulation now updates only on pointerup; "Live while painting" (game bar, off by default) gives
a 400 ms preview instead. During a stroke only the mask and the editor overlay change, and the overlay repaints only
the changed rectangle (+1 px) in each placement of the tile id. After the stroke: the edge blur runs only where the
edit reaches (or once over the whole area when the ids cover more than a quarter of it); mound and bald fields are
cached per pass (filled per cell, warmed in the background after a look change) so a mask edit only reads them; the
ground layer recomputes only the cells whose mask changed. A forced full rebuild after a stroke differs from the
incremental result in 0 pixels, both in the game view and in the editor layer.

Measured with a 180-move synthetic stroke (each move = handler + one editor redraw; the tab was hidden, so frame times
are the summed CPU work per frame, not rAF intervals):

| stage | before | after |
|---|---|---|
| handler (mask write) | 0.1 ms median | 0.6 ms median |
| editor redraw per move | 20.1 ms avg, 43 ms max (default); 15.9 avg (photo lawn) | 1.3-2.4 ms median, p95 2.4-15 ms |
| sim work during the stroke | 18 updates x 30 ms + 19 bakes x 10 ms (default); photo lawn: 6 ground rebuilds x 374-424 ms, frames up to 616 ms | none |
| catch-up after pointerup, default look | (continuous) | 143 ms first stroke, 82 ms after |
| catch-up after pointerup, photo lawn | (continuous) | 277 ms first stroke, 262 ms after (bake 127-138, ground 72-91) |
| look change with clumps + bald, first frame | 750-1,300 ms | 83-124 ms (+ fields warmed in the background) |

The photo-lawn catch-up stays above 150 ms because masks are per tile id: the edited ids sit in most of the area's
cells, and that look bakes about 166k blades. Next steps if it matters: bake in a Web Worker, or time-slice the bake.

**Preview frame rate** (HB-0824, 2026-11-01; user: "Right now it's like 10-15fps"). The blades are drawn with WebGL2
(drawBladesGL): one instanced quad per blade, per tile cell; the wind, the press, the row test and the depth test (the
occluder rows as an R32F texture) run in the shaders. The bake is untouched and stays on the CPU, bit for bit what the
client ports: before/after hashes of every blade array, the masks, the edge blur, the depth stamp and the tint layer are
identical. Standard keeps the hard-pixel rule (0.01 % of pixels differ from the CPU, from float32 wind); High blends
every blade's coverage in painter order where the CPU keeps the last two, so 2-10 % of its pixels differ (mean 0.15-0.75
of 255, measured on afarm). `?cpu` on the page URL draws on the CPU, which is still the exact reference. The CPU path itself got faster
with identical output: heights, patch colours and Standard row colours are cached per cell until the look, mask or tint
changes; the wind's per-frame products are hoisted; High walks in reverse painter order so the third and later blades
on a pixel skip their colour. A still page (Wind off, no edit, no pan) skips the redraw. Measured on afarm 38,84 and
middleland, 640 x 640 clip, ~475k blades in view, in-app browser, RTX 3060 laptop:

| stage | Standard | High (900 x 700 visible) |
|---|---|---|
| CPU, before | 187-213 ms | 329-353 ms |
| CPU, after (same pixels) | 79-93 ms | 185-205 ms |
| WebGL2, live loop | 60 fps (vsync), 0.5 ms tick | not measured (the pane was hidden) |
| WebGL2, frame + 1 px readback (GPU work included) | 28.6 ms | 16.7 ms |

**Whole map, streamed grass** (HB-0826, 2026-11-01). The map opens whole; grass is baked only for the GRASS WINDOW, 4 x 4
client chunks (32 x 32 tiles, under the 35 cap), kept so the view centre stays 11.25-20.75 tiles inside it and led 0.8 s
toward the pan velocity (at most 6 tiles). Each chunk is today's area bake run over the chunk grown by its reach margin
(`chunkMargin`: 4 / 7 / 18 tiles at bald size 96 / 200 / 512), on up to six Web Workers (`sim_worker.js` +
`grass_core.js`), nearest the centre first; an old bake keeps drawing until its replacement lands, and chunks leaving
the window are freed. Measured in the in-app browser with the saved look (spacing 2, tuft 12), six workers, while two
Node proofs ran alongside (so the fills are pessimistic):

| measured | value |
|---|---|
| middleland open (274,576 tiles, 3,322 objects) | fetch 658 ms + setup 166 ms |
| fresh 16-chunk window fill | afarm 1.8 s (442 ms per chunk, worker time); middleland 1.5 s (8.9 s under heavier load) |
| held in the window, middleland | 1.25 M blades, ~96 MB of chunk data; JS heap 238-276 MB with the editor caches (GPU buffers not counted) |
| game frame, WebGL2 Standard, 640 clip (GPU-synced, 30-frame mean) | 4.9 ms still, 6.4 ms panning |
| pan loop, per frame | editor draw median 0.3 ms (p95 3.1); game frame CPU median 0.8 ms (p95 12.8, max 37.5) |
| blank leading-edge chunk while panning | 69 / 300 frames at ~8 tiles/s, 3 / 400 at ~4 tiles/s; baked grass never blanks |
| stroke on a tile id used 33 times | 11 chunks rebaked in 1.36 s, all 16 drawing throughout |
| look change | 1.87 s, never fewer than 16 of 16 chunks drawing |
| tint sliders (`bald_tint`, `mound_shade`) | no rebake; the picture changes on the next drawn frame. The inputs cost 2 Float64 per colour-rect px, ~1.1 MB a chunk (~18 MB for the window, derived) |
| afarm, the user's 2026-11-01 look (spacing 2, tuft 12, mounds) | 1.79 M blades held, ~148 MB of chunk data incl. the tint inputs; fresh fill 1.1 s |

Bit-exact: for every compared chunk the blades, depth, masks, bald/Dense bits, ground and tint hash identical to the
whole-area bake of a region containing the chunk plus its margin (afarm and middleland; saved look with object and
ground decals, noise bald, connected bald at 96 / 200 / 512 and on the Dense pass; the tint made on the page from the
chunk's inputs): 545 chunks over 56 runs, 0 different (re-run 2026-11-01 on the user's new saved look), against the
35 x 35 `/api/area` areas (including map edges) and 73 x 73 areas built by the same rule. `/api/area` stays as that
reference.

Earlier per-pixel roots (density 22 %), kept for comparison:

| measured | value |
|---|---|
| roots | 104-136 per grass tile; 166,216 over a 35 x 35 area (~40 B each: 6.5 MB) |
| full bake, 1,225 tile cells | 93-129 ms (~0.08-0.1 ms per tile cell) |
| one stroke (a 12 px dab on a tile placed 32 times in the area) | 27.7 ms, 279 cells rebaked |
| area setup (object stamp + full bake) | 188-226 ms |
| frame, whole area in view (1120 x 1120 px) | 126,828 blades, 523,486 px written, 5,904 hidden by depth: 29.8 ms avg, 38.5 ms worst |
| frame, a small clip | 4,453 blades: 4.5 ms avg |

Client estimate (derived, unverified): a 1920 x 1080 view at 1x shows about 60 x 34 = 2,040 tiles. At about 70 % grass
and 130 roots per tile that is about 190k blades, or about 750k blade pixels.

- **Bake per chunk:** roots are deterministic (a hash of world x, y and the density threshold), so a 16 x 16-tile chunk
  bakes once when it streams in. At the JS rate of about 0.1 ms per tile, C++ should be roughly 10x faster (unmeasured):
  about 0.25 ms per chunk, off the frame.
- **GPU per frame, option A (instanced):** each root is one instance, packed into 8 bytes:
  - x, y: 2 x 12 bits
  - height: 4 bits
  - lean: 4 bits
  - phase: 8 bits
  - colour index: 16 bits

  That is about 1.5 MB for a full screen of chunks, drawn in one instanced call per chunk. The vertex shader adds the
  sway; the fragment shader depth-tests against the existing stamp. About 190k tiny quads is well under 1 ms on any
  current GPU (estimate).
- **GPU per frame, option B (no bake):** a full-screen pass over the ground. Each pixel looks down up to 12 px for a
  root, using the mask texture, the density hash and the noise, which is about 12 fetches per pixel: roughly 25 M
  fetches at 1080p, or about 0.5 ms (estimate). A density change is then just a uniform.

Both options must be measured in Debug and Release before any number is quoted for the client (`performance_measurement.md`).

## 6. proposed client design (what this prototype proves)

- **Data:** an export writes `data/grass_tiles.json` (alongside `data/water_tiles.json`) holding every tile that grows
  grass as 32 mask rows. Accepted tiles get their suggestion expanded, painted tiles their painting, so the client
  never runs the colour rules. A version field and the look defaults go in the same file. About 2,700 tiles x 300 B is
  roughly 0.8 MB of JSON (estimate), or 128 B per tile as a binary mask.
- **Passes:** the look is an array of parameter blocks (normal, high density, ...), each with its own density, tuft
  size and spacing, height range, fan-out, sway, flicker, patchiness strength / scale and seed offset, and which mask
  layer it grows on. The bake runs every block into ONE per-chunk blade list, sorted back to front, and one
  depth-tested draw covers them all: the cost scales with the total blade count, not with the number of passes.
- **Clumps and bald spots:** two more world-space fields per pass, sampled at bake: the mound field (the nearest
  jittered centres, max of their dome profiles) sets blade length and outward lean; the bald field cuts tuft sites
  and seeds strays. Both are deterministic, so they bake per chunk like the roots. A ground-tint pass (dirt under bald
  spots, shade by 1 - dome) would draw on the ground layer before the objects.
- **Mask layers:** `grass_tiles.json` carries each tile's grass rows plus an optional `dense` layer (32 rows). The bake
  reads both: a pass with `mask: dense` grows only where the Dense bit and the grass bit are both set.
- **Bake:** per chunk on stream-in, for each pass, the tufts whose jittered world-grid site is on that pass's mask and
  under its density threshold `hash(site, pass seed) < density x patch(site) x edge`, each with its blades rooted on
  mask pixels that are:
  - not on a footprint tile (`content.object_footprint_of`);
  - not under an object's or decal's opaque art, trees excepted (the same stamp pass, cached per chunk).

  Patch is the world-space noise seeded per map; edge is a blurred mask. Each root stores its own colour, so dry
  grass is dry, plus its tuft's sway phase and amplitude.
- **Draw pass:** after `draw_world_sprites` and the depth stamp (`draw_world_depth`), before the light layer's multiply
  (`end_light_layer`). Blades are then lit and night-darkened like the ground, and lamp pools light them.
- **Depth test:** the blade's row is its root's world y / 32, biased exactly like `depth_row_biased`
  (`in_game_screen_lighting.cpp:107-110`), compared with the stamp's encoded row (`depth_tint_for`, R = whole row,
  G = fraction). Characters are stamped too, so blades in front of a player's feet cover them, and blades behind are
  hidden.
- **Settings:** Graphics "Grass density" 0-100 % (0 = off, the pass is skipped) and, optionally, "Grass wind" on/off.
  Both are wrapped as plain settings. Density only changes the hash threshold, so lowering it removes blades without a
  reshuffle.
- **Testing:** anything compared during development stays in `DEF_CLAUDE_TESTING`.

## 7. the grass classifier

`classify_tiles.py` classifies EVERY tile in `tiles.hba` (41 sheets, 40,390 ids; every one is placed on some map) with
`grass_classify.py`, per pixel. It replaced the look-group survey (`grass_survey.py`, retired 2026-10-23), whose
per-look hue rules filled cliffs, dirt and dry soil whole: 3,616 tiles had a 95 %+ mask, 1,500 of them on mostly blocked
(cliff and wall) cells, e.g. 2697, 2670, 871 (brown dirt), 2258, 2184 (dry soil), 2791, 2485 (cliff rock), all at
100 %. All of them are 0 % now.

**Per pixel**, five 0..1 terms multiply:

- colour: the better of the 12-tile sample palette (430, 416, 440, 431, 417, 439, 428, 447, 429, 449, 413, 443; 16-level
  RGB histogram) and a parametric green (value 0.06-0.90), so sunlit grass (1405, 1451) counts too;
- hue: full from 64 to 120 degrees, none under 52 or past 140. Grass blades measure 59-90 (p10-p90); mossy rock and dirt
  40-53 (the palette alone could not tell them apart); the teal swamp texture of sheet 21 is 149-167;
- saturation: full from 0.50, none under 0.35 (grass p10 0.56-0.73; dim olive moss on stone 0.25-0.36);
- blades: fine energy (luminance minus a 0.7 px blur) present, so flat paint and water drop out;
- no bulk: little coarse energy (0.7 px blur minus 2.5 px blur). Grass measures 3.6-4.7, cliffs and rock 8-14; this is
  the term that keeps a cliff's dark olive shading out.

Flower pixels (saturated red, yellow or purple, or bright white) score 0 and keep a 1 px clearance, so no blades grow
over them.

**The mask:** the score smoothed (0.9 px), hysteresis (regions need a pixel past 0.62 and grow through 0.42), holes of
14 px filled, blobs under 24 px dropped. A tile that is less than half grass on that pass gets the HIGH-RESOLUTION pass
instead (0.5 px smoothing, blobs down to 14 px), so a small green spot keeps its own outline. A tile is filled whole only
past 97 % grass.

**Confidence** is how strongly the masked pixels match (their mean score), times an area factor (full at 96 px) and an
interior factor (the share of mask pixels whose 3x3 is all mask: speckle 0.00-0.05 scores 0, grass edges 0.43-0.72 and
whole grass 1.0 score in full). It is never the tile's average greenness. **75 % or more qualifies**: the tile is listed
as grass and its mask is the AUTO-MASK every unpainted placement grows. Below 75 % the tile is greyed in the list,
grows nothing until painted, and Suggest still offers its mask.

**Context fallback** (user: "If it can't identify if it's a flower or grass, have it zoom out with more scene tile
context and make a best guess"). A tile whose own confidence is 50-75 %, or that mixes flower specks (4 px or more) into
a partly green tile, is judged with the 5x5 tiles around up to three of its real placements (the median placement on
each of the maps that use it most). The FIELD is the neighbours' qualifying grass share. Decisions, recorded per tile and
shown as the row's tooltip:

| decision | when | result |
|---|---|---|
| flowers in grass, flowers left bare | flower specks of 40 px or less, field 45 %+ | max(own, half match + half field) |
| part of a larger non-grass shape | a flower component over 40 px (a bed, a bush) | unchanged; the flowers stay bare |
| flowers with no grass around | field under 12 % | 70 % of its own |
| grass field around | field 45 %+ | lifted toward the field, never lowered |
| no grass around | field under 12 % | 70 % of its own |
| mixed surroundings, flowers at a grass edge | otherwise | unchanged |

**Hand checks:** `grass_overrides.json` (authored, applied by the batch tool and the painter, survives reruns). Verdicts:
`grass` lifts a masked tile to the bar, `not_grass` drops its mask, `not_auto` holds it under the bar (its mask kept for
Suggest), `confirmed` keeps the classifier's result and takes the tile out of the review queue. The first pass
(2026-10-23, every queue item looked at as art, mask and 3x3 map context): 689 tiles, 117 grass, 112 not_grass, 31
not_auto, 429 confirmed. Families: green roofs and shingles (16897-20488) and potted plants are not grass; tall tufts drawn
on sand or rock, moss on stone walls and grass hanging on walls are not_auto; grass in a field with shadow gaps, and
grass edges whose mask follows the grass, are grass.

**The review queue** (`build/grass_painter/classified/review.json`, the top group of the list):

- borderline: confidence 50-75 %, or the context decided it (the tile alone was in the band, or the context moved it
  across the bar);
- possibly missing: under 75 %, but its 4 neighbours on its placements are 50 %+ qualifying grass (a gap in a field);
- rare or unplaced: grass-like (confidence 30 %+, a mask) and placed 8 times or fewer on at most 2 maps, or never;
  a confident one whose few placements already sit in grass is not listed;
- disagreement: the tile looks like grass and the tiles around it are not, the field lifted it over the bar, or it
  qualifies but its map neighbours are almost never grass.

A tile leaves the queue when it is painted, marked Reviewed (Y; `grass_reviewed.json`), or hand-checked. Counts, v4
over all 40,390 tiles: 2,441 items before the hand pass (borderline 1,523, possibly missing 58, rare 1,638,
disagreement 488; the rule refinements took it to 559), 29 after: the grass-in-cobblestone family (125, 143, 144, 305,
422, 436, 437, 805-1040, 1973, 1994, 3930-3954, 11825, 11868), grass at the water's edge 1909, the speckled grassy dirt
1962 and the cobble 142. Those are taste calls left to the user.

**Cost:** a full run takes 13-16 s for 40,390 tiles on 18 processes (0.33-0.42 ms per tile, wall); an incremental rerun
with nothing changed takes about 1 s (it re-reads the results and rebuilds the queue). Results are about 10 MB of
JSON under `build/grass_painter/classified/`, regenerated, never committed.

**Incremental key:** a tile is skipped only when its art hash, the classifier VERSION and its context signature match
the stored record. The context signature hashes the tile ids around its sampled placements, the art hash of every one
of those neighbours (a context-decided tile reads their art) and the art hash of the SAMPLE_SET tiles (the palette every
tile is scored against). Repainting a neighbour or a sample tile therefore re-runs the tiles that depended on it; before
this the key covered only the neighbour ids, so those tiles went stale.

**Saving and the disk:** Save all sends tiles in requests of 150 (the server caps a body at 256 KB), one after the other,
each carrying the revision the last one returned; a failure part-way reports how many were saved. A capture upload may
be up to 64 MB (derived worst case: a radius-17 area at 3x is 3360 x 3360 px, 45 MB raw RGBA, 60 MB as base64); an
oversize body answers with its size, not a generic error. When painted_grass.json changes on disk the page follows it,
except that unsaved paint and an edited look are kept and named in a notice (Save overwrites the disk copy). Temp files
for the atomic writes go under `build/grass_painter/`, never beside the tool.

**Qualifying tiles per map** (v4 with hand checks, 3,733 tiles in all): elvfarm 2,266 of 3,606 placed ids, arefarm 2,187,
middleland 2,157, elvine 2,135, aresden 2,126, btfield 1,777, 2ndmiddle 1,726, procella 1,669, hrampart 1,105, huntzone2
1,097, default 1,088, bisle 894, fightzone6 816, areuni 725, huntzone1 719, elvuni 667, huntzone4 559, fightzone7 453,
icebound 374, huntzone3 279; every dungeon, interior and other map 0.

Contact sheet: `build/screenshots/grass_classifier.png` (30 tiles before and after, and 6 flower or ambiguous tiles with
their 5x5 context).

## 7b. the export (HB-0742)

`python src/tools/grass_painter/export_grass.py [--out path]` bakes `data/grass_tiles.json` into
`build/grass_painter/grass_tiles.json` (no `.hba` is touched; the PM adds the archive entry). Selection is the painter's
own rule: a painted mask wins (with its Dense layer); otherwise the classifier mask at 75 %+ after `grass_overrides.json`.
Layout: `version`, `look` (as saved), `view` (`colour`, `decals`, `decals_block_roots`, `roots_under_art`: the page's
defaults), `object_displacement` (`{"default": 0, "objects": [{"display_id", "weight"}]}`, HB-0745: how strongly a map
object pushes grass aside, scaling push strength only; displacement is OFF by default (nothing is seeded, `objects` is empty
until weights are authored); the page's "Object displacement" list and Objects mode store the user's weights),
`tiles` one per line: `{"id", "rows"}` or `{"id", "full": true}`, plus optional `"dense"`. It prints tile
counts (full / masked / dense), output bytes and run time.

## 8. open questions (look and feel, for the user)

Answered (user, 2026-10-23): tufts with spacing and livelier wind (built, sect. 2); do not clear grass under tree
canopies (built, sect. 4); only distinct green grass at 75 %+ confidence, per-pixel masks, a full pass over every
tile with a review queue (built, sect. 7); dungeon moss listed separately, rejected by default (built). Tall-grass thickets: on hold.

Still open:

1. Tufts read subtly at 1x because blades take their root's own colour. More tip contrast, taller tufts, or wider
   spacing?
2. Colour: "stretch source pixels up" (default) or a flat "root pixel colour"?
3. Decals: should they follow the client rule (sort and occlude as objects, the default), or count as flat ground?
4. The 29 tiles left in the review queue (sect. 7): grass growing into cobblestone and at the water's edge.
5. Tall tufts drawn on sand or rock are held under the bar (not_auto): paint them by hand, or leave them bare?

## 9. High-quality preview and Objects mode (HB-0745)

- Game view "Quality preview": Standard (a 2 px tapered blade at world resolution) or High (output resolution, scale chosen in "Output", shown 1:1 in a scrolling box). Standard is hard pixels (drawBladesStandard, last blade wins); High is coverage per output pixel keeping the last two blades, and draws only the visible part of the scroll box (drawBladesHigh). Colour is the 2x2 patch average of the ground after the grass tint; a view option kept in localStorage, never in the look.
- look.high = {blade_width 1-6 (2.5), taper 0.2-2 (0.6), midrib 0-0.5 (0.18)}; a missing block means the defaults; Save look writes it and export_grass.py copies it inside look as saved.
- Objects mode (mode buttons): hover = footprint, click = select (all placements of that display id highlight, the list follows); the panel sets the Displace weight and the sim pushes grass live (reach = the 24 px footprint band, weight scales strength only: sim.js setPush). The press is the client formulas verbatim (sim.js pressBlade: per footprint tile a smoothstep strength shrinks sway and height, and a push of up to 16 px leans the tip sideways; the band is look.object_reach * 32 px, slider 0-0.10, default 0.05, saved in the look globals). Objects mode never paints.
