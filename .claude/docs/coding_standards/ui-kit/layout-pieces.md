# layout pieces: section headings, row_list, two_pane, item well, item row, pane box, footer rule, world label

_Entry of the UI kit index (`../ui-kit.md`, sect. 14). Read before building a list of rows, a split view, a headed settings-style stack, or an item slot (HB-0459, HB-0618)._

**What it is.** Dialogs build on these in `ui_layout.h` instead of re-deriving row math, washes or bordered
columns.

## Use it when / don't

- **Section headings**: a row stack grouped under headings (both Settings surfaces). `draw_section_header` draws the
  heading in `ui_colors::section_heading` (pale parchment over gold rows) with a 1 px `section_rule` under it;
  `section_metrics` gives the band, gap above, rule gap and row indent; `section_band_walk` places the rows and
  says where a heading opens, so measure, position and draw agree to the pixel.
- **Titled section box**: `draw_titled_section` boxes a category (a `draw_pane_box` with a header band and the bold
  title), so the title owns the rows inside (character sheet Professions). The owner measures `box` / `band` once in
  layout and draws the content.
- **Selectable rows**: `row_list`, items of one height (`set_item_height(h, gap_above)`) with optional group
  headings (`add_header`, drawn with the section-heading style), laid into a scroll viewport. It owns `item_rect` /
  `item_visible` / `item_at`, hover (`track_hover`), a selected item, optional Up/Down/Home/End keys
  (`handle_key`) and `draw_washes` (`draw_row_wash` with `ui_colors::row_hover` / `row_selected`). The owner draws
  item content. Users: the spell book (book + dev pages; the armed spell is keyed by spell, so it passes its own
  state to `draw_row_wash`) and the shop's Buy / Sell cards (geometry + hover; a card's hover is its border, not a
  wash).
- **Two panes**: `two_pane`, one rect split by `two_pane_style` (`split_percent`, `gutter`, `viewport_inset`) into
  two bordered boxes (`ui_colors::pane_fill` / `pane_border`), each optionally owning a `scroll_view`
  (`set_scrollable`, `begin` / `end`, `handle_event`, `update`). The character sheet's two stat columns use it.
