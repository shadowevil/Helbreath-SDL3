# shapes and borders: rounded shapes, the three radii, kit borders

_Entry of the UI kit index (`../ui-kit.md`, sect. 14). Read before drawing any rounded box, outline, pill or callout, or choosing a corner radius or border weight._

**What it is.** Anti-aliased rounded primitives drawn at real output pixels, with three shared corner radii and one
border rule, so no widget keeps its own.

## Use it when / don't

- Use these for every flat rounded UI object: tooltips, chips, pills, bars, wells, bubbles.
- Don't pick a radius or border width as a literal. Don't draw a logical-size shape and scale it up (HB-0493).
- For a panel made of baked slices use [panels-and-titles](panels-and-titles.md); for a ready chip or pill use
  [badges-and-chips](badges-and-chips.md) or [chat-pieces](chat-pieces.md).

## API (`content_box.h`)

- Radii, logical px (user rule, 2026-10-13: three kit radii, mostly tight and tooltip): `ui_corner_radius_tooltip`
  (4: tooltips, popups, say bubbles), `ui_corner_radius_tight` (half of it: small elements), `ui_corner_radius_wide`
  (double: large panels), and `ui_corner_radius_round` (a shape, not a size: a disc or pill for the unread badge and
  presence dot). Helpers clamp a radius to half the shorter side.
- Fills: `fill_rounded_rect(target, area, radius, fill, rounded_corners)`; `fill_rounded_rect_shaded(..., top,
  bottom)`; `rounded_corners` (`all`, `bottom`, single corners) squares a side that hangs from an edge.
- Strokes: `stroke_rounded_rect` (1 px logical over a fill) and `stroke_rounded_rect_crisp(target, area, radius,
  line, border_px = kit_border_px, corners)` (whole output pixels, even thickness). `stroke_rounded_rect_open_bottom`
  leaves a gap for a callout tail.
- Border rule, OUTPUT px: `kit_border_px` = 1 on every side, never thinner; `kit_max_border_px` = 2, never
  thicker.
- Composites: `draw_pill_frame(target, box, fill, line, border_px)` (chips, return pills); `draw_callout(...)` (a
  speech plate with its tail as one shape); `fill_pie_sweep` (a countdown veil; a trailing `pie_direction`, `clockwise` by default or `counter_clockwise`).
- Glow: `draw_inner_glow(target, area, radius, reach, tint)`, a soft falloff inside `area` from its edge inward over
  `reach` logical px, one cached bake nine-sliced to any size; colour and strength come from `tint`, so hover and
  pulse states cost no bake (HB-0689, the character-select card glow; it replaced the `select_glow` sheet).
- `release_rounded_shapes()` frees the cached shape bitmaps at shutdown.

## Example

A tight-radius well with a crisp 1 px rim (colours from `ui_colors.h`; names illustrative):

```cpp
fill_rounded_rect(target, m_box, ui_corner_radius_tight, ui_colors::pane_fill);
stroke_rounded_rect_crisp(target, m_box, ui_corner_radius_tight, ui_colors::pane_border);
```

Call site references: `tooltip_style::draw_box` (tooltip radius), `draw_chip`, `draw_progress_bar`.

## Properties and variants

A new look is a new radius ROLE only if the user asks; otherwise reuse one of the three. Heavier outline: pass
`border_px` 2 (the maximum) rather than a new function. A partly square shape uses `rounded_corners`.

## Gotchas

- Shapes are cached bitmaps keyed by size, radius and corners; a flat box needs only its corners (nine-sliced).
  Drawing at a fractional logical size defeats the crisp path: snap the rect.
- Thin and tooltip radii are the usual choices; `wide` is reserved for large panels.
- Thick borders are not wanted (user preference 2026-10-13: 1-2 px at output resolution, never thick frames).
