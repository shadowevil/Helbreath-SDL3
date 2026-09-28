# reuse & the UI kit (section 14)

_Split out of `.claude/docs/coding_standards.md` to keep lookups cheap. Section numbers are UNCHANGED, so an existing citation like "coding_standards.md sect. 14" still resolves - here. Index + quick reference: `.claude/docs/coding_standards.md`._

## 14. Reuse & the UI Kit

Do not re-implement what the codebase already provides. Before writing UI draw code, reach
for the shared helpers; a copy-pasted draw loop is a defect to be collapsed, not a style
choice. This section codifies the `/simplify` consolidation pass, which removed roughly eight
duplicated button-draw loops, six per-screen font loads, five copies of the title-plate math,
and several screen-local color sets. Reusing the kit is now the standard, not an option.

### Shared draw helpers (`content_box.h`)

- **Kit buttons** -> `draw_kit_button(target, buttons_sprite, label_font, area, label, base_frame, hovered, pressed)`.
  It owns the normal/hover/pressed frame selection (`base_frame` + 0/1/2) and the centered,
  shadowed label. Never re-write the "pick the frame by state, draw it, then center the label"
  loop in a screen.
- **Title on a content-box plate** -> `draw_content_box_title(...)` centers a title on a
  dialog header's label plate; `draw_standalone_title_plate(...)` draws a floating plate above
  a headerless panel. Do not hand-roll the label-rect + `measure_text` + centering math.

### Shared resources

- **Colors live in `ui_colors.h`** - `button_label`, `button_label_shadow`, `title_on_label`,
  `dialog_good`, `dialog_bad`, the panel inks, and so on. Reference them; never redeclare a
  color literal inside a screen `.cpp`. A new shared shade goes in `ui_colors.h`, once.
- **Fonts come from `screen_context`** - `font_regular`, `font_bold`, `font_title`, `font_damage`,
  `font_label`, `font_icon` (and the `dialog_font_*` set at dialog density). They are pinned
  `font_cache` entries, baked once per process and rebaked in place on rescale. Never load a
  per-screen font (no screen-local `m_label_font` and its rescale plumbing). A size no pinned
  binding covers is asked for through `ctx.fonts` (the cache), never resampled from a near one.
- **Panel and dialog titles use `font_title`** (avqest), not the body face - `draw_content_box_title`
  and `draw_standalone_title_plate` take it explicitly, and `draw_content_box_header1_title`
  resolves it itself from the cache.

### Measure once, draw many

Static layout - text metrics, auto-sized panels, button rectangles that never change for a
screen's lifetime - is computed in the constructor and cached. `render()` only draws; it does
not re-measure every frame. (`exit_screen` is the reference: it measures its farewell block
and panel once in the constructor.)

### When a helper is missing

The signal is the fourth screen that needs the same draw. At that point add a shared helper
next to the content-box / UI-kit helpers rather than copying the third one again.

### Resizing art is done ON THE ASSET, not in code

To make a sprite / panel / widget bigger or smaller, **the frames themselves must become the new
size**, so the draw code - which derives all geometry from the frame sizes - follows automatically.

> **The baker this rule was written for no longer exists.** `assetc` and its successor `assetpack` are
> both retired to `working/reference/historical/projects/`, and the HBA Workbench has no resize tool (its
> `replace_frame` is size-locked). There is currently **no supported way to re-bake art at a new
> size** - if a task needs one, ask the user rather than inventing a path. See `.claude/docs/assets.md`
> §4. The prohibition below still stands regardless.

Do **not** add render-time draw scaling (a `draw_scaled` pass, a
`chrome_scale` factor, new `*_scaled` sprite methods) to resize art. The only thing code may adjust
after a re-bake is an absolute-pixel layout offset that needs to re-seat the resized art - that is
positioning, not scaling. Reach for in-code scaling ONLY when explicitly asked for it. (Binding
user rule.)

### Slicing art is baked too - no client-side slicing

9-slice / 3-slice widget art (panels, tabs, scrollbars) is baked as **individual slice frames
(rectangles) in the pak**, exactly like the content-box slices live under the ui_kit sprite. Slice
art is authored **9-patch style**: 1px **fully-transparent guide rows/columns** mark the slice
boundaries. The recipe declares `"slice": "horizontal" | "vertical" | "grid"` and assetc reads the
guides - dropping the guide lines and emitting one frame per opaque span (left..right / top..bottom /
row-major). A fill piece therefore never carries the empty guide pixels, which would otherwise tile as
gaps. Do NOT hand-author fixed-inset crop rectangles for slice art; let the guides drive it. The
widget then COMPOSITES the baked slices at draw time: blit the corner frames
(position only) and **TILE the fill pieces** (the 3-slice middle, the 9-slice edges + center) with
`draw_tiled` - tiling repeats the texture at native scale; **never stretch the fills** (it loses
texture quality), the way `draw_content_box` already tiles its header parchment. Do **not** slice an
image in client code (no runtime sub-rect extraction, no `draw_region`). The slices live in the pak
under their sprite as rectangles; the code only positions, blits, and tiles whole frames. (Binding
user rule.)

### A derived bake MUST report its cost (binding user rule, 2026-07-28)

Any pass that DERIVES data from sprite art at runtime - a light mask, a shadow band, a normal or depth
map, an atlas built from frames - has to **measure and report what it cost**, per asset and in total, at
`log::info`:

- **input megapixels** (the source area actually scanned or blurred),
- **wall time**,
- **output bytes** (texture and any retained CPU buffer).

Three reasons, and the third is the one that bites:

1. **Caching is then a decision, not a guess.** Whether a bake is worth persisting to disk depends
   entirely on what it costs; without the number the argument is vibes. The light-mask bake measured
   ~60 ms/Mpx release and ~300 ms/Mpx debug, which is what let the caching question be settled by
   arithmetic rather than opinion.
2. **Where the cost lands matters as much as its size.** The same 220 ms is nothing once per process at a
   loading screen and painful on every world entry. The number has to be attributable to a phase.
3. **Bake cost regresses silently.** Nothing fails, nothing warns - a widened blur or a lowered threshold
   just makes loading slower, and it is attributed to "the game got bigger" months later. A logged
   per-asset cost makes the regression visible in the run that caused it.

The existing counter-example is `shadow_caster::build`, which bakes a shadow band per (sheet, frame) from
sprite alpha and memoizes it, reporting nothing. New bakes should not copy that; it predates the rule.

Do NOT make this a debug-only measurement. It is `log::info` in every build, because the interesting
number is the one on a player's machine, not a developer's.
