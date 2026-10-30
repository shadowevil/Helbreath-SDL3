# list popups: list_popup, emoji picker, command palette

_Entry of the UI kit index (`../ui-kit.md`, sect. 14). Read before writing any popup LIST that hangs from a field (completions, a picker, a dropdown's open list)._

**What it is.** The panel a list hangs from a field in, with its selection wash and always-visible scrollbar
(`ui_list_popup.h`), plus `list_popup_rows` which owns selection, scroll, wheel, press-to-row and Up / Down. The
emoji picker and the command palette are built on it; the settings dropdown's open list uses it too.

## Use it when / don't

- A list opening under (or over) an input or a value box: use the list popup. The caller says which way it opens:
  the top-left chat overlay's input drops DOWN, the chat dialog's drops UP so the list stays inside its window.
- Typing `:` in a kit text field already opens the emoji picker (`text_box`, `text_area`); a `/` line opens the
  command palette. Reuse them; don't write a third list.
- Don't write a list popup by hand (the audit found three) and don't draw its scrollbar yourself:
  `draw_list_popup_scrollbar` takes any unit.
- A list that lives INSIDE a window (rows with hover and selection) is `row_list`
  ([layout-pieces](layout-pieces.md)), not a popup.

## API (`ui_list_popup.h`, `ui_emoji_picker.h`, `ui_command_palette.h`)

- Geometry: `list_popup_anchor{x, width, edge_y, direction, room}`; `list_popup_metrics` (stock values are the
  chat overlay's) and `scaled_list_popup_metrics(base, factor)`; `list_popup_fit`, `list_popup_fits`,
  `list_popup_panel_rect(anchor, metrics, content_height, offset)`.
- Draw: `draw_list_popup_panel(target, panel, direction, fill)` (square where it meets the field, rounded on the far
  side; the dropdown passes its opaque fill), `draw_list_popup_selection`, `list_popup_track`,
  `draw_list_popup_scrollbar(target, metrics, track, visible, total, offset)`.
- `list_popup_rows`: `set_uniform(count, row_height)` or `set_spans(spans)` (unpickable header / status spans are
  stepped over), `select`, `scroll_to` / `scroll_by`, `set_view_height`, `handle_key`, `wheel`, `place(panel,
  content)` / `unplace`, `contains`, `row_at`, `row_y`, `row_in_view`.
- `emoji_picker`: `update(field)` after every edit, `handle_key(key, field, inserted)`, `press(x, y, field,
  inserted)`, `wheel`, `render(target, faces, anchor, metrics)`, `close(reason)`. It edits any `editable_text`.
- `command_palette`: `stale(stamp, typed)` / `rebuild(...)` (measured once per change of the typed line),
  `handle_key`, `row_at`, `picked_line`, `hover`, `wheel`, `render(...)`, `hide`, `ghost` (the grey completion Tab
  takes), `live_error`.

## Example

A list popup for a custom completion source (shape from the emoji picker; names illustrative):

```cpp
// when the entries change: measure once
m_rows.set_uniform(static_cast<int>(m_entries.size()), metrics.row_height);
m_rows.set_view_height(shown_rows * metrics.row_height);

// render
const rect panel = list_popup_panel_rect(anchor, metrics, m_rows.view_height(), 0);
draw_list_popup_panel(target, panel, anchor.direction);
const rect content{panel.x, panel.y + metrics.pad_y, panel.width, m_rows.view_height()};
m_rows.place(panel, content);
for (int row = 0; row < m_rows.count(); ++row)
{
	if (!m_rows.row_in_view(row))
	{
		continue;
	}
	if (row == m_rows.selected())
	{
		draw_list_popup_selection(target, metrics, panel, m_rows.row_y(row), metrics.row_height);
	}
	draw_entry(target, row, m_rows.row_y(row));
}
```

## Properties and variants

Direction (`down` / `up`), metrics (a surface at another density passes `scaled_list_popup_metrics`), fill and
row model (uniform vs spans) are the properties. Another kind of popup content is a new CONSUMER of
`list_popup_rows`, not a new panel.

## Gotchas

- Rows keep their own height or share one; scroll is in px from the content top, and the dropdown scrolls in whole
  rows.
- Draw popups last (unclipped, over everything) and treat a press inside the panel as the panel's, whatever it
  lands on (`contains`).
- The scrollbar always shows; its parts floor to whole device pixels in the overlay.
- Up / Down step over unpickable rows; the owner draws the rows.

## Divider and no-match notice (HB-0620)

`draw_list_popup_divider` draws the rule for an unpickable span row (`divider_height`, `divider_inset` metrics).
`layout_list_popup_notice` + `draw_list_popup_notice` draw the "no match" line where the list would be (palette,
emoji). The emoji picker on a bare `:` lists the last used emoji then the top 10 by use, a divider, then all;
use counts live in `data/favorite_emoji.json` (`client_logistics`), never client.json.

`list_popup_rows::first_row_in_view()` gives the first row that shows, so a row draw starts there and stops at the first row past the view (the emoji picker).
