# window-resolution UI layout (section 15)

_Split out of `.claude/docs/coding_standards.md` to keep lookups cheap. Section numbers are UNCHANGED, so an existing citation like "coding_standards.md sect. 14" still resolves - here. Index + quick reference: `.claude/docs/coding_standards.md`._

## 15. Window-resolution UI layout

The in-game UI is laid out against the WINDOW, not the fixed 640x480 view. The renderer exposes
`ui_width()`: the UI logical view is always `m_logical_height` (480) tall and `ui_width()` wide - either
the screen-aspect width (it FILLS the window, anchored to its edges) or the classic 640 (a centred 4:3
band). A screen chooses via `screen::fills_ui()` - the in-game screen returns true; menus, the
front-end, and loading keep the default false - and the screen manager applies it each frame through
`renderer::set_ui_fill`. Borderless-letterbox always stays 640, so letterbox and widescreen give
identical real estate (no PVP edge), matching the world's stretch-vs-letterbox choice.

### Position against ui_width(), never a hardcoded 640

Screen-anchored UI derives its HORIZONTAL placement from `target.ui_width()` - a centre is
`ui_width() / 2`, a right/corner anchor is `ui_width() - margin`. The vertical stays 480 (the UI is
always full-height). A literal `640` / `view_width` used as an anchor is a defect: it lands
left-of-centre once the window fills. At 4:3 `ui_width() == 640`, so the new paths are mathematically
identical to the old - **4:3 is the regression baseline** whenever you touch a UI coordinate.

### Full-window overlays draw in OUTPUT space

Anything that must cover or track the WHOLE window - screen fades, the modal / page dim veils, the mouse
cursor, the front-end cover backdrops, a corner version stamp - draws in output space via
`begin_overlay()` / `end_overlay()` (for a sprite/text pass) or `fill_output()` (a solid fill). NEVER
use `fill_rect({0, 0, 640, 480})` for a full-screen overlay: it only covers the centred 4:3 region and
the scene leaks through at the widescreen sides. (This was the most repeated widescreen regression.)

### World-anchored UI overlays scale x by ui_width / 640

A UI-layer overlay placed over a world entity - a nameplate, a floating damage number - computes its
screen x from the camera (`to_screen_x(world) / zoom`, a 640-logical x) but is drawn in the UI present,
which now fills the window. Scale that x by `ui_width() / native_width` (`in_game_screen::overlay_scale()`) so it stays over the entity;
otherwise it drifts left in widescreen. The vertical (480) needs no adjustment. (Entity SPRITES are not
affected - they draw inside the world layer, which fills the output on its own.)

### Scale sliders are literal multipliers; 100% = native

The action-bar / interface / cursor scales are runtime multipliers where 100% applies NO scaling (the
art at its native baked size), 50% is half, 200% double. To change a DEFAULT size, re-bake the art at
the new size (the resize-on-asset rule, section 14) - never hide a base factor behind the slider.

### Front-end backdrops

Front-end backgrounds are 16:9 art drawn as a centre-cropped "cover" fit (`sprite::draw_screen_cover`):
one image fills the window (whole at 16:9, central 4:3 region at 4:3). Overlays locked to the scene
(lantern glows, ground fog, dust) map source-image pixels to output through `cover_fit` (`cover_fit.h`),
so they track the image as the visible crop changes with resolution.

---
