# panels and titles: content boxes, plates, slices

_Entry of the UI kit index (`../ui-kit.md`, sect. 14). Read before drawing a panel or window frame, titling a dialog, or laying out a panel's contents._

**What it is.** `draw_content_box` composes a bordered panel (thin or thick border, optional header, label plate,
close button) from the pre-sliced `content_box` sprite; the title helpers seat a title on its plate; the slice
helpers draw 3-slice / 9-slice / 8-slice art from baked frames.

## Use it when / don't

- Use `draw_content_box` for any window or panel frame, and `draw_content_box_title` / `draw_standalone_title_plate`
  for its title. Don't hand-roll the label rect + `measure_text` + centering math (five copies of the plate math
  were collapsed once).
- Use `draw_three_slice_h` / `draw_nine_slice` / `draw_eight_slice` for any widget made of baked slices. Don't
  stretch fills and don't slice in code ([art-on-the-asset](art-on-the-asset.md)).
- For a plain rounded box with no art, use the shapes ([shapes-and-borders](shapes-and-borders.md)), not a content
  box.

## API (`content_box.h`)

- `content_box_style{thick_frame, header, show_label, label_min_width, bottom_ornament, close_button,
  close_disabled, close_state, fill_opacity, fill_darken}`; headers
  `content_box_header_none | _ornate | _bar`.
- `draw_content_box(target, box_sprite, area, style)`; `content_box_header_rise` (how far the header reaches above
  `area`: counts when centring); `content_box_close_rect(box, close, area)` and
  `draw_content_box_close_button(target, box, close, area, style)`: the ornament comes from the content_box sheet and
  the round X from the close_button sheet (`close`). `draw_content_box` never draws the X itself; the dialog draws
  it after its contents so a scrollbar can pass behind it.
- Titles: `content_box_title_plate(box, title_font, title, panel_width)` fits the title once (HB-0687: one native
  line, else two native lines, else the two lines shrunk together) and returns a `title_plate` {fit, `plate_w`,
  `extra_h`}; feed `plate_w` / `extra_h` to the style's `label_min_width` / `label_extra_height` and hand the same
  plate to `draw_content_box_title(target, box, area, title_font, plate)` (header-2 plate). The plate's lines view
  the title string, so keep that string alive while the plate is used. `draw_content_box_header1_title(..., fonts,
  title_height, title)` (ornate band, same wrap order inside the band, takes the font cache);
  `draw_standalone_title_plate(target, box, title_font, title, center_x, panel_top, gap)` returns the plate rect
  (headerless panel). Sizing: `content_box_title_panel_width`, `content_box_label_rect`, `draw_content_box_label`,
  `content_box_label_height`. Dialogs get all of this from the base (`dialog::cached_title_plate`).
- Slices: `draw_three_slice_h(target, kit, left, mid, right, dest)`; `draw_nine_slice(..., nine_slice_frames, dest)`;
  `draw_eight_slice(..., eight_slice_frames, dest, tint)`; `draw_eight_slice_scaled` (action-bar chrome; never
  inside a UI scale scope).

## Example

The dialog pattern (one box, one title, measured once; names illustrative):

```cpp
// on open / on resize: fit once (m_title is a std::string member the plate views)
m_title = lang::get("dialog.mail.title");
m_title_plate = content_box_title_plate(box, ctx.dialog_font_title, m_title, m_area.width);

// per frame
content_box_style style;
style.header = content_box_header_bar;
style.show_label = true;
style.label_min_width = m_title_plate.plate_w;
style.label_extra_height = m_title_plate.extra_h;
style.close_button = true;
draw_content_box(target, box, m_area, style);
draw_content_box_title(target, box, m_area, ctx.dialog_font_title, m_title_plate);
```

A floating title over a headerless panel: `draw_standalone_title_plate(target, box, ctx.font_title, title,
panel.x + panel.width / 2, panel.y, gap)`.

## Opening beside another window (HB-0834)

`dialog::place_clear_of(other, ctx)` slides a window sideways off `other`, a drawn rect in logical screen space,
usually `bag->drawn_bounds(ctx)`. It moves to the side with more room, flush to `other` and kept inside
`renderer::ui_width()`. When neither side holds it whole it keeps to the screen edge, and a window already clear of
`other` stays where it is. `dialog::drawn_bounds(ctx)` is everything a window draws (`frame_extent` at its UI
scale). Call it after `dialog_manager::open`, which places the window first (its default, or the user's last
spot). The alchemy cauldron uses it against the open bag, because its reagents come from the bag.

## Properties and variants

Look differences are `content_box_style` fields (thick or thin frame, header type, fill opacity, darken). Add a
field with its own branch inside `draw_content_box` rather than a second panel function.

## Gotchas

- **Panel content starts past the frame, plus a gap.** `draw_content_box` insets its interior by the border SLICE
  thickness (the corner frames' `logical_width/height`, read in `draw_content_box`). Lay content out from that
  inset plus a constant gap of about 5px (the user's figure), never by measuring padding from the panel's outer
  rect - content placed that way hugs the frame. There is no helper for the inset yet; derive it from the same
  corner frames (`npc_dialogue_bar.h` `content_pad` is an example).
- Panel and dialog titles use `font_title` (avqest), not the body face: the title helpers take it explicitly
  (`header1` resolves it from the cache). See [colours-fonts-and-icons](colours-fonts-and-icons.md).
- The title plate stretches to its title (`label_min_width`); the title shrinks only if it still overflows the
  fully stretched plate.
- Tiled bands extend `slice_underlap` px under the pieces that cover them; a translucent `draw_eight_slice` tint
  drops the underlap so a doubled px does not show.
