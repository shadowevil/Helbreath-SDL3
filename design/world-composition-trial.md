# world composition & map editor â€” SHELVED TRIAL (resume notes)

**Status: shelved 2026-06-13 for a later update.** This document captures the full state
of the seamless-world experiment and the `reference/historical/src/mapedit` editor so the work can be
resumed cleanly. The one piece promoted out of the trial and into a firm go-forward
decision is the **compiled `.map` file format** â€” that now lives in `design/decisions.md`
("map data & .map format") and is *not* part of this shelved trial. Everything else below
is paused, not cancelled. Nothing here ships; `mapedit` is a dev-only tool.

The code all builds and runs as of shelving; nothing was deleted. Pick up from
"How to resume" at the bottom.

---

## 1. The concept (what we were trying)

Combine the original game's outdoor zones into **one large seamless landmass**, while
interiors, dungeons, towers, event maps, jails and fightzones stay separate "islands".

Evidence it is buildable but is re-authoring, not a mechanical merge
(`build/mapanalysis/teleport_graph.csv`, 824 teleport links mined from the per-map `.txt`):
the 1999 world is a **hub-and-spoke warp network** â€” essentially every gate is an
interior-point-to-interior-point warp, no two maps share an aligned edge. So a seamless
world means hand-placing maps on a global grid and **generating the border terrain**
between them from the originals' own tile patterns.

Mainland cluster identified: `middleland` (the 524x524 hub), `aresden`, `elvine`, both
farms, `2ndmiddle`, `huntzone1-4`, `icebound`. Everything else = island.

Per-map gameplay config lives server-side, never in the map binary: spawns, mob gen, limits
and BGM zone go to `gamedata.db`, while the map-derived objects and teleport tiles are split to
the server-owned sidecars described in Â§5 (`world.db`). See `decisions.md` â†’
"map data & .map format" for the authoritative routing.

---

## 2. The `.amd` analysis (facts â€” underpins both the trial and the `.map` format)

Mined from all 79 original `.amd` maps (3.12M tiles, 31.2MB; tooling + CSVs in
`build/mapanalysis/`; byte-level format in `reference/analysis/refined/asset-formats.md` Â§1):

- Each 10-byte tile record = floor id/frame (`u16`), object id/frame (`u16`, **98.3% empty**),
  one attribute byte (only ever `0x00/0x20/0x40/0x80` â€” bits never combine), and **one byte
  neither client nor server ever reads**, holding uninitialised editor memory (`0x00`/`0xCD`
  heap fill) â€” ~10% of every file is garbage.
- Floor frames carry the real entropy (per-tile variant dithering; RLE useless, avg run 1.1).
- Planar split + deflate shrinks the full set ~96% (to ~1.1MB).
- Water is implicit: a tile is water iff floor id == 19 (a magic number the `.map` format
  bakes into an explicit attribute flag at compile time).

### The 3x2 block lattice (key discovery, while building the seam solver)

The original ground art is painted in **3x2-tile composite blocks** (96x64px textures cut
into 32x32 cells; the frame field encodes the cell position; every map's block grid starts
at its own (0,0)). The whole world uses only **12,343 distinct blocks**. This is the
semantic unit the generator works on â€” block adjacency (39.5k east / 32.8k south rules) is
far tighter and more meaningful than tile adjacency. **Consequence:** placements must snap
to the 3x2 grid or no canonical seam can exist (phase misalignment is provably unsolvable).

### Mined grammar tables (in `pattern_db`, rebuilt at startup; CSVs are reference dumps)

- tile vocabulary: 43.6k distinct (id,frame); per-tile count + blocked probability.
- tile adjacency: ~77k directional rules per axis (`adjacency_east.csv`, `adjacency_south.csv`).
- block vocabulary + block adjacency (east/west/north/south) + block families by floor id.
- **2x2 block quads** (6x4 tiles of context) â€” the medium-range structure store (shore
  gradients, cliff runs, paths, ridges live at this scale). Top-1000 2x2 patterns cover
  54.6% of the world; top-10k cover 82%.
