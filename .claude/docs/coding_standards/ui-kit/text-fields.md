# text fields: text_box, text_area, message_input, pane_input, editable_text

_Entry of the UI kit index (`../ui-kit.md`, sect. 14). Read before adding any place the player types._

**What it is.** The kit's editable text: the single-line `text_box`, the multi-line `text_area`, the
`message_input` (a text_box with a placeholder and an icon send button), `pane_input` (a pane's input band with the
shared focus rules), and `editable_text`, the small interface the emoji picker edits.

## Use it when / don't

- One line (names, passwords, search, a number): `text_box`, grouped on a screen by `text_box_group` (only ONE box
  active; Tab / Shift+Tab cycle).
- Several lines (a letter body): `text_area` (word wrap, live formatting, emoji, caret and selection, counter).
- A field with a send button and a placeholder: `message_input`. A pane's input at its foot (chat, mail reply):
  `pane_input`, which gives the focus rules for free.
- Don't write a text area from `text_box` pieces (the audit found one that re-implemented half of it) and don't
  write your own caret, selection or clipboard code.
- Don't use any of them to display text: that is [rich-text](rich-text.md).

## API

- `text_box.h`: `text_box(bounds, font, masked, max_length)`; `handle_event`, `update(step)`, `render`,
  `set_active`, `get_value` / `set_value` / `clear`, `set_bounds`, `set_font`, `set_alphanumeric_only`,
  `set_digits_only`, `set_chromeless(on, ink)` (text over a transparent overlay), `set_boxed_ink`,
  `set_emoji_face(face)` (pass each frame), `set_syntax(rich_text::allowed_syntax)` (live formatting; off by
  default), `set_visible_limit`, `caret_x()`, `cancel_press`.
  `number_value(low, high)` reads a digits-only field as a number clamped to `[low, high]` while it accumulates (an
  empty field reads as `low`); `text_box::digit_capacity(max_value)` is the `max_length` a field needs to hold
  `max_value`. The one parser for every count field (never `std::stoi` on `get_value()`); the ready-made count field
  is `count_stepper` ([buttons](buttons.md#count_stepper-a-number-field-between---studs-hb-0672)). `trimmed(text)` strips the ends. The server enforces
  the same filters: these keep invalid input from being sent.
- `ui_text_area.h`: `text_area(face, max_bytes)`; options set where it is made (`set_emoji_face`, `set_syntax`,
  `set_visible_limit`, `set_line_break_limit`, `set_placeholder`, `set_counter(face, template)`); `set_bounds(whole)`,
  `set_value`, `set_active`, `update`, `render(target, scrollbar_sheet, placeholder_face)`, `render_overlay(...)` last,
  `handle_event`, `close_picker`, `cancel_press`.
- `ui_message_input.h`: `message_input(font, max_length)`; `set_placeholder` (from lang.json, never the kit),
  `set_send_icon(codepoint)`, `set_bounds(whole)`, `field()`, `take_value()`, `render(target, placeholder_face,
  icon_face)`, `handle_event(event, audio, submitted)`. `pane_input`: `open(font, max_length, on_submit)`,
  `place(footer)`, `focus` / `blur`, `blur_unless_on`, `handle_event(event, live, audio)`, `update(step, shown)`;
  `field_height`, `band_pad`, `band_height`.
- `ui_editable_text.h`: `editable_text` (`get_value`, `get_caret` as a BYTE index, `replace_range`).

## Field labels (HB-0772)

Every field's name - beside or above a text box, dropdown, stepper or slider - is one kit draw (`text_box.h`), never
a hand-placed `draw_text`:

- `draw_field_label(target, face, text, field, label_x, style = {})`: beside the field, at `label_x`, centred on the
  field's height (character select's password rows, character create's Name, mail's To / Subject, the tile and shadow
  editors' rows).
- `draw_field_label_above(target, face, text, field, style = {})`: above it, at its left edge, its line ending
  `field_label_gap` (2) over the field's top (login, account create, the tile editor's list labels).
  `field_label_above_y(face, field)` is that line's y, for a run that shares it (account create's password rule hint).
