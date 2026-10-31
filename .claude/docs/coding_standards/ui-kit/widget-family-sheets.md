# widget family sheets: one sheet per widget family (HB-0546)

_Entry of the UI kit index (`../ui-kit.md`, sect. 14). Read before adding a widget family, a family sheet, or a frame to one, or when a control draws from the wrong sheet._

**What it is.** How the kit's widget art is organised: one sheet per family, and the helpers that turn a role into a frame index.

## Use it when / don't

- Adding a new widget family or a frame role: read the rules below. Drawing an existing control needs none of this; use its entry.
- Don't point a control at the content_box sheet by default; it takes the sprite of its own family.

Each widget family is its own sheet, `sprites/ui/<family>/00` (buttons, content_box, close_button, steppers, tab, scrollbar, hud_bar, hud_controls, minimap, loading_bar, bigmap, logo), loaded into `ui_widgets::index` slots by the `family_sheets` table in `ui_slots.h`.
A frame's place is a convention, not a constant: `nine_slice`, `eight_slice`, `three_slice`, `widget_state` and the per-family helpers (`button_frame`, `content_border_frame`, `scrollbar_frame`, `tab_frame`, `stepper_frame`, `close_frame`, `label_plate_frame`, `hud_bar_frame`, `hud_stance_frame`, `hud_action_frame`, `minimap_coords_frame`, `loading_bar_frame`, `bigmap_header_frame`, `bigmap_close_frame`) turn a role into an index. A control takes the sprite of its own family (`scroll_view::end` the scrollbar sheet, `tab_strip` the tab sheet), never the content_box sheet by default. A new family is a new sheet, a new `family_sheets` row and a helper; the per-sheet frame names live in each sheet's `data/frames/` manifest. The sprites/ui_widgets group now holds only the one-off sheets (cursor, inventory panel, interaction indicator); `ui_slots.h` holds slot indices and these helpers only, never a named art frame.

## Game logo (HB-0797)

`sprites/ui/logo/00` (one 1200x402 frame, RGBA with soft alpha, LANCZOS-reduced from the 2167x726 source in premultiplied form) lands in `ui_widgets::logo`; `ui_frame_sizes.json` gives it a 300x101 logical size (4x bake). Never place it by hand: `draw_game_logo(target, ctx)` (`game_logo.h`) centres it on `ui_width`, `game_logo_top_margin` below the top, so every screen that calls it shows the logo at the same window position. `game_logo_rect` returns the rect for layout.