- CSVs: `amd_stats.csv`, `tile_stats.csv`, `floor_id_adjacency.csv`, `adjacency_east/south.csv`,
  `teleport_graph.csv`.

---

## 3. The editor: `reference/historical/src/mapedit` (~5,760 LOC, 19 source files)

Dev tool, part of `helbreath.slnx`. **Build** (whole solution, from the repo root):

```
& "C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe" helbreath.slnx /p:Configuration=Debug /p:Platform=x64 /m /v:minimal /nologo
```

**Run** `build/bin/x64/debug/mapedit.exe`. There is no committed debugger working directory
(`mapedit.vcxproj.user` is empty): launch from anywhere inside the repo â€” `find_repo_root()`
walks up to `helbreath.slnx`, so the input data resolves regardless of cwd, but
`mapedit_session.json` and the log are written **relative to the current working dir** (so
launch location decides where your session is saved/loaded). On launch it scans
`reference/original/files/mapdata` (the `.amd` maps + `.txt` warp data) and `reference/original/helbreath/sprites`
(the original tile/object paks, used straight for rendering). Non-test CLI overrides:
`--mapdata <dir>`, `--sprites <dir>`, `--session <path>`. Dear ImGui was vendored for it
(`external/imgui`, opt-in `external/imgui/imgui.props`, SDL3 renderer backend) â€” still
vendored while shelved.

| file | role |
|---|---|
| `amd_map.{h,cpp}` | `.amd` loader â†’ planar floor/object/attr arrays; the 3x2 block constants live here |
| `tile_art.{h,cpp}` | loads original SPRITES paks via the shared pak reader; serves tile textures + avg colors; tile-idâ†’pak registry |
| `teleports.{h,cpp}` | parses `teleport-loc` from every `.txt` into the warp graph + connectivity |
| `pattern_db.{h,cpp}` | mines the full grammar (tiles, blocks, adjacency, families, 2x2 quads) from all 79 maps |
| `solver.{h,cpp}` | `solve_seam` (banded WFC), `solve_fill` (shore-aware), `pick_family_block` (brush) |
| `override.{h,cpp}` | the override layer: regions (seam/fill/rect/brush), state, textures, the validator fields |
| `canvas.{h,cpp}` | placement list + camera; renders true tiles in the visible window, per-placement overview textures when zoomed out |
| `app.{h,cpp}` | composition root, input/tools, async generation (`run_generation` worker), sessions, autotest hooks |
| `ui.cpp` | the photoshop-style dock (menu bar, tool column, options strip, tabbed right panel, status bar) |
| `main.cpp`, `stb_implementation.cpp` | entry point; stb impl |

### Rendering / canvas

Placement-based (NOT the chunked design once sketched): each placed map renders its real
tiles in the visible window at close zoom, and a cached 1px-per-tile overview texture when
zoomed out. **Objects are not rendered** (stripped by design). Drag = offset change; tiles
are only ever copied at generation/export. Placements snap to the 3x2 block grid.

### The override layer (the only writable surface)

Placed originals are immutable by construction. Everything generated or painted lands in
`override_store` as `override_region`s tagged by source (`fill` / `rect_fill` / `seam` /
`brush`). Brush strokes are stored separately in `app` (a block map) and are the one
**authored, non-derivable** content â€” persisted in the session as block VALUES. Seams/fills/
rects are **derived** (re-solved from the layout + seed each pass). Override tiles highlight
yellow; failed zones highlight red with a reason.

### The generation engine (`solver.cpp` + `run_generation` in `app.cpp`)

- **Seam solver** (`solve_seam`, also used by rect-fill): the seam zone = overlap of two
  placements' rects expanded by the merge margin. Solved on the block lattice in overlapping
  16-block bands along the long axis; each band is WFC â€” arc-consistency propagation + DFS
  backtracking with reshuffled restarts, candidate ordering preferring 2x2-quad fit and
  observed frequency, originals preferred so each side keeps itself and invention
  concentrates at the junction. Per-band time budget; a band that can't solve leaves a hole
  (originals show through) and is reported, never scrapping the whole seam.