- `field_label_style{ink = ui_colors::gold_label, shadowed = false}`: the gold field-label ink by default; `shadowed`
  where the surface's text carries the kit shadow (the front-end forms, mail). A form whose other rows use another
  ink keeps it as a property (character create passes its hint ink so Name matches its stat rows).
- The label text is a lang.json string from the owner; the face is the surface's own (`font_general` on the front
  end, `dialog_font_regular` / `_label` in windows).

## Example

A pane's input band (shape of the chat panes):

```cpp
// when the owning dialog opens (the field needs a face)
m_input.open(ctx.dialog_font_regular, max_message_bytes, [this]() { submit_message(); });
m_input.input()->set_placeholder(lang::localized("chat.input.placeholder"));

// layout
m_input.place(m_panes.footer_rect(pane_side::right));

// events: true = consumed; a submit has already called the owner
if (m_input.handle_event(incoming, pane_is_live, ctx.audio))
{
	return true;
}

// per frame
m_input.update(step_seconds, pane_is_shown);
```

A one-line login field: `text_box name_box(rect{...}, ctx.font_regular);` with `set_alphanumeric_only(true)`,
owned by the screen and registered in a `text_box_group`.

## Properties and variants

Look is a property (`set_chromeless`, `set_boxed_ink`), markup is a property (`set_syntax`), emoji is a property
(`set_emoji_face`), caps are properties. A new input kind implements `editable_text` so the emoji picker works on
it, and reuses `text_box`'s colours (`ui_colors::text_field_*`).

## Gotchas

- Values are raw markup in printable ASCII (plus `\n` in the area); `max_length` counts sent bytes, and
  `set_visible_limit` counts visible characters on top.
- The caret is a byte index; emoji tokens edit as one unit.
- A focused field takes every key (so world hotkeys never fire mid-word); a press elsewhere blurs it.
- Drag-selects need `cancel_press()` when a modal opens (`message_input` and `pane_input` forward it).
- Placeholders and counter templates are lang.json strings supplied by the dialog.

## Focus released by a press outside (HB-0672)

A focused field takes every key, so something must hand the keys back when the player clicks elsewhere.
`dialog::on_press_outside()` (virtual, default no-op) is called on a window when a left press landed outside it (the
world, the HUD, another window); the window overrides it to drop its text focus
(`void on_press_outside() override { m_count.release_focus(); }`, the cooking window). The in-game screen calls
`dialog_manager::release_focus_outside(event, ctx)` on every input event ahead of routing, which offers a left
press to every window it missed (`dialog::hit` on the cursor's local point). A press INSIDE the window is the
window's own business: it releases or keeps focus in its event handler (cooking: a click off the amount box). The
chat window keeps its own rule (`chat_dialog::blur_on_outside_press`, which also spares its open lists). A window
holding a text field and no override leaves the field focused until a key or click inside releases it.

## Edit core and placeholder (HB-0620)

`edit_core` (`ui_edit_core.h`) holds the value, caret, anchor, selection range, caret blink, the OS word stops,
the byte / visible caps, the input filter (`input_filter`: line breaks, alphanumeric-only, digits-only) and every edit:
`insert` (filtered, cut at the cap), `replace_range`, `erase_selection`, `erase_range`, `erase_word`. `text_box` and
`text_area` both own one and edit only through it; each supplies its own `fits` rule (the area adds its break cap).
One-off, by design: what an edit UNIT is (an emoji or a live-format marker) and the area's multi-line view (rows,
vertical caret moves, scroll) stay in each field, since only the area wraps and the two lay text out differently. `field_placeholder` is the one placeholder draw, clipped to
the field: `text_box::set_placeholder(text, placeholder_shows::while_empty | while_empty_unfocused, face, ink)`;
`set_placeholder_look(shadowed, left_inset)` adds the kit text shadow and a custom x inset (the shop search). `message_input` forwards to it. Never hand-draw a hint over a field.
