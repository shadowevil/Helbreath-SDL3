# assets sect. 3 - sprite pivots

*Part of `.claude/docs/assets.md` (the index). Read before authoring or fixing a pivot, or when an effect wanders, shakes or looks unfixed after a pivot change.*

A multi-frame effect's per-frame pivots **are its animation path** - the client blits at
`dest = anchor + pivot` (`effect_player::draw_one`), so the pivots alone decide whether a sheet reads as
a column rising from the feet or a blob pulsing in place.

The bake stripped pivots to `0,0`, so an all-zero sheet is *unauthored*, not centred. The recovery source
is the original 1999 `.pak` (`working/reference/original/Helbreath/SPRITES/`), mapped to our ids by the retired
recipe at `working/reference/historical/projects/assetpack/recipes/effects.json`. The original uses the same
convention (`dX = sX + pvx`, `Client/Sprite.cpp:105`) and the baked rects match the pak rects 1:1, so
**apply those pivots verbatim** - no smoothing, no origin shift. Both were tried and both were wrong.

Two things that will waste a cycle if you do not know them:

- **Check the effect's `light` block before blaming pivots.** A light with `follow_brightest_pixel` chases
  whichever pixel is brightest each frame and wanders; a bright light pool can bloom over the sprite
  entirely, so pivot changes produce *no visible difference at all* and the effect looks unfixed.
- **If a re-authored sheet shakes**, a per-frame measurement is being tracked instead of the authored
  pivots. Pivot tracks must be smooth.

When a visual fix fails twice, stop deriving it: render the frames, look at them, measure the actual
feature, draw the measurement on to check it by eye, then author per-frame values and prove it with all
frames stacked at their pivots (concentric = the anchor holds). Ask the user for a screen recording
early - it shows what the *engine* draws, which is the only thing that settles whether the fault is the
asset, the light, or the code.
