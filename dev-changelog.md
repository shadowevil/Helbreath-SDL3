## Grass blades

### Client

**Added**

- HB-0742 / HB-0745: grass blades in the world. They are baked per 8x8-tile chunk on the worker pool (`grass_bake`, `grass_field`) from `data/grass_tiles.json` in `general.hba`. That file is the grass painter's export: masks, look, `look.high`, `look.object_reach` and `object_displacement`. The `sdl_grass` compute passes on the renderer's GPU device lay the blades out (`shaders/grass_compute.hlsl`: prepare, claim, write), and `shaders/grass_blades.hlsl` composites them. With no depth stamp, grass is off.
- Graphics settings, persisted in `client.json`:
  - Grass on/off, Density, and Average height (0-100% maps to 10-100% of the authored height).
  - Grass displacement on/off.
  - Grass quality: Standard draws tapered 2 px blades at world-layer resolution. High draws at window resolution with a curved taper, a midrib and analytic edge coverage, over the composited world; over-expose, light shafts, glows and late world items move to a premultiplied late layer.
- Grass displacement:
  - Bodies press with their rest-pose feet (`shadow_caster::contact_shape_of`); corpses press with their whole silhouette.
  - Dropped items press with their icon's solid pixels.
  - Map objects press only by an authored `object_displacement` weight (0-1, keyed by display id), reaching `look.object_reach` past the footprint (a share of a tile, 0-0.10, default 0.05). No object is weighted by default (user decision: the footprint's root-free edge already reads well, and a visible reach looked like a halo). The machinery and the painter's Objects mode stay, for later.
  - Presses ease in over 0.15 s, hold 0.5 s, then spring back over 0.8 s on a smoothstep. A walking body leaves up to 3 fading trail presses, 16 px apart; an evicted press is released, never erased.
  - Invisible bodies press nothing.
- Depth stamp blue channel:
  - A grass-roots-blocked flag, so no blade roots under object art.
  - A dropped-item mark (blue above alpha) from hard-edged item silhouettes drawn with the new `tint_blend::mark` blend, so items sit on top of the grass.
- `grass` stats and the `render_grass` frame section on the agent bridge, under `DEF_CLAUDE_TESTING`.

**Changed**

- Density and Average height apply per frame from a full bake, through a per-tuft keep rank and a height scale eased over 0.2 s, with no rebake or upload.
- Grass GPU memory:
  - A pool chunk is evicted only after 3 idle frames.
  - Wholly rewritten per-frame buffers and textures are cycled.
  - Turning grass off frees every grass buffer and texture; switching High to Standard frees the late layer.
- GPU passes, optimised with no visible change:
  - Write passes run once per layer pixel.
  - Claim passes take blades front-first and skip no-op atomics.
  - Object presses gather tiles one out (9, not 25).
  - Measured grass cost: Iris Xe High at 1080p, 8.2 to 2.7 ms; RTX High, 1.21 to 0.33 ms.
- The Settings window's height is fixed from at most 12 rows (`window_sizing_rows`). Taller pages, Graphics included, scroll in their pane.
- The grass table is read at map load, not on the first world frame.
- `entity::rest_action()` is public, and the `rest_sheet` pass-through is removed (shared code; read-only).

### Project

**Added**

- HB-0741: `src/tools/grass_painter/`, a local grass prototype, tile classifier and exporter (port 18560).
  - `classify_tiles.py` classifies every tile for grass (40,390 tiles, 3,733 at 75%+), and `grass_overrides.json` holds the hand checks.
  - Painting by Area and Tile, with Normal and Dense passes, presets and a saved look.
  - A Standard/High quality preview that matches the client's shaders, with High blade sliders.
  - An Objects mode for per-object displacement weights, and an object press reach slider.
  - `export_grass.py` writes `grass_tiles.json` for the client.
- `src/tools/grass_timing/`: a chunk-bake bench in any build configuration. Its doc is `.claude/docs/performance_measurement/grass-timing-instrument.md`.

**Changed**

- `embed_shaders.py` compiles every `.hlsl` under `src/client/shaders/`, including `cs_6_0` compute and per-entry-point blobs. The teleport smoke, water surface and AA sample shaders are now tracked `.hlsl` sources.
- `client.vcxproj` honours `/p:SkipClientDeploy=true`, which builds without deploying to `bin/client`.
- Rules recorded: Release may carry the testing tooling for a measurement, reverted immediately after (CLAUDE.md); bots turn god mode on at login unless testing combat (agent bridge playbook).

Summary: Grass blades are baked from the painter's export and drawn on the GPU at Standard or High quality, with live density, height and displacement settings, items over the grass, and an optimisation pass. (2026-10-24)
