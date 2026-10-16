# toggles, sliders and choices: toggle, slider, segmented control, dropdown, tab strip, field box

_Entry of the UI kit index (`../ui-kit.md`, sect. 14). Read before adding a settings row, a checkbox, or any control where the user sets a value or picks one of a few._

**What it is.** The kit's value controls in `ui_controls.h`: each holds its own small state; the owning dialog
positions it and feeds it events. A settings row gets the right one by declaring its `kind` in `settings_catalog`.

## Use it when / don't

- On / off: `toggle` (every checkbox row: Settings, "Don't ask again", "Skip this dialog", mail As GM).
- A number in a range: `slider` (snaps to `min..max` by `step`, percentage or per-step readouts).
- One of a few (about six or fewer) options, all visible: `segmented_control`. The user's spec for strength
  settings (2026-10-07): "a rectangle with internal buttons for 0%, 10%, 25%, 50%, 75%, 100%".
- One of many: `dropdown` (opens a list popup, see [list-popups](list-popups.md)).
- Pages in a window: `tab_strip`.
- Don't build a checkbox from a square plus a tick: the box is one Material Icons glyph (`draw_checkbox`). Don't
  make a second dropdown list: it already uses the kit list popup.

## API (`ui_controls.h`, `content_box.h`)

- `toggle`: `set_value`, `value`, `set_bounds(row)` (the whole row is clickable), `set_box_on_right`, `set_enabled`,
  `render(target, box_font, label_font, label, label_color)`, `handle_event(event, changed)`, `clear_hover`,
  `cancel_press`. Fires on release-inside (the kit rule; press_state inside).
- Checkbox draw: `checkbox_font(fonts, draw_scale)` then `draw_checkbox(target, box_font, x, y, checked,
  checkbox_look)`; `checkbox_size`, `checkbox_label_gap` (every checkbox row shares it so label columns line up).
- `slider`: `set_range`, `set_value`, `set_step_readouts`, `fit_readout`, `natural_width`, `set_bounds`,
  `render(target, kit, label_font)`, `handle_event(event, changed)`, `cancel_press`.
- `segmented_control`: `set_options`, `set_selected`, `measure(label_font)` once, `natural_width`, `set_bounds`,
  `segment_rect`, `render(target, label_font)`, `handle_event(event, changed)`. Selected fill is
  `ui_colors::segment_selected_fill`; 1 px dividers; labels clipped to their own segment.
- `dropdown`: `set_options`, `set_selected`, `set_bounds`, `natural_width`, `set_visible_count`, `set_enabled`,
  `captures_point`, `close`, `render_closed`, `render_popup` (last: it draws unclipped), `handle_event(event,
  changed)`.
- `tab_strip`: `set_tabs`, `set_badge(index, count)`, `layout(left, top, label_font, kit)`, `measure_total_width`
  (size the panel to seat its tabs), `render`, `handle_event` (true when the selection changed).
- `draw_field_box(target, box, hot, fill)`: the flat dark field with a 1 px border (dropdown box and list,
  segmented frame).

## Example

A checkbox row (adapted from `yes_no_dialog.cpp`, measured on layout, drawn per frame):

```cpp
// layout
m_dont_ask.set_bounds(rect{area.x + side_inset, row_y, area.width - 2 * side_inset, checkbox_h});

// render
m_dont_ask.render(target, checkbox_font(ctx.fonts, window_scale(ctx)), ctx.dialog_font_label,
                  lang::get(m_dont_ask_id));

// events
bool changed = false;
if (m_dont_ask.handle_event(incoming, changed))
{
	return true;
}

// a modal opened over us
m_dont_ask.cancel_press();
```

In Settings you do not construct these by hand: add a `settings_catalog` row with `kind::segmented` and an options
list, and both Settings surfaces build, lay out and draw it (`settings_controls.cpp`).

## Properties and variants

The toggle's differences are properties: `set_box_on_right`, `set_enabled`, label colour. The slider's readout is a
property (percentage vs step readouts). A new value control follows the same shape (state + bounds + render +
handle_event + `cancel_press`) and the release-inside rule if it runs an action.

## Gotchas

- **Selectors pick on the press**, actions on the release: a tab, a segmented choice, a list row and opening a
  dropdown act on the press; a toggle flips on the release inside (index, "The kit's one activation rule").
- `render_popup` must be the last draw in the owner so the open list sits over everything. Keep only one dropdown
  open: check `captures_point`.
- A slider's held thumb and a toggle's armed press need `cancel_press()` when a modal opens; the dropdown has no
  held state (`close()` shuts its list).
- Measure once: `segmented_control::measure`, `slider::fit_readout`, `tab_strip::layout`.
- Labels come from lang.json; the control never owns a string.