- **Item well**: `draw_item_slot` for any slot an item icon sits in (character sheet, mail attachments), and for a
  small flat well holding a value (the shop confirm's price box).
- **Item row** (HB-0629, `ui_item_row.h`): `item_row` for any list of items shown as cards - the icon, the localized
  name and the "type - sub-type" line on a pane-box card (the shop's wares and buy-back rows, the path dialog's
  starter items, the cooking station's recipes). `draw_item_row_icon` alone fits an item's icon into any box (the shop confirm, mail attachments,
  the repair slot). Don't draw an item card's icon, name or ellipsis cut by hand.
- **Pane box** (HB-0560): `draw_pane_box` for any flat filled box with a 1px rim - a pane, a card, a frame around
  art (two_pane's boxes, the character sheet's equipment and stats boxes, the shop's cards and quantity box, the NPC
  portrait frame). Don't write `fill_rect` + `draw_outline` in a screen.
- **Footer rule** (HB-0560): `draw_footer_rule` for the 1px rule along the top of a window's footer band (shop,
  character sheet, spell book, settings). Don't draw the rule with your own colour.
- **World label** (HB-0497, lifted for HB-0715, `world_label.h`): `draw_world_label` for any short text anchored to a point in the world and drawn in the overlay over it - the Alt ground-item names, the fishing bobber's "Esc to cancel" / "Click to catch". Don't hand-roll a `fill_rounded_rect` + `draw_text_scaled` pair for it. A say line is not one: say bubbles are `say_bubbles`.
- Don't copy a pane into its sibling (the audit found one) and don't write a list's row hit-test by hand.

## API (`ui_layout.h`)

- Headings: `draw_section_header(target, face, text, x, y, width, metrics, section_ink)` (`plain` in-game,
  `shadowed` on the front end); `section_band_walk(bands, top_y, row_h)` then `next(section)` returning a
  `placement{opens_section, heading_y, row_y, indent}`, `end_y()`.
- `draw_titled_section(target, bold_face, title, box, band, title_inset)`.
- `row_list`: `set_item_height`, `set_header_metrics`, `clear` / `add_item` / `add_item(height)` / `add_header` /
  `set_items(count)`, `layout(viewport, top_y, item_width)`, `item_count`, `content_height`, `item_rect`,
  `item_visible`, `item_at`, `hovered`, `selected` / `set_selected`, `state_of`, `track_hover`, `pressed_item`,
  `handle_key`, `draw_washes`, `draw_dividers`, `draw_headers(target, face, ink, text_inset)`, `header_count`,
  `header_rect`. `draw_row_wash(target, row, row_state)`.
- `two_pane`: `set_style`, `column_width(width, percent, min, max)`, `set_scrollable(side, on)`, `layout(area)`,
  `set_footer_height` / `footer_rect`, `box`, `scroll`, `content_rect`, `set_content_height`, `draw_box`,
  `draw_divider`, `begin` / `end`, `handle_event`, `update`, `cancel_press`; `pane_side::left | right`;
  `compact_pane_gutter` (the chat dialog's panes).
- `draw_item_slot(target, box, item_slot_state{empty, filled, hot, locked}, accent)`; the owner draws the icon and
  any count inside.
- `item_row` (`ui_item_row.h`): `draw(target, ctx, card, item, wearer_sex, hovered, name_right, wash, show_subtitle,
  name_ink)` draws the card, the icon, the name cut with "..." at `name_right` and the subtitle. A selectable list
  passes `row_list::state_of(i)` as `wash` (hovered / selected take the hover border and the row wash);
  `show_subtitle = false` leaves the second line to the owner (the cooking card's inputs line, at
  `second_line_top(card, name_font_height)`); `name_ink` dims a name; `text_x(card)`, `text_top(card)` and
  `inner_right(card)` place what the owner draws beside it (a price, a count, controls); `subtitle(item)`;
  constants `card_pad`, `card_text_top`, `icon_dim`, `icon_text_gap`, `subtitle_gap`. Hold one `item_row` per
  window: it memoises the fitted names per face bake. `draw_item_row_icon(target, ctx, area, item, wearer_sex)`
  fits the icon down-only, aspect kept, centred.
- `draw_pane_box(target, area, fill = ui_colors::pane_fill, border = ui_colors::pane_border)`; a look is a pair of
  `ui_colors` entries (`card_*`, `pane_fill_faint`, `npc_portrait_*`), never a local `color`.
- `draw_footer_rule(target, footer)` in `ui_colors::footer_rule`, `footer_rule_thickness` (1) tall; a band laid
  out under it adds `footer_rule_thickness` to its top.
- `world_label.h`: `world_label_box_at(centre_x, top, text_width, text_height, style)` gives the plate (text sizes already world-scaled); `draw_world_label(target, face, text, box, style)` fills it in the tight radius and draws the run inside `pad_x` / `pad_y`. `world_label_style` holds the pads, the scale, the plate and the ink. In the game screen take all three from `world_label_font(world_text_scale())`, `world_label_style_at` (the `ground_label_*` inks) and `world_label_anchor(world_x, world_y)`.

## Example

A two-pane dialog body with a row list in the scrolling left pane (shape of `mailbox_dialog.cpp`):

```cpp
// layout (on resize or when the rows change)
m_panes.layout(area);
scroll_view& list_scroll = m_panes.scroll(pane_side::left);
m_panes.set_content_height(pane_side::left, m_rows.content_height());
m_rows.layout(m_panes.content_rect(pane_side::left), list_scroll.viewport().y - list_scroll.scroll_offset());

// render
m_panes.draw_box(target, pane_side::left);
m_panes.begin(target, pane_side::left);
m_rows.draw_washes(target);
for (int item = 0; item < m_rows.item_count(); ++item)
{
	if (m_rows.item_visible(item))
	{
		draw_row_content(target, item, m_rows.item_rect(item));
	}
}
m_panes.end(target, pane_side::left, ctx.ui_widgets[ui_widgets::content_box]);

// events
m_rows.track_hover(incoming);
if (m_panes.handle_event(incoming))
{
	return true;
}
```

## Properties and variants

`section_ink` (plain / shadowed), `two_pane_style`, `row_state`, `item_slot_state` plus `accent`: all are
parameters of the one piece. A second kind of list row look is a parameter of `draw_row_wash`, not a new list.

## Gotchas

- Headings are never hit and never selected; items number 0..n-1 in order.
- `item_row::draw` paints the card first: measure what sits on the right before it (to get `name_right`), draw it
  after (the shop measures its price and cost chips, then draws them over the card).
- The item row draws no tooltip; the owner keeps the hovered row and calls `inventory_panel::render_item_tooltip`
  from `render_cursor_overlay` (shop_dialog, path_choice_dialog).
- `item_gap` is air above each item and is taken from the item's height, not added to it.
- `row_list::layout` takes the SCROLLED content top: pass `viewport.y - scroll_offset()`.
- A world label's width is measured once per text and scale (the ground labels keep a map, the bobber hint one cached string), never per frame.
- Row selection picks on the press (`pressed_item`); an action inside a row is a pressable and fires on release.
- Static measures (a bar's layout, widths) are computed when the width changes, not per frame
  ([progress-bar](progress-bar.md) shows the pattern).
