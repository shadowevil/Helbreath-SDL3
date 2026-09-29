# the camera: transform, follow model, and render-slide clock (BUILT 2026-06-14)

_Part of the decisions ledger. Index: `.claude/design/decisions.md`. New topic, filed from `camera.cpp/h` by
the wave 2 batch 6b short-comments sweep (2026-09-28). The FOLLOW POLICY (hard-lock vs eased free-cam, the
snap guard) is already settled in
[`world-objects/movement-and-pathfinding.md`](world-objects/movement-and-pathfinding.md) ("Camera"
paragraph) - this file holds the render-transform MECHANISM underneath that policy: the single client-side
viewer, its coordinate math, and the per-entity render slide it drives. Read the movement doc first for the
follow policy; read this one for how the transform itself is built and why it is shaped that way._

The camera is the single client-side viewer. It owns the world<->screen transform: a continuous CENTER
position in WORLD PIXELS mapped onto a fixed ANCHOR pixel of the view (the player's foot anchor, not the
geometric center, matching the 1999 layout). This centralizes the origin math the tile draw / grid previously
inlined, so every world draw (ground, entities, debug overlays) shares one transform and can never disagree.

## sub-tile precision and the floor-not-round rule

The center is a `double` so the view scrolls smoothly. `origin_x/y()` - the screen pixel of world-pixel
(0,0) - is the single integer shift every tile blit adds its whole-tile offset to, so the ground draws
seamlessly however the center is sub-tile placed. It is FLOORED, not rounded, so the discarded remainder
(`subpixel_x/y()`) is one-signed in [0,1): the world draws on this integer grid (crisp) and the whole layer
is then composited shifted by that remainder for smooth scrolling between whole pixels at any refresh rate -
not paced to one. The remainder is exactly 0 at a standstill, because a followed, non-moving entity's center
sits on an integer tile center, so the still frame stays pixel-perfect with no special-casing. Tile draws use
`origin_x/y()` - a single integer shift - so adjacent tiles stay seamless; entities draw through `to_screen()`.

Resizing the viewport (the camera-zoom toggle, [`camera-zoom.md`](camera-zoom.md)) re-seats the anchor: the
world target becomes `view_w x view_h` and the player foot anchor moves to `(anchor_x, anchor_y)`. The
transform stays strictly 1:1 (world px == target px), so tiles always render at their native size; only the
world-view size, and thus the composite's magnify-to-window, differs between zoom levels. Only the viewport
size and anchor change on a resize; the transform itself (origin/subpixel/to_screen/to_world) derives purely
from these plus the world-pixel center, so it stays 1:1 and untouched.

## the render slide: continuous position between tiles

`entity_render_center` is the continuous render position of an entity in world pixels (its tile center): it
lerps from the slide origin to the destination tile by the action clock, sampling a little past the last sim
step (`interpolation_alpha * step`) so motion is smooth between sim ticks. It is shared by the camera (to
follow a target) and the screen (to place each entity), so they can never disagree.

- **The slide is gated on its OWN clock, not on the action**, so it survives an action change: a step
  interrupted by a flinch keeps gliding into its destination while the hit animation snaps in place. A slide
  that has already run out is exactly on the tile, so a stop stays crisp. A dash LUNGE is the exception - it
  is paced off the attack swing's frames instead (see
  [`creatures-and-npcs/melee-combat-dash-and-crits.md`](creatures-and-npcs/melee-combat-dash-and-crits.md)
  for the frame-to-frame timing). Only an entity with a render slide still in flight, or one mid dash-lunge,
  draws between tiles; everything else sits exactly on its tile.
- **The slide origin is FRACTIONAL**: a slide that began while another was still on screen starts from that
  sub-tile position, so consecutive steps read as one continuous glide instead of a pop per step.
- A target that jumps farther than one and a half tiles (a warp/teleport/reject snap-back) is snapped to
  instead of dragged across the map - bigger than any single walk/run step, and consistent with the >1-tile
  snap guard `movement-and-pathfinding.md` already documents for the free-cam.
