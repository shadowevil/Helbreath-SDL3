# tooltips: hint tooltip, dwell, tooltip_style

_Entry of the UI kit index (`../ui-kit.md`, sect. 14). Read before showing any hover text, or building an item, spell or status tooltip._

**What it is.** Two layers: the simple hover-hint tooltip near the cursor (`draw_hint_tooltip` + `hover_dwell`),
and `tooltip_style`, the one look (chrome, inks, scales, faces) every cursor-anchored strip shares.

## Use it when / don't

- A plain text hint on a label or control: `hover_dwell` decides WHEN, `draw_hint_tooltip` draws; `draw_hint_marker`
  flags a label that has a hint.
- A rich tooltip (item, spell row, status icon): build the content yourself, but its box is
  `tooltip_style::draw_box` and its inks are `ui_colors::tooltip_*`.
- Don't draw your own dark box with a border (the audit found four tooltip boxes; HB-0560 moved the last two, the
  HUD stamina / hunger read-out and the character sheet's empty-slot label, onto `draw_hint_tooltip`). Don't show a hint on first
  hover: the dwell exists so hints do not strobe as the mouse crosses a page.

## API

- `tooltip_style.h` (HB-0872, user rule 2026-11-04: "Tool tips should follow the UI scaling"): `scope`, the one
  scale every tooltip draws at. `scope tip(target, ctx)` pushes `effective_ui_scale(ctx.graphics.ui_scale)` (the
  dialogs' UI scale) about the cursor and pops it when it ends; `tip.scale()` is its density. Every kit tooltip call
  takes `const scope&` instead of a float (`bind_fonts`, `bind_item_fonts`, `cursor_anchor`, `draw_hint_tooltip`,
  `render_item_tooltip`), so no tooltip can size itself off another factor. The dialog manager opens it for every
  window's `render_cursor_overlay(target, ctx, tip)`; `in_game_screen` opens one around the HUD's tooltips (status
  icons, ability slot, vital and action-bar hints). It is not nestable: one per tooltip pass.
  `scope::front_end_screen(target)` is a 1:1 scope for the front-end settings screen only (no UI scale there).
- `content_box.h`: `draw_hint_tooltip(target, tip, text_font, text, mouse_x, mouse_y, ui_width, ui_height)` (clamped
  inside the view in the scope's logical space; `text_font` a `dialog_font_*` face in game); `cursor_overlay_bounds`; `hint_marker_width(icon_font)`;
  `draw_hint_marker(target, icon_font, label_end_x, y, ink)`.
- `settings_controls.h`: `hover_dwell` (`set_candidate(hint)` each pass, `update(step)`, `ready()`),
  `hint_dwell_seconds` = 0.45. Shared so no surface pauses differently.
- `tooltip_style.h`: `draw_box(target, box, band_height = 0)` (backing, optional header band with a rule, thin
  rounded border at the tooltip radius); `readability_scale`, paddings and caps (`pad_x`, `pad_y`, `section_gap`,
  `max_content_width`, ...); `bind_fonts(ctx, tip, face, name_scale, stat_scale, desc_scale)` and
  `bind_item_fonts`; `scaled_width` / `scaled_height` (shared so measure and draw round alike);
  `template_width` / `draw_template` (a lang.json row read as markup; server content never comes through it);
  `draw_divider(target, x, y, width)`, the rule between two sections (HB-0560: the item, spell and status tooltips).
- `tooltip_style.h` (HB-0772): `cursor_anchor(ctx, tip, width, height, view_height, held_room = 0)` is every
  tooltip's place at the cursor - down-right past the cursor art, flipped up / left only at the view's edges, then
  clamped to the view's pre-image (the item, spell row and status icon tooltips all take it; no plain clamp, no
  "prefer above"). The sectioned tooltip a spell row and a status icon share: fill a `sections{name, stats, desc,
  footer_width, footer_height}` (`stat_line{text, ink}`, an empty text is skipped; `desc` laid out by the owner with
  `section_faces::desc` at `desc_wrap`), size it with `measure_sections(faces, content)` (0 wide = nothing to show), then `draw_sections(target, faces, content, box)` draws the chrome, the name, the stat rows, the divided
  description, and the rule over a footer; it returns the footer's top for the owner's own footer (the study price).
  `section_faces{name, name_scale, stat, stat_scale, desc}` carries the faces from `bind_fonts` and the call's scales.
  Table format (HB-0770, the character sheet Defense breakdown): a `stat_line` with a `value` is a table row, `text`
  the label left and `value` right-aligned in the row's ink; the closing note rides in `desc`, under the divider.
- `inventory_panel.h`: `render_item_tooltip(target, ctx, tip, item, held = false, avoid = nullptr)`, the item tooltip at
  the cursor. `avoid` is a LOGICAL screen rect the box must not cover (a window's footer buttons): it moves above
  it, else beside it (HB-0629, path_choice_dialog).

## Example

A hover hint with dwell (adapted from the settings surfaces):

```cpp
// each pass, while testing what is under the cursor
m_hover.set_candidate(row_hovered ? lang::get(row.hint_id) : std::string_view{});
m_hover.update(step_seconds);

// render, last, so nothing covers it - in render_cursor_overlay(target, ctx, tip), so `tip` is the UI scale
if (m_hover.ready())
{
	draw_hint_tooltip(target, tip, ctx.dialog_font_label, m_hover.candidate(), mouse_x, mouse_y, ui_width, ui_height);
}
```

A rich strip: measure the rows once when the shown thing changes, then per frame
`tooltip_style::draw_box(target, rect{box_x, box_y, layout.width, layout.height}, layout.band_height);` and draw
the rows (`inventory_panel.cpp`).

A sectioned strip (shape of `status_icon_bar.cpp`):

```cpp
namespace ts = tooltip_style;
const ts::section_faces faces{.name = name_font, .name_scale = ts::item_name_scale, .stat = stat_font,
                              .stat_scale = ts::item_stat_scale,
                              .desc = rich_text::faces{body_font, nullptr, nullptr, nullptr, ts::item_desc_scale}};
ts::sections content;
content.name = display_name;
content.stats = {{remaining_str}, {stacks_str}};
content.desc = rich_text::layout(rich_text::parse(markup, {}, rich_text::all_syntax), faces.desc, ts::desc_wrap);
const rect size = ts::measure_sections(faces, content);
if (size.width > 0)
{
	const ts::anchor_point at = ts::cursor_anchor(ctx, tip, size.width, size.height, view_height);
	ts::draw_sections(target, faces, content, rect{at.x, at.y, size.width, size.height});
}
```

Between two sections of a rich strip (HB-0560), the one divider: leave `section_gap` above, then

```cpp
tooltip_style::draw_divider(target, text_x, y, box_w - 2 * tooltip_style::pad_x);
y += tooltip_style::divider_thickness + tooltip_style::section_gap;
```

Its height is `divider_thickness` (count it in the box height when measuring) and its ink is
`ui_colors::tooltip_divider`; never draw the rule with `fill_rect` in a tooltip (`status_icon_bar.cpp`,
`spell_book_dialog.cpp`, `inventory_panel.cpp` use it).

## Properties and variants

The spell tooltip's scales differ from the item's on purpose (calligraphic name has no bold, hierarchy is size);
that is a font/scale property of the call, not a second box. Another tooltip kind adds its metrics beside the
existing ones in `tooltip_style`, and reuses `draw_box`.

## Gotchas

- The whole content box is enlarged by `readability_scale` (1.25) together: text, paddings, gaps, columns. Don't
  scale one metric alone. `cursor_offset` and `held_item_clearance` are deliberately not enlarged.
- Text faces are baked at the density they draw at (`bind_fonts`): bind in two passes so one lookup does not
  evict a reference already handed out (`font_cache.h`).
- Measure the layout once per shown item and cache it while its key holds (`inventory_panel.h`), do not rebuild per
  frame.
- Mouse coordinates are UI-logical.
