# the minimap (REBUILT 2026-06-15; supersedes the 2026-06-14 runtime-bake design)

_Split out of `.claude/design/decisions/tile-registry.md` to keep lookups cheap; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._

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

_Update 2026-09-30: the full-screen pan/zoom map named above as a future view is BUILT (`bigmap_dialog`). Its camera, the engine's `draw_view` and the corner dialog's corner snap are `map-windows.md`._
