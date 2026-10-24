## Authored tile and object light fixtures

### Client

**Added**

- `light_emitters.json` (in `tiles.hba`) takes new optional per-light keys `frames` (per-animation-frame overrides), `pool_brightness`, `pool_rim`, `casts_shadows`, `hidden_by_sprites` and `depth_row`, resolved once at load in `light_emitters.cpp`; `glow_rows` is accepted and ignored.
- `tiles.hba` `data/light_emitters.json` now carries 36 authored fixtures (45 lights):
  - wall-lamp clusters A, B, C, D, E, H and I as `tile_id` anchors;
  - objects 143, 288, 289, 480, 583, 637, 646, 725, 727, 728, 1021, 1022, 1023 and 1038;
  - single tiles 7116, 7139, 7144, 7167, 7486, 7496, 7514, 8192, 8222, 8227, 8258, 16442, 16450, 16455 and 16468.
- Live light reload (`light_reload.h/.cpp`, `DEF_CLAUDE_TESTING` only): a loose `<asset root>/dev/light_emitters.json` overrides the archive copy and is polled every 500 ms. A parse failure keeps the old store, and non-UTF-8 text is replaced, not thrown.
- Agent bridge commands `reload_lights` and `light_clock` pin the flicker clock for repeatable captures; the MCP side is `hb_reload_lights` / `hb_light_clock`.

**Changed**

- Tile and object lights are culled at the draw rather than the gather, and halo and core are depth-tested (decision 13). A map spot whose lights are all malformed no longer darkens its cell.
- The converted lamps 480 and 583 render as before: noon frames byte-identical, night frames within the 48-frame flicker envelope.

### Project

**Added**

- `src/tools/light_painter/` is a local web tool on port 18550 for authoring light fixtures on any placed object or tile.
  - Browse, search and pick from the game view.
  - Up to 8 lights per fixture, with undo and redo, copy and paste, animated flicker and frame playback, and a pinned game view.
  - Exports by merging into the archive's `light_emitters.json` under the client's own parse rules, and checks in to the live-reload path.
  - Drafts are kept in `painted_lights.json`, guarded by a content-hash revision so a stale tab cannot overwrite them; the export goes to `build/light_painter/`, and `selftest_export.py` covers the merge, including revert to a base entry.

**Changed**

- `plans/tile_lighting.md` sect. 5 records the draw-time cull as built.

Summary: Client tile and object lighting is data-driven from `tiles.hba` `light_emitters.json` with new per-light keys, a testing-only live reload and bridge controls, plus the new light painter authoring tool and the first 36 authored fixtures. (2026-10-23)
