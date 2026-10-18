# badges and chips: chip, toggle_chip, unread badge, presence dot

_Entry of the UI kit index (`../ui-kit.md`, sect. 14). Read before drawing a small labelled marker, a channel tag, an unread count or an online dot (HB-0560)._

**What it is.** The kit's small markers in `ui_badges.h`: the chip (a boxed word in a channel colour, static or a
clickable on/off toggle), the red unread-count badge and the online / offline presence dot. Every shape is a kit
radius and every colour comes from `ui_colors.h`.

## Use it when / don't

- A word that must not read as the first word of a message (a channel label): `draw_chip` with `chip_look::outline`.
- A clickable on / off chip (channel filters): `toggle_chip`.
- A count of unread things on a tab or row: `draw_unread_badge` (nothing draws for 0 or less; above
  `badge_max_shown` 99 it reads "99+").
- Online state in a friends row: `draw_presence_dot` (filled green disc online, hollow stone ring offline).
- Don't hand-roll a boxed label or a red count (the audit found copies). A big prominent button is a
  `kit_button` ([buttons](buttons.md)), a floating "back to newest" is a `return_pill`
  ([chat-pieces](chat-pieces.md)).

## API (`ui_badges.h`)

- Chip: `measure_chip(face, word, metrics)` -> width; `draw_chip(target, face, box, word, ink, chip_look, hovered,
  metrics)`; `chip_look::outline | on | off`; `chip_metrics`, `default_chip_metrics`, `scaled_chip_metrics(factor)`,
  `fitted_chip_metrics(height)` (a chip sized to fill a band keeps the kit's proportions).
- `toggle_chip`: `set_label`, `set_ink`, `set_metrics`, `set_on` / `on`, `measure(face)` once, `width`,
  `set_origin(x, y)`, `bounds`, `render(target, face)`, `handle_event(event, changed)`, `cancel_press`.
- Badge: `measure_unread_badge(face, count | text)` -> `badge_size`; `unread_badge_text(count)` (build once if you
  draw every frame); `draw_unread_badge(target, face, count | text, x, y)` returns the size so the caller can place
  what follows.
- `draw_presence_dot(target, center_x, center_y, online)`; `presence_dot_size` 7.
- The tab strip shows unread badges itself: `tab_strip::set_badge` ([toggles-sliders-and-choices](toggles-sliders-and-choices.md)).

## Example

A filter row of toggle chips (adapted from the chat dialog's filter chips, `chat_dialog.cpp` `m_chips`):

```cpp
// on open or on a face change: measure once
m_whisper_chip.set_label(lang::localized("chat.channel.whisper"));
m_whisper_chip.set_ink(ui_colors::chat_whisper);
m_whisper_chip.measure(chip_face);
m_whisper_chip.set_origin(row.x, row.y);

// render / events
m_whisper_chip.render(target, chip_face);

bool changed = false;
if (m_whisper_chip.handle_event(incoming, changed) && changed)
{
	apply_filter(m_whisper_chip.on());
}
```

An unread badge after a tab label:
`const badge_size drawn = draw_unread_badge(target, small_face, m_unread_text, label_end_x + gap, y);`

## Properties and variants

Chips differ by `chip_look`, ink and `chip_metrics`; do not make a "big chip" class: pass `fitted_chip_metrics`.
The badge's shape is the `ui_corner_radius_round` shape.

## Gotchas

- A chip's border is a 1 px ring in output px (`chip_border` = `kit_border_px`); `chip_pad_x`, `chip_height` come
  from the metrics, not literals.
- `toggle_chip` flips on the RELEASE inside a press that began inside (index, activation rule); it needs
  `cancel_press()` when a modal opens.
- Measure the chip and badge text once; `measure` before `set_origin`.
