# the map windows: big map, corner minimap dialog and the minimap engine's view API (BUILT)

_Part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`.
Rationale moved out of `bigmap_dialog.*`, `minimap_dialog.*` and `minimap.*` comments by the 2026-09-30 wave 3 sweep
(batch w3c2, HB-0168). The pyramid pak (levels, dimension cap, no chunk grid, empty for interiors) and the corner
widget's one-clamped-window behaviour are [`tile-registry/minimap.md`](tile-registry/minimap.md) and are not restated.
The dialog base's scale scope and drag floor are [`dialog-base-and-routing.md`](dialog-base-and-routing.md)._

_Size assessment (documentation_standards sect. 1): KEPT WHOLE. Three small classes that call each other; the corner
dialog's snap and the big map's camera both lean on the same engine bullets._

## the engine's two entry points (`minimap`)

- **Level choice picks the COARSEST LOD whose native px/tile still covers the requested scale.** The map is always
  downscaled, never upscaled into blur, and the coarsest qualifying level moves the least data. When even the finest is
  below the request it falls back to the finest. A level without a texture (a full view that would not decode) is skipped.
  (`minimap::level_for`, `minimap::draw_view`.)
- **`draw_view` is the big map's entry point and the big map owns the camera.** The dialog holds a centre tile and a
  continuous zoom and converts them to a tile rect; the engine only picks a level and blits it, clipped to the dest and
  letterboxed when the view exceeds a small map. The marker, if given, is drawn rotated at the player tile. The scale of
  the LOD textures is a live transform, the same as the corner widget's blit, and never a per-zoom re-bake (the resize
  rule and its scaled-in-game exception are `coding_standards/ui-kit.md` sect. 14).
- **The big map's maximum zoom is the finest level's own px/tile** (`minimap::finest_px_per_tile`, 0 when empty), so the
  view never upsamples the LOD it draws from.
- **Level 0 (the full view) is the BIG MAP's level and is decoded on its first draw.** The corner widget's zoom modes
  index from `m_widget_base`, the finest level the widget uses, with level 0 sitting below it; the widget never touches it. (This supersedes
  `tile-registry/minimap.md`'s "full-screen pan/zoom view" as a FUTURE item: it exists.)
- **The zoom mode has one source of truth.** The +/- keys and the wheel step it (`cycle_zoom`), the Settings Debug tab sets
  it to an exact mode, and the screen mirrors it into `game_settings` so the dropdown and the keys cannot disagree. The
  catalog's minimap LOD row clamps the stored int into the options it lists for the same reason (`settings-window.md`).

## the big map (`bigmap_dialog`)

- **It is a non-blocking overlay** (`blocks_world_input` is false): no dim veil, the world behind stays clickable, and the
  player can still move while it is open. The panel's own handlers consume pan, zoom and close.
- **Its text uses the SCREEN-density face, not `dialog_font_bold`, because it opts out of the UI scale.** A window that
  does not scale with the UI scale renders at screen density; a glyph atlas is NEAREST-sampled and crisp only where bake
  density equals draw density, and the dialog set (baked at screen x effective UI scale) would never match here at any
  setting. The mirror image of the tooltip and badge faults, where the dialog set is right (`fonts-and-text.md`).
  (`bigmap_dialog::draw_header_banner`.)
- **The live map draws inside the chrome's open area, then the feather overlay goes ON TOP** to blend the map into the
  frame. The overlay is drawn one logical px larger than the open area on every side, measured from its centre, so its
  torn-parchment fringe bleeds over the frame's inner lip and hides the sub-pixel anti-aliasing seam left where the scaled
  map meets the frame's hole. The open area and the close button are derived from the panel sprite's baked logical size
  EVERY frame and never cached, so they track the panel's position and the UI scale; the open area's source-pixel
  derivation is `art-derivations.md`. (`bigmap_dialog::render_background`, `open_area_rect`.)

## the corner minimap dialog (`minimap_dialog`)

- **It snaps to the nearest screen corner on release and re-seats against the LIVE window every frame except mid-drag.**
  A dock parked once against an old width would drift inward across a teleport, a resolution switch or a fullscreen
  toggle. So `layout_page` re-resolves the occupied corner (which half of the window the panel's centre lands in) and
  re-flushes it against the live `ui_width` and scale; the drag-release snap uses the same helper, so both resolve a
  corner the same way. `view_height` is a fixed 480, so only the width varies. The first placement is seated in `on_open`
  before the first render (no flash) and after that the user's drags and the manager's position restore own it.
  (`minimap_dialog::reseat_in_corner`, `snap_to_corner`, `on_window_drag_end`.)
- **Flush means the SCALED footprint meets the edge.** The base scales a window about its centre, so the logical panel edge
  is not the rendered edge; `snap_to_corner` offsets by (frame / 2) x (scale - 1), which is what lets the on-screen minimap
  meet the window edge with no gap. (`minimap_dialog::snap_to_corner`.)
- **Content first, frame on top**: the frame's inner lip covers the map's outer edge, so there is no seam. The marker is the
  facing arrow, 0 degrees = north; directions run 0-7 clockwise at 45 degrees a step.
