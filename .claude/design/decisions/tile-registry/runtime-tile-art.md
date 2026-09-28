# tile registry H2/H3: the runtime tile pak, the per-map GPU atlas, debug aids (BUILT 2026-06-13)

_Split out of `.claude/design/decisions/tile-registry.md` to keep lookups cheap; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._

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
