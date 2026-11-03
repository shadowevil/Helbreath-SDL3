# toggles, sliders and choices: toggle, slider, segmented control, dropdown, tab strip, field box, settings row painter

_Entry of the UI kit index (`../ui-kit.md`, sect. 14). Read before adding a settings row, a checkbox, or any control where the user sets a value or picks one of a few._

**What it is.** The kit's value controls in `ui_controls.h`: each holds its own small state; the owning dialog
positions it and feeds it events. A settings row gets the right one by declaring its `kind` in `settings_catalog`.

## Use it when / don't

- On / off: `toggle` (every checkbox row: Settings, "Don't ask again", "Skip this dialog", mail As GM).
- A number in a range: `slider` (snaps to `min..max` by `step`, percentage, per-step or formatted readouts). A
  time of day: the same `slider` in the sky look (`slider_look::sky`, HB-0737), never a second track control.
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
  `render(target, scrollbar_sheet, label_font)` (the slider draws its rail and knob from the scrollbar sheet), `handle_event(event, changed)`, `cancel_press`.
  - `set_look(slider_look)` / `look()`: `rail` (default) or `sky`, a sun and moon over a midnight - noon - midnight
    well. The sky look is drawn procedurally from kit colours, so it needs no art.
  - `set_readout_format(readout_format)`: `std::string (*)(float value)`, for example HH:MM. Step readouts win when
    both are set. `readout_text()` is cached per step, so nothing formats per frame.
  - `set_enabled(bool)` / `enabled()`: disabling also cancels a press.
  - `set_key_step(int steps)`: Left/Right move this many steps while the pointer is over the track. 0, the default,
    turns keys off.
  - `measured()`: true once `fit_readout` has run.
  - `set_readout_decimals(int places)` (HB-0823): the plain value at `places` decimals ("0.05", "232") instead of the
    percentage, for a slider over a raw range; a formatter or step read-outs win over it, and `fit_readout` measures it.
  - `dragging()`: a thumb drag is held, so an owner can report `page_is_capturing` or defer work to the release.
- Bridge reports (`agent_widget_controls.h`, `DEF_CLAUDE_TESTING`, HB-0823, lifted from `settings_dialog`):
  `report_toggle`, `report_dropdown`, `report_slider`, `report_segmented` add a control's widget with its value as
  read, clipped to the viewport. Report a kit value control through these, never by hand.
  - In Settings, `kind::sky_time` builds a sky-look slider over `0..1439/1440` by `1/1440` (minute snaps). A row whose
    control is a kit button is declared with `kind::action` and `entry::action_label`.
