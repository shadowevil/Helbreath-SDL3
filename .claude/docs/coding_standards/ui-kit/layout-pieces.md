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
- **Footer band, empty notice, label / value row, list row line, gold price** (HB-0772): see the sections at the end
  of this entry.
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
  `header_rect`. `draw_row_wash(target, row, row_state)`. HB-0802: `set_columns(columns, column_gap)`,
  `columns_for(width, min_item_width, column_gap)`, `columns`, `visible_items()` (an `item_range{first, end}`).
- `two_pane`: `set_style`, `column_width(width, percent, min, max)`, `set_scrollable(side, on)`, `layout(area)`,
  `set_footer_height` / `footer_rect`, `box`, `scroll`, `content_rect`, `set_content_height`, `draw_box`,
  `draw_divider`, `begin` / `end`, `handle_event`, `update`, `cancel_press`; `pane_side::left | right`;
  `compact_pane_gutter` (the chat dialog's panes).
- `draw_item_slot(target, box, item_slot_state{empty, filled, hot, locked}, accent, item_slot_shape{square, round})`;
  the owner draws the icon and any count inside. `square` (the default) is the flat well every grid uses; `round`
  (HB-0834) is a disc in the box, and a hot round well is a see-through warm glow with a soft gold rim
  (`ui_colors::item_slot_round_hot_*`), so the art under it shows through: the alchemy star points while a reagent
  is dragged.
- `item_row` (`ui_item_row.h`): `draw(target, ctx, card, item, wearer_sex, hovered, name_right, wash, show_subtitle,
  name_ink)` draws the card, the icon, the name cut with "..." at `name_right` and the subtitle. A selectable list
  passes `row_list::state_of(i)` as `wash` (hovered / selected take the hover border and the row wash);
  `show_subtitle = false` leaves the second line to the owner (the cooking card's inputs line, at
  `second_line_top(card, name_font_height)`); `name_ink` dims a name; `text_x(card)`, `text_top(card)` and
  `inner_right(card)` place what the owner draws beside it (a price, a count, controls); `subtitle(item)`;
  constants `card_pad`, `card_text_top`, `icon_dim`, `icon_text_gap`, `subtitle_gap`. Hold one `item_row` per
  window: it memoises the fitted names per face bake. `draw_item_row_icon(target, ctx, area, item, wearer_sex,
  options = {})` fits the icon down-only, aspect kept, centred. HB-0834: `icon_options{fill, opacity}` on the same
  call - `fill` fits to the area's shorter side up as well as down, `opacity` fades it; either one resamples through
  the item atlas's own filter (the shared core carries the `// scale-ok`); `item_icon_longer_side` is the frame's
  own longer side, for a size rule such as the alchemy slots' "75%, never under a 32 px floor". Users: the alchemy
  cauldron's slots, its brew spiral and the brewed potion.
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

`section_ink` (plain / shadowed), `two_pane_style`, `row_state`, `item_slot_state` plus `accent` and `item_slot_shape`: all are
parameters of the one piece. A second kind of list row look is a parameter of `draw_row_wash`, not a new list.

## Gotchas

- Headings are never hit and never selected; items number 0..n-1 in order.
- `item_row::draw` paints the card first: measure what sits on the right before it (to get `name_right`), draw it
  after (the shop measures its price and cost chips, then draws them over the card).
- The item row draws no tooltip; the owner keeps the hovered row and calls `inventory_panel::render_item_tooltip`
  from `render_cursor_overlay` (shop_dialog, path_choice_dialog).
- `item_gap` is air above each item and is taken from the item's height, not added to it.
- `row_list::layout` takes the SCROLLED content top: pass `viewport.y - scroll_offset()`.
- `track_hover` remembers the pointer and `layout` re-resolves the hover against it (HB-0772), so a wheel scroll or a
  refill under a still cursor moves the hover with the rows; `clear_hover` forgets the pointer. Forward every
  mouse_move, and call `layout` before the draw that reads `hovered`.
- A world label's width is measured once per text and scale (the ground labels keep a map, the bobber hint one cached string), never per frame.
- Row selection picks on the press (`pressed_item`); an action inside a row is a pressable and fires on release.
- Static measures (a bar's layout, widths) are computed when the width changes, not per frame
  ([progress-bar](progress-bar.md) shows the pattern).

## Card grid and the visible range (HB-0802)

A grid of cards is a `row_list` with columns, not a new control (extend, never fork). `set_columns(n, gap)` before
the items go in: items then flow left to right, `n` to a band, and a heading always opens a new band; `item_rect`
gives each card its column. Pick `n` from the width with `columns_for(width, min_card_width, gap)` and refill
(`set_items`) only when it changes; a scrollbar appearing narrows the width, so re-check in the layout pass.

`visible_items()` returns the items the viewport shows as one `[first, end)` run, found by two searches over the
item offsets. A long list (the Object Editor's ~1300 art cards) draws, hit-tests and reports to the agent bridge
only that run, so its cost follows the viewport, not the list. `item_at`, `draw_washes` and `draw_dividers` walk
only that run too.

```cpp
// object_editor_dialog.cpp, layout_place + render_place
const int columns = row_list::columns_for(area.width, card_min_width, card_gap);
if (columns != m_card_columns)
{
	m_card_columns = columns;
	m_cards.set_columns(columns, card_gap);
	m_cards.set_item_height(m_card_height + card_gap, card_gap);
	m_cards.set_items(static_cast<int>(m_catalog.size()));
}
m_cards.layout(area, top_y);
// ...
const row_list::item_range shown = m_cards.visible_items();
for (int index = shown.first; index < shown.end; ++index)
{
	const rect card = m_cards.item_rect(index); // draw_pane_box, the art fitted with fit_inside, the label
}
```

Art in a card: `fit_inside(w, h, box, max_enlarge)` (`ui_math.h`) - aspect kept, centred, shrinks to fit and grows
only by whole factors, so nearest-sampled pixel art stays crisp. `draw_item_row_icon` uses the same fit.

## Footer band (HB-0772)

`content_box.h`. A window's footer band has ONE air on every side, `footer_band_pad` (4); a band holding one row is
`footer_band_height(row_height)` tall. A button pins to an end with `kit_button::place_in_footer(footer, footer_edge,
offset)` ([buttons](buttons.md)); a one-line read-out with `draw_footer_text(target, face, text, footer, footer_edge,
ink, text_width)` (a right-pinned run passes its width, measured once: the skills points counter, the cooking
can-make count, the Settings apply prompt). A multi-row footer insets its rows by `footer_band_pad` too (cooking,
the path choice, the chat input row). Never redeclare a `footer_pad` in a dialog (the audit found eight, holding 1,
2, 3, 4 and 6).

## Empty-list notice (HB-0772)

`draw_empty_notice(target, cache, text, ctx, box)`: the one look for an empty list or pane ("No recipes known", an
empty inbox, no conversation, no friends) - the dialog body face (`dialog_font_regular`), `ui_colors::empty_notice`,
wrapped to `box` less `empty_notice_inset` (8) either side and centred both ways; the text is a lang.json string (it
may carry markup) laid out once through the owner's `rich_text::paragraph`. Pass the list's visible box (the pane's
`content_rect`, the page area), never a top-of-list y. Users: cooking, professions, the shop's Buy / Sell, the mailbox
inbox, the chat Messages and Social panes. The list popups keep their own no-match notice ([list-popups](list-popups.md)).

## Stat tile (HB-0794)

`draw_stat_tile(target, tile, caption_face, caption, value_face, value, sub_face, sub, style)`: a `draw_pane_box` card with a
small caption, one big value under it and an optional sub line, left-aligned, shadowed and clipped to the card. The owner
passes the faces (the Statistics tab: label / bold / label) and lays the tiles out; `stat_tile_height(caption_face, value_face,
sub_face)` is the height that seats the three lines with `stat_tile_pad_y` above and below. `stat_tile_style` holds the fill and
the four inks (defaults: pane fill, `sheet_stat_label`, `sheet_stat_value`, `secondary_ink`, `sheet_status_shadow`). An empty
`sub` leaves its line blank, so a row of tiles stays level.

## Label / value row (HB-0772)

`label_value_row` (one per owner: it memoises the value widths per face bake) and `draw(target, label_face, label,
value_face, value, row, value_edge, style)`: the label at `row.x`, the value in its column, both centred top to
bottom in `row`. `label_value_style{label_ink = panel_hint, value_ink = panel_body, shadow = no_shadow, align}`: an
opaque `shadow` gives both runs the kit drop shadow (the character sheet); `value_align::right` (default) ends the
value at `value_edge` (a number column: the attribute rows, the sheet's stats, the System page), `value_align::left`
starts it there (a front-end form laid against its art: character create). A row with controls (a toggle, a slider)
is a settings row, not this ([toggles-sliders-and-choices](toggles-sliders-and-choices.md)).

## List row line (HB-0772)

`list_row_line(row, pad_x, line_top, line_height)` (or `(row, left, right, line_top, line_height)`): one line of a list
row, laid out from both ends. `lead(width, gap)` takes a lead mark at the left (presence dot, letter icon, glyph) and
returns its x; `trail(width, gap)` packs a piece in from the right (a time, a count, an unread badge, an attachment
mark, a mana cost) and returns its x; `trail_if_name_fits(width, gap, name_width)` only while the whole name still
fits (-1 otherwise: the Social sections' counts); `trail_from(x, gap)` for pieces the owner placed (a row's icon
buttons). `centre_y(height)` centres a run on the line; `draw_name(target, face, text, ink, shadow = text_shadow)`
draws the name cut at `name_right()`; `name_clip()` is that cut over the row's full height, for an owner-drawn name
or sub-line (a rich-text subject, a level / map line). A two-line row holds one per line (mail: sender + time, then
subject + attachment; the spell book: name + mana, then element + lock reason). Users: chat Messages, Social sections
and friend rows, the mailbox inbox, the spell book. Never measure a trailing piece and clip the name by hand.

```cpp
list_row_line line(row, row_pad_x, row.y, row.height);
draw_presence_dot(target, line.lead(presence_dot_size, dot_gap) + presence_dot_size / 2, row.y + row.height / 2, online);
small_face.draw_text(target, time, line.trail(time_width, trailing_gap), line.centre_y(small_face.get_line_height()),
                     ui_colors::bubble_time);
line.draw_name(target, name_face, name, ink);
```

## Gold price (HB-0772, lifted from the shop)

`ui_gold_price.h`: `gold_price`, the one price read-out (the shop cards and repair cost, the shop confirm, the
studying spell book's rows and tooltip footer, the mailbox's postage and attachments). `draw(target, ctx, x, y,
price, affordable = true)`: price < 0 draws nothing (not for sale), 0 "Free" (`shop.free`), > 0 the gold coin and the
grouped value, red (`requirement_unmet`) when not affordable; `width(ctx, price)` measures the same (0 when nothing
draws). `draw_currency(target, ctx, x, y, currency_item_id, amount_text, ink)` / `currency_width` draw any currency
item the same way ("<icon> <amount>", HB-0528); `amount_width(face, text)` is a memoised width for an amount or a label
beside a price. Everything draws in `dialog_font_label`, shadowed, the coin scaled to that line. Never draw a coin and
a number by hand.

## Section rule, drop cue, detail header (HB-0772)

`draw_section_rule(target, x, y, width)` is the one 1 px rule under a heading (`section_rule_thickness`,
`ui_colors::section_rule`): `draw_section_header`, `draw_titled_section` and the mailbox letter's rule all draw it.

`draw_drop_cue(target, cache, text, ctx, area)`: while a dragged item is over a drop target, `area` takes the drop
veil (`ui_colors::drop_veil`) and the lang.json line saying where the item goes sits centred in it, bold gold,
shadowed, laid out once through the owner's `rich_text::paragraph`. Users: the mailbox's attach area, the shop's Sell
list. Never fill a veil and centre a banner by hand.

A detail header: an icon square at the top left of the area and a stack of lines beside it, top-aligned.
`detail_header_style{icon_size, icon_gap, shadow = text_shadow}`; `detail_header_icon(area, style)` is where the owner
draws its art (a mastery icon, a letter icon), `detail_header_text_x(area, style)` the column's x, and
`draw_detail_header(target, area, lines, style)` draws `header_line{face, text, ink}` rows shadowed, clipped to the
column, returning the header's height (the taller of icon and lines). With `icon_size` 0 it is a banner (the character
sheet's name and faction). Users: the skills mastery detail, the mailbox letter, the character sheet banner.

```cpp
const detail_header_style style{letter_icon_size, label_gap};
m_icons.draw(target, icon, detail_header_icon(box, style));
const std::array<header_line, 2> lines{{{bold, sender, ui_colors::gold_title}, {small, sent, ui_colors::bubble_time}}};
int y = box.y + draw_detail_header(target, box, lines, style) + gap;
```

## Placeholder row (HB-0772)

`draw_placeholder_frame(target, row)`: the stand-in look for a row of an unbuilt system - a dashed 1 px rim
(`placeholder_dash` / `placeholder_gap`, 3 / 3) `placeholder_inset` (1) inside the row, in `ui_colors::placeholder_rim`;
the owner draws its muted text inside `placeholder_inner(row)`. User: the Skills tab's draft rows. The dashed and plain
outlines underneath are `draw_dashed_outline` / `draw_outline` (`panel.h`); call those only for a non-placeholder
outline.

## Cooling-down label (HB-0772)

`draw_cooldown_text(target, face, text, x, y, ink, cooldown)`: `cooldown` is the fraction still to run; above 0 the
whole text draws in `ui_colors::spell_cooldown_shroud` and the true `ink` shows over the slice the shroud has receded
from, right to left; 0 or less is plain text. It measures only while cooling. User: the spell book's names; any row
with a cooldown (a skill) uses the same. The countdown over an icon is `fill_pie_sweep` ([shapes-and-borders](shapes-and-borders.md)).

## Item stack count (HB-0772)

`ui_item_row.h`: `draw_stack_count(target, face, count, scaled_width, right, top, scale = 1, ink = stack_count)` - an item
stack's grouped count in `ui_colors::stack_count` (or `ink`), kit-shadowed, its right edge at `right`; `scaled_width`
is the owner's measured width times `scale`. Users: the bag's stack badge, the mailbox attachment slots, the alchemy
slots (red `ink` when the bag is short).

## Held bag items (HB-0834)

A window that keeps a bag item while the item stays in the bag (a reagent on a star point, a letter's attachment, the
repair slot) HOLDS it, so the player cannot drop, use, sell, equip, mail or dye it while the window counts on it.

- **API** (`dialog.h`, protected): `hold_bag_items(std::span<const std::uint64_t> guids)` replaces this window's set
  (0 guids and items another window holds are skipped: a hold is exclusive, first come), `release_bag_items()`,
  `bag_item_reserved(guid)` (held by any window), `bag_item_held_elsewhere(guid)` (held by another window: leave it
  out of what this window offers or counts - the cauldron neither fills nor counts a stack a letter holds). The registry is
  `bag_reservations` (`drag_broker.h`, owned by the broker: `dialog_manager::broker().reservations()`), with
  `hold`, `release`, `reserved`, `held_by`, `release_absent(in_bag)`, `release_closed(open)`.
- **Release**: the holder releases it, or the manager releases it when the holder's window closes (each update), or
  the in-game screen releases it when the item leaves the bag. Re-declare the set every update from the window's own
  state (cheap; what it names is what it holds), so a slot cleared or an attachment removed lets go at once.
- **The look**: the bag draws a held item at `ui_colors::item_reserved_alpha` (128, half see-through), the 1999
  client's `PutTransSprite2` for a disabled item (`(src + dst) / 2`); a broken held item keeps its red at that alpha;
  no hover highlight. The tooltip still shows.
- **What is refused**: the bag's double-click (use / equip / shop sale; it goes to `set_held_refusal_handler`, which
  the screen wires to the `feed.item_held` line); a drag delivers ONLY to the holder (another
  unit onto the cauldron), never to another window or the world, and never repositions in the bag; the screen's
  `refuse_held_item(guid)` gate (feed line `feed.item_held`) on use (hotkeys too), equip, drop, sale and the dye pick;
  the quick potion keys pass a held stack over for the next.
- **Holders today**: alchemy (the stacks of every type on its points), the mailbox (the draft's attachments), the shop
  (the repair slot's item). Not holders: the sell confirm and the quantity pickers (modal, so the bag cannot be touched
  meanwhile), cooking (it names recipes, never a bag item).
- **Bridge**: a held item's bag `slot` widget reports `value: "reserved"`.

## Pane insets (HB-0772)

`pane_viewport_inset` (2) is a scrolling pane's viewport in from its border - `two_pane_style::viewport_inset`'s
default and any lone pane box (professions, the settings window). `compact_pane_gutter` (6) is the narrow gutter
(chat panes, mailbox, settings). Never redeclare a `pane_inset` / `pane_gutter`.
