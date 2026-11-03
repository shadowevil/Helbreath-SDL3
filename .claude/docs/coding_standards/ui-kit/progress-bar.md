# progress bar: measure_progress_bar and draw_progress_bar

_Entry of the UI kit index (`../ui-kit.md`, sect. 14). Read before drawing any bar that shows a fraction (mastery, XP, a cooldown strip)._

**What it is.** A rounded bar (radius half its height) drawn from primitives: a dark track with a 1 px rim, a fill
shaded top to bottom under a faint highlight, an optional right-aligned `NN%` readout and, on the thick size only,
a pale sub-progress line along the bottom inside the track.

## Use it when / don't

- Any horizontal fraction bar. Pick the colours with a `progress_bar_palette`; `mastery_bar_palette` takes the
  `ui_colors::mastery_bar_*` shades, another bar passes its own palette (add its shades to `ui_colors.h`).
- Don't draw a track plus a `fill_rect` by hand, and don't add bar art: it is all primitives.
- Not for a circular countdown: that is `fill_pie_sweep` ([shapes-and-borders](shapes-and-borders.md)).

## API (`ui_layout.h`)

- `progress_bar_size::thin | normal | thick` = `thin_bar_height` 2 / `normal_bar_height` 3 / `thick_bar_height` 5
  logical px (the 3 / 6 / 11 px mockup at the 1440p / UI 150% target, about 0.45 logical per mockup px, floored at
  2); `progress_bar_height(size)`.
- `measure_progress_bar(row, size, readout_font = nullptr)` -> `progress_bar_layout{size, track, readout,
  readout_right, readout_y}`: vertically centred in `row`; with a readout font the readout column takes the right
  end (its widest text, `widest_readout` "100%", sets the column) and the track the rest.
- `draw_progress_bar(target, layout, fraction, palette, readout_font, sub_fraction, centre_label)`: `fraction` and
  `sub_fraction` are 0..1; a negative `sub_fraction` draws no sub line (thick bars only).
- `labelled_progress_bar_height(label_font)` (HB-0672): that bar's height alone, for a window or footer sized
  before its width is known (cooking footer, profession rows).
- `measure_labelled_progress_bar(row, label_font)` (HB-0649): a bar as tall as the font line plus
  `labelled_bar_pad` and the rim each side (`progress_bar_size::labelled`), for a label drawn INSIDE it.
  `draw_progress_bar(..., sub_fraction, centre_label)` with a non-empty `centre_label` draws it centred both ways,
  shadowed (`ui_colors::text_shadow`) in the palette's readout ink, so it reads over fill and empty track alike
  (`profession_page.cpp`).
- `progress_bar_palette{track, rim, fill_top, fill_bottom, highlight, sub_progress, readout}`.
- A bar with no room inside its rim (`thin`, 2 px) draws no rim, so its fill shows; `normal` and up keep the rim.

## Example

Measure once per width through a `meter_row`, moved onto the row each frame (from `skills_dialog.cpp`):

```cpp
// layout: every row shares x and width, so one bar measure serves them all
if (m_row_meter.stale(row.width))
{
	m_row_meter.set(row.width, measure_progress_bar(rect{text_x, 0, row.width - row_pad_x - text_x, m_row_height},
	                                                progress_bar_size::normal, &ctx.dialog_font_label));
}

// render: the cached layout moved onto this row (this row also re-seats the track under its name)
progress_bar_layout bar = m_row_meter.on_row(row);
bar.track.y = name_y + m_name_line + row_line_gap + (m_label_line - bar.track.height) / 2;
draw_progress_bar(target, bar, text.fraction, mastery_bar_palette, &ctx.dialog_font_label);
```

## Properties and variants

Size and palette are the properties; the readout is optional (pass no font), the sub line is thick-only. A new
bar look (segments, vertical) is a new mode of this piece, with its own draw path, not a sibling function.

## Gotchas

- Heights are LOGICAL px; the minimum is 2 so a thin bar still shows its fill.
- The layout is measured once; never call `measure_progress_bar` per row per frame.
- A readout uses a font; pass the dialog-density label face (`ctx.dialog_font_label`).

## Craft progress (HB-0836)

A timed craft's bar (cooking, brewing) is `craft_progress` (`ui_layout.h`): `draw(target, bar, label_font, running,
crafts_left, elapsed_seconds, total_seconds, left_key)` clamps elapsed / total, rebuilds the "n left" label from the
lang template `left_key` only when the count changes, and draws it in `craft_bar_palette` (the mastery colours under a
neutral name) with no sub line (`no_sub_progress`). The owner measures the bar once, as above. Users: the cooking and
alchemy windows. `running` false draws the bar empty and unlabelled.

## Meter row (HB-0772)

A list whose every row holds the same bar (a name over or beside a mastery bar) measures it once: `meter_row` holds
the bar laid out against the shared row width with the row at (0, 0). `stale(row_width)` says the rows' width moved;
`set(row_width, layout)` stores a fresh `measure_progress_bar` / `measure_labelled_progress_bar` result; `on_row(row)`
returns it moved onto a row (track and readout alike) for `draw_progress_bar`. Users: the Skills masteries, the
Professions rows. Never copy a layout and shift its fields by hand.
