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

## deferred tile-sheet decode (2026-09-29 pass, from `tile_sheet_set` / `tile_atlas` comments)

- **`tile_sheet_set` construction is DELIBERATELY PIXEL-FREE.** It takes the group's frames and dimensions from the
  archive directory and each sheet's pixels are read and decoded on its first `decoded()` call. Measured: the tile
  group is 44 sheets decoding to ~194 MB of RGBA (~254 ms in Release, ~2.9 s in Debug), while a single map references
  between 1 and 19 of them and the town map 3. The atlas packer only asks for the sheets the map's tile_ids resolve to
  (it resolves each cell against the sheet DIRECTORY first, so a tile_id pointing at a frame the sheet lacks never pays
  for that sheet's decode), so a map now pays for those and nothing else.
- **Deferring must never move a decode out of the load and into a frame.** A stall mid-play is a worse outcome than a
  slow load. `tile_sheet_load_scope` declares that the enclosing scope IS a map load; outside one, `decoded()` reports
  the decode loudly - a log warning and, in a testing build, a `client.warnings` journal event, a first-class event so a
  driving agent can wait on this specific fault by type rather than pattern-match log text (the `sound_refused`
  precedent). The size is known from the slot's geometry before a byte is read. The scope is re-entrant (a COUNTER, so a
  nested scope - an overlay loaded inside a map load - cannot close the outer one early) and MAIN-THREAD-ONLY by design:
  every map load and atlas build runs on the frame-pump thread, so a plain counter is the honest signal and an atomic
  would imply a threading story that does not exist.
- **A GAP is "the converter skipped this slot"**, answered from the directory; it is NOT "the pixels have not been
  fetched yet" - conflating them would make every deferred sheet look like a gap. One unreadable sheet fails its own
  slot instead of throwing out of the atlas build, so the failure names the sheet that caused it.
- **The seasonal re-skin overlay (`tile_variant`, e.g. the warehouse holiday ground)** is a small standalone tile pak
  (`sprites/tiles_<tag>`) plus a sidecar of the exact tile_ids it replaces (`data/tiles_<tag>.json`), baked by `assetc
  tiles-variant`. When active the atlas reads those ids' 32x32 cells from it; dormant, it sits in memory ready for the
  server to switch on - a seasonal swap costs one tiny pak, not a second full tile set. The k-th covered id sits at cell
  `tile_sheet_cell_of(k+1)` (the packing `build_tiles` uses), so list position is the only mapping needed. A missing
  pak/sidecar is non-fatal (logged once; the overlay just never overrides anything).
- **The atlas packs a near-square grid of 32x32 cells with no padding**: nearest-neighbour blits sample exact integer
  rects, so neighbours never bleed. A default-constructed or failed atlas is empty and every draw a no-op - a missing tile
  pak degrades to no ground, never a crash. (`sprite_collection` follows the same rule: an out-of-range or missing slot
  reports once per index and returns the shared empty sprite, so a missing asset renders as nothing with a log trail.)

