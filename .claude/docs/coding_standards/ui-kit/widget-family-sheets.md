# widget family sheets: one sheet per widget family (HB-0546)

_Entry of the UI kit index (`../ui-kit.md`, sect. 14). Read before adding a widget family, a family sheet, or a frame to one, or when a control draws from the wrong sheet._

**What it is.** How the kit's widget art is organised: one sheet per family, and the helpers that turn a role into a frame index.

## Use it when / don't

- Adding a new widget family or a frame role: read the rules below. Drawing an existing control needs none of this; use its entry.
- Don't point a control at the content_box sheet by default; it takes the sprite of its own family.

Each widget family is its own sheet, `sprites/ui/<family>/00` (buttons, content_box, close_button, steppers,
tab, scrollbar), loaded into `ui_widgets::index` slots by the `family_sheets` table in `asset_ids.h`.
A frame's place is a convention, not a constant: `nine_slice`, `eight_slice`, `three_slice`, `widget_state` and
the per-family helpers (`button_frame`, `content_border_frame`, `scrollbar_frame`, `tab_frame`, `stepper_frame`,
`close_frame`, `label_plate_frame`) turn a role into an index. A control takes the sprite of its own family
(`scroll_view::end` the scrollbar sheet, `tab_strip` the tab sheet), never the content_box sheet by default. A new
family is a new sheet, a new `family_sheets` row and a helper; irregular sheets (hud, bigmap, icons) keep named frames.