- `segmented_control`: `set_options`, `set_selected`, `measure(label_font)` once, `natural_width`, `set_bounds`,
  `segment_rect`, `render(target, label_font)`, `handle_event(event, changed)`. Selected fill is
  `ui_colors::segment_selected_fill`; 1 px dividers; labels clipped to their own segment. Widths: `set_widths`
  `segment_widths::by_label` (default, shares follow the labels) or `selected_wide` (the picked segment takes 3 parts
  to the others' 2 and slides wide on a pick; call `update(step_seconds)` each frame). Used by the Statistics switch.
- `dropdown`: `set_options`, `set_selected`, `set_bounds`, `natural_width`, `set_visible_count`, `set_enabled`,
  `captures_point`, `close`, `render_closed(target, label_font)`, `render_popup(target, label_font)` (last: it draws unclipped; neither takes a sprite), `handle_event(event,
  changed)`.
- `tab_strip`: `set_tabs`, `set_badge(index, count)`, `set_pulse(index, amount)` (label-ink glow, 0..1), `layout(left, top, available_width, label_font, tab_sheet)`, `measure_total_width`
  (size the panel to seat its tabs), `render(target, tab_sheet, steppers, label_font)`, `handle_event` (true when consumed), `cancel_press`.
  `render` also takes the steppers sheet (the overflow arrows). Fitting: tabs are snug (`tab_label_pad` 5 px a
  side; the baked caps carry the rounded ends). `layout` gets the width the strip may use (the dialog passes its panel
  width less the two corner insets). If every tab fits nothing else happens. If not, a left and a right arrow (the
  kit `kit_stepper` arrows, tab-height squares) take the strip's ends and the tabs between them show only WHOLE
  tabs, from `m_first` on; never a partial tab, never truncated labels. An arrow click or one wheel notch over the row
  (`handle_event`, routed by the dialog's press / release / wheel) slides by one tab; an arrow is hidden (empty
  rect, not greyed) at its end. `set_selected` scrolls an out-of-view tab into view at the next layout. Unread
  badges of hidden tabs sum into a kit unread badge on the arrow on their side. `rect_at` is empty and `visible_at`
  false for a hidden tab; `previous_arrow_rect` / `next_arrow_rect` feed the bridge (`tab<N>` reported `visible:
  false`, plus `tab_previous` / `tab_next` buttons). Bridge-only (`DEF_CLAUDE_TESTING`): `tab_strip::force_width_cap`,
  command `set_tab_width_cap {width?}`, caps every strip so overflow shows with today's dialogs.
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

## The settings row painter (`settings_controls.h`)

(The Debug grass look menu, `grass_look_dialog` (HB-0823), draws its rows through the same painter, with its own
`settings_row_view` per row.)

Both Settings surfaces (the in-game window `settings_dialog` and the front-end page `settings_screen`) draw their rows
through ONE `settings_row_painter` (HB-0619): the heading walk, each row's label, hint marker and control, the
controls' layout, the hint's hover area and the scroll height. A surface keeps only its own extras (the front-end
Preview buttons, the in-game Sound volume rows and System read-outs page) and its metrics.

- `settings_row_style{sections, row_h, control_h, row_pad, heading_ink, shadowed_labels}`: the surface's fixed
  metrics and ink, passed to the painter's constructor. `window_row_style` (HB-0823) is the in-game Settings window's
  one style; any other window drawing settings rows passes it, never a copy of its numbers.
- `settings_row_fonts{label, icon, segment, box}`: the faces, built per frame (a window's checkbox face follows its
  scale).
- `settings_row_view{label, section, hint, tog, drop, sld, seg, mute, info}`: one row in the painter's shape; each
  surface maps its own row type to it (`view_of`).
- `walk(top_y)` and `height(walk)`: the one walk layout, render and the scroll extent all run, so they agree.
- `layout_row(index, row, fonts, area, at, control_w)` seats the control(s); `hint_area(index, row, fonts, area, at)`
  is the label plus marker (empty without a hint); `draw_row(target, scrollbar_sheet, index, row, fonts, area, at, info_value =
  {})` draws the heading the row opens, then its label, control and marker (a row with no control and no `info`
  draws only its heading; `info_value` is a read-out's value, right-aligned).
- `bind_rows(identity, count)` / `reset_labels(count)` and `label_width(index, label, face)`: label widths are
  measured once per face bake (`face_stamp`, `ui_text_memo.h`) and re-measured when the text changes.

```cpp
// layout (settings_dialog::layout_rows)
m_rows.bind_rows(&rows, rows.size());
section_band_walk walk = m_rows.walk(m_rows_top);
for (std::size_t index = 0; index < rows.size(); ++index)
{
	const section_band_walk::placement at = walk.next(rows[index].def->section);
	m_rows.layout_row(index, view_of(rows[index]), fonts, m_page_area, at, m_control_w);
}
// render: the same walk, then m_rows.draw_row(...) per row and m_rows.hint_area(...) for the hover hint
```

A new Settings row needs no painter change: declare it in `settings_catalog`. A new row LOOK is a property on the
style or the view, never a second painter.

A row's control may instead be a kit button (HB-0633): set `button` (a `kit_button` the surface owns), `button_label` (its live text) and `button_sheet` (the buttons sheet). `layout_row` seats it right-aligned at its own frame size, vertically centred in the row; `draw_row` draws the label, then the button in the segment face. The surface feeds the button its events and acts on activation, as any kit button. Used by the Settings Hotkeys page (`settings_hotkeys_page`), one per bound action in the XL frame.

## Sentence choice row (`settings_controls.h`, HB-0772)

**Use it when** a choice reads as part of a sentence and its consequence must stay visible: "Show my level to
[People I've added]", with a line under it saying what the current choice means (privacy, and the same shape for
party or guild visibility, trade or duel requests, notifications). **Use `settings_row_painter` instead** for a
settings list: a label, a control in the right-hand column and an optional hint behind a hover marker. The two are
separate pieces; never bend one into the other.

- `sentence_choice_row::set_text(lead, options, explanations, trail = {})`: resolved text - the lead, one option label
  per choice, one explanation per choice (rich-text markup allowed) and an optional trailing text after the choice.
- `layout(y, width, lead_face, explain_faces, metrics)`: unscrolled, from content offset `y`; returns the y below the
  explanation. The sentence stays on one line when lead + choice (+ trail) fit `width`, else the choice and its trail
  drop under the lead. Re-run only when the width moved or `choice_moved()`.
- `place(left, top, width, lead_face, metrics)`: seats the choice's box at the scrolled top (every layout pass, like
  any control in a scroll view).
- `layout`, `place` and `draw` take the SAME `sentence_choice_metrics`; keep one `static constexpr` per owner.
- `draw(target, lead_face, explain_faces, left, top, width, metrics)`: the lead and trail in the panel ink, shadowed, the
  closed choice, the explanation in `ui_colors::choice_explanation`. The owner draws `choice().render_popup` last and
  feeds `choice().handle_event` (one list open at a time is the owner's rule across its rows).
- `sentence_choice_metrics{choice_gap = 6, choice_height = 18, line_gap = 3}`; `choice()`, `lead()` for the agent
  report.

User: the Social pane's privacy rows (`chat_social_pane`), whose look and bridge widgets (`social.privacy.level`,
`social.privacy.map`, their `.optionN` items) it kept.

## Properties and variants

The toggle's differences are properties: `set_box_on_right`, `set_enabled`, label colour. The slider's readout is a
property (percentage, step readouts or a formatter), and so is its look (`rail` / `sky`). Both Settings surfaces route
row events through one `handle_bound_event` (`settings_controls.h`). A new value control follows the same shape (state + bounds + render +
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
