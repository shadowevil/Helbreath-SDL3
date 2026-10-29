# 0003 - the light-occlusion depth buffer stamps ONE row per sprite

> **Status (2026-10-29, HB-0773 sweep): FIXED - per-column depth rows for large objects (HB-0341, done). Residual: HB-0344 (blocked) covers a character in front of a set-back building column.**

Logged 2026-09-04, found while working out why the rebuilt buildings sort badly against entities. It
is the same fault in a different pass: not being fixed now because the sorting question it belongs to
is still open.

## What happens

`draw_world_depth` builds a per-pixel buffer holding, for each screen pixel, the world ROW of
whatever sprite is visible there. The lights read it to decide what blocks a pool of light. Every
pixel of a sprite is stamped with a **single row**, taken from the sprite's anchor:

```cpp
// in_game_screen.cpp:2559
const double row = item.entity != nullptr
                       ? entity_render_center(*item.entity, extra_seconds, tile_pixels).y / tile_pixels
                       : static_cast<double>(item.tile_y) + depth_tile_center_row;
stamp_caster_silhouette(target, item, extra_seconds, worn_of(item), depth_tint_for(row, view_tile_y));
```

That was correct while every object in the plane was roughly tile-sized: a sprite one tile across
really does occupy one row. It stopped being correct when the towns were rebuilt from whole
buildings. `id1014` is 830x1008 px - **26 x 31 tiles** - and the whole of it stamps the single row of
its anchor tile. So as far as the lighting is concerned, a cathedral is a 31-tile-tall cut-out
standing in one row.

The visible consequence is that a light pooling near a big building is occluded by the wrong depth:
the building blocks (or fails to block) uniformly across its whole height, instead of its near wall
blocking and its far roof not. The buildings are new and unlit at night in most of the towns, so
nobody has reported a specific scene yet - this was found by reading, not by looking.

## What should happen

A pixel's stamped row should be the row of the GROUND POINT that pixel belongs to, which for an
upright sprite is constant per column and varies across columns: a wall's pixels all belong to that
wall's base row.

That is the same per-column contact profile the draw-order work needs, derived from the sprite's own
alpha - for each tile column, the lowest scanline holding a run of opaque pixels. Measured on
`id1014`, the profile runs from row 97 in column x203 down to row 87 in column x218, a **10-row**
spread that the current stamp collapses to one. One profile would serve both passes.

## Where it is

- `src/client/in_game_screen.cpp:2541` - `draw_world_depth`, the loop above.
- `src/client/in_game_screen.cpp:2340` - `stamp_caster_silhouette`, which draws the silhouette in one
  colour; a per-column row means stamping in column bands rather than one quad.
- `depth_tint_for` / `depth_row_biased` (`in_game_screen.cpp:929-963`) encode a row as a tint. They
  are unchanged by this: still one row per band, just more than one band per sprite.

## Reproducing it

Not reproduced by eye. To see it, put a light source beside one of the rebuilt buildings at night
(`id1014`, `id1024`, `id1025` are the tallest) and compare the pool's occlusion at the near wall
against the far roof - the buffer holds the same row for both.

## Not known

- Whether it is visible in practice at current light sizes, or whether `pool_depth_softness` (1.5
  rows) hides it. That should be measured before anyone spends effort on it.
- Whether the shadow pass (`in_game_screen.cpp:2274`, the other `stamp_caster_silhouette` caller)
  has the same assumption baked in. Only the depth pass was read.
- The cost of stamping N column bands instead of one quad per large sprite, in Debug AND Release.

## Notes

Related: the draw-order half of the same problem is unlogged and still under discussion - a single
sort key taken from the anchor tile cannot order a concave sprite against entities standing beside
it. If that is solved with a per-column profile, this bug is fixed by the same data.