- **Bucket fill** (`solve_fill`): shore-aware. Flood the contiguous empty region from the
  click; eat a **noise-varied depth** (1..5 blocks) of the map edge into the fill so the
  coast is never straight; distance-BFS from the land interface; deep interior forced to the
  eyedropped family, a coastline band (within `shore_depth_blocks = 4`) solving over the full
  vocabulary so cross-family transition blocks (beach, shallows) appear. Tiered fallback
  keeps the two committed (west/north) neighbours hard so a dead-end costs at most one novel
  pair, never an unconstrained invention.
- **Brush** (`pick_family_block`): paints 3x2 blocks of the eyedropped family,
  neighbour-conditioned through the block tables.
- **Validator / metrics** every region reports: `novel_pairs` (tile adjacencies absent from
  the mined tables â€” the hard canonical guarantee; seams hit **0**) and `novel_quads` (2x2
  arrangements the artists never used â€” the **"looks wrong"** metric). Plus a walkable-path
  connectivity check across seams.

Code anchors (`solver.cpp`): `solve_band()` (the per-band WFC core, ~L237), `solve_seam()`
(~L700, bands a zone, also used by rect-fill), `solve_fill()` (~L991, shore-aware),
`pick_family_block()` (~L918, brush). `run_generation()` (the worker entry that orders
fillsâ†’rectsâ†’seams) is in `app.cpp`. Tunable constants at the top of `solver.cpp`:
`band_size_blocks = 16`, `band_overlap_blocks = 4`, `band_budget_milliseconds = 2000`,
`max_domain_size = 16384`; `shore_depth_blocks = 4` and `morph_max_blocks = 5` are local to
`solve_fill`.

### Async architecture (so the UI never blocks)

All generation runs on a worker thread off an immutable `generation_input` snapshot of the
layout. The main thread stays responsive (pan/zoom/tools never freeze), builds textures and
applies results when the worker signals done. A layout change mid-solve flips a
`cancel_token` (solvers poll it per band/row) and restarts. **Maps are never freed while a
worker references them** â€” `finish_pending_generation()` (cancel + join) runs before any
remove/clear/session-load/shutdown. Autotest forces synchronous generation for deterministic
screenshots; `--autotest-async` exercises the threaded path headlessly.

### Tools (photoshop-style, exactly one active)

select (V), eyedropper (E), brush (B, size 1-8 + square/circle + live outline), fill (G,
click-to-flood), rect (R, drag-marquee). ESC â†’ select; middle/right drag pans. Warp links
removable with **T** (hover; original `.txt` never altered, removals are restorable session
state). Merge depth slider 4-40 tiles (default 16). Manual or auto map bounds (the future
export extent; canvas itself stays unbounded).

### Sessions

JSON (format version 2), default `mapedit_session.json` in the working dir. Stores:
placements (name + tile position), fill ops, rect ops, manual bounds, seam margin, removed
teleports, and brush strokes (as block values). Derived overrides regenerate on load.

### Autotest flags (all under `DEF_CLAUDE_TESTING`; exact strings, parsed in `app.cpp`)

`--autotest-maps`, `--autotest-place "name:x,y;..."`, `--autotest-fill "id:bx,by"`,
`--autotest-rect "x,y,w,h"`, `--autotest-bounds "x,y,w,h"`, `--autotest-paint "id:bx,by:count"`,
`--autotest-tool <name>`, `--autotest-async`, `--autotest-view "tx,ty,zoom"`,
`--autotest-cursor "x,y"`, `--autotest-frames N`, `--autotest-shot <path>`. The gallery script
is the canonical worked example of these.

### The gallery harness (how quality was measured)

`src/tools/scripts/mapedit_gallery.ps1 -Label <name>` runs ~10 fixed scenarios (merges,
shoreline fill, rect, brush) â†’ `build/gallery/<name>/` screenshots + `summary.txt` solver
metrics. Existing baselines: `baseline`, `quads`, `shore`, `async`. **Re-run the gallery and
eyeball it before/after every generator change** â€” it is the regression net.

