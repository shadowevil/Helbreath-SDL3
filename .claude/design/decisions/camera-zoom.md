# camera zoom (BUILT 2026-06-15, user)

_Split out of `.claude/design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._


A camera zoom-out that steps the world view out in quarter (linear) increments, built on the
display-scaling pipeline (`display-scaling.md`). User directives: quarter steps up to 4x the area, the player tile
always centered, tiles stay seamless (whole 32px), partial tiles at the view edges are fine, client
camera only for now (server streaming unchanged).

- **A quarter-step linear zoom factor (a persisted `graphics_settings.camera_zoom`, float in [1.0, 2.0]).**
  1.0 = today's close-up (a 640x480 world view, 20x15 tiles); 1.25 = exactly the 800x600 view (25x19);
  2.0 = 4x the area (a 1280x960 view, 40x30 tiles). Five quarter steps: 1.0 / 1.25 / 1.5 / 1.75 / 2.0.
  The `z` key steps the zoom OUT by one quarter, wrapping back to the close-up past 2.0 (a shipping
  feature, persisted to client.json, clamped + quarter-snapped on load). The shipping DEFAULT is LOCKED
  to 1.25x (the 800x600 view, `default_camera_zoom`) per user decision; the step mechanism stays
  available for future refinement.
- **The camera transform stays strictly 1:1; the view is 640x480 scaled by the zoom.**
  `apply_camera_zoom(zoom)` grows the camera viewport to round(640*zoom) x round(480*zoom) and the
  anchor to round(320*zoom) x round(248*zoom) (`camera::set_viewport`), and scales the render radii by
  the zoom; origin/to_screen/to_world/subpixel are unchanged. The view stays 4:3 (so it fills the window
  with no extra bars and the player tile is centered - the original anchor scaled), and tiles always
  render at their native 32px into the world layer (seamless, full detail) - never downscaled. Partial
  tiles at the view edges are fine (user directive).
- **The world layer composites at its own size when zoomed.** At zoom 1.0 the view IS the 640x480
  logical view, composited through the always-on LETTERBOX presentation as before. When zoomed the view
  is larger than the 640x480 logical UI space, so `end_world_layer` momentarily resizes the logical
  presentation to the world-view size for the one composite blit - SDL then computes the letterbox fit
  and applies the sub-pixel scroll - then restores the 640x480 presentation before returning (so the
  UI/HUD/cursor pass and the next frame's mouse mapping stay in their normal space). At the default
  1280x960 window the composite is an exact integer magnify at 1.0x (2x) and 2.0x (1x) and sharp-bilinear
  in between; the UI / HUD / minimap / cursor never zoom.
- **Mouse -> world under zoom.** The mouse arrives in 640x480 logical space; `tile_at_screen` multiplies
  it by the zoom for the WORLD hit path only. Because the world view stays 4:3 and shares the same
  letterbox as the UI, this is exact at every zoom (UI hit-tests are not remapped).
- **Server stream range tuned for the locked 1.25x view (2026-06-15).** The world server's object AOI
  (`object_aoi_radius_tiles`) was raised 24 -> 30 to cover the client's object render radius at 1.25x
  (ceil(14*1.5*1.25) = 27) plus a few tiles of margin; it also bounds teleport-tile streaming. The
  entity AOI (`aoi_radius_tiles` = 20, Chebyshev) already covers the 25x19 view (~13-tile half-extent),
  so it was left unchanged. Zooming past 1.25x (still possible via `z`) would show the client-loaded
  ground but thinning streamed objects/entities at the far edges until the AOI is raised again (or made
  zoom-aware) - a later server task.
- **Object draw distance +5 (2026-10-04, HB-0339).** User: "Increase the object draw distance by 5 tiles". The
  client's object radius is now its own base of 25 tiles at zoom 1 (no longer 1.5x the ground radius), so 32 at the
  locked 1.25x, up from 27; the server's `object_aoi_radius_tiles` went 30 -> 35 to keep the 3-tile margin. It still
  bounds teleport tiles, ground items and ground-field cells. Measured cost: towns about +5 to +13 `object_appeared`
  on entry, dense hunting maps about +160 to +450 (+15-30%).
  Superseded on the client by HB-0340 (2026-10-04): objects cull by their art rect and ground items by tile against
  the view, so the client object radius is gone; the server streams per category (building 37, prop 29, tree 28,
  decal 16 tiles, an interactive object at least its use range).
- Verified by screenshot across the quarter steps (1.0 / 1.25 / 1.5 / 2.0: progressively more world,
  player centered, sharp, no seams, UI/HUD fixed size); adversarial review clean. Mouse click-to-move
  while zoomed needs a live click to confirm (the headless harness injects logical coords).
- **The zoom resize is the ONLY thing that re-seats the camera's anchor** (2026-09-28 sweep of `camera.h`):
  `apply_camera_zoom` grows the world target to `round(640*zoom) x round(480*zoom)` and the anchor to
  `round(320*zoom) x round(248*zoom)`, and scales render radii by the zoom - everything else about the
  transform (origin/subpixel/to_screen/to_world) derives purely from the viewport and anchor plus the
  world-pixel center, so it stays strictly 1:1 and untouched by anything but this toggle. See
  [`camera.md`](camera.md) for the general transform this sits on top of.