**Pass criteria (the objective bar):** in `summary.txt`, every seam scenario must report
`novel 0` (zero novel tile pairs â€” the hard canonical guarantee); any `no canonical` or
`unsatisfiable` line is a regression to investigate; `novel_quads` is the soft visual metric
to drive *down* (lower = fewer pattern-wrong arrangements). Then eyeball the PNGs for
"does it belong".

---

## 4. Where it got to (results + what's open)

**Proven:** aresden joined seamlessly to middleland's south edge (336x32 seam, **novel 0**,
natural terrain across the join). Shoreline fill: 9024 blocks in ~230ms, novel pairs at the
join cut ~99% (7144 â†’ 84). Town-town and biome-clash merges solve clean. Async + the
photoshop UI are done and validated.

**Open quality items (the resume backlog, roughly priority order; each with its code anchor):**
1. **Hard 2x2-quad enforcement** in the seam solver â€” currently quads only bias ordering
   (`solver.cpp` candidate ordering inside `solve_band()`); making an unseen quad a hard
   contradiction should crush the classic seam's `novel_quads` (344) and kill the "random
   cliffs that don't belong" / lost ridges & paths. *Anchor: `solve_band()` ordering +
   propagation, `solver.cpp`.*
2. **Cliff/edge structure tree-traversal** â€” when a boundary block is a cliff/shore/edge,
   walk the connected structure outward to read its surroundings (even tiles we won't
   overwrite) before choosing, so multi-block structures stay coherent. *Anchor: new context
   pass feeding `solve_band()` candidate scoring, `solver.cpp` / `pattern_db` adjacency.*
3. **Backtracking fill** â€” route the fill's coastline band through the WFC `solve_band()`
   instead of the greedy scanline, to close the residual 84 greedy dead-ends. *Anchor:
   `solve_fill()` coastline pass near `shore_depth_blocks`, `solver.cpp`.*
4. **Brush window re-solve** â€” re-solve a small window around each stamp so paint integrates
   instead of stamping. *Anchor: `pick_family_block()` / `paint_block()` in `app.cpp`.*
5. **Click-to-reroll variants** â€” repeated fill/rect clicks on the same spot cycle new
   generations (drag stays deterministic). *Anchor: `apply_fill_at()` / `apply_rect_operation()`
   seed handling in `app.cpp`.*
6. **Rect surrounding-awareness + non-rectangular spill** â€” let generation reach a few tiles
   past the rect edge where the ground demands it (finish a cut cliff/shore), rather than
   truncating. *Anchor: rect path reuses `solve_seam()`; zone expansion in `run_generation()`,
   `app.cpp`.*

---

## 5. How to resume

1. Read `design/decisions.md` â†’ "map data & .map format" (the firm go-forward) for context.
2. Build (the MSBuild command in Â§3) & run `mapedit`; load a session or `--autotest-place`
   two maps; watch a seam derive.
3. Re-run `mapedit_gallery.ps1 -Label resume-baseline` to re-establish the current quality
   numbers (see the Â§3 pass criteria), then attack the backlog above, measuring each change
   against the gallery.
4. The pattern DB CSVs in `build/mapanalysis/` are regenerable reference dumps; the live
   tables are mined into `pattern_db` at startup from the `.amd` files directly.

**Relationship to the `.map` format:** the editor currently consumes `.amd` directly. When
the trial resumes, the assetc `.amd â†’ .map` conversion (the go-forward in `decisions.md`)
should be built first; the editor and the future client map renderer then consume `.map`.
Per the format decision, conversion splits the data three ways: the `.map` binary carries
**floor tiles + attributes only** (blocked/farm/water â€” **no objects, no teleport flag, no
region plane**); objects go to a `<name>.mapobj.json` sidecar and teleport tiles to a
`<name>.maptele.json` sidecar, both server-owned (loaded into `world.db`). The editor's
eventual **export** writes the composed `.map` (placements + baked overrides, floor tiles +
attributes) plus the matching object/teleport sidecars.
