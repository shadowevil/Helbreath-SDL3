# reuse & the UI kit (section 14)

_Index plus the kit catalogue (assessed 2026-10-20, HB-0705): this file is read on nearly every UI task, mostly to look up a piece or a rule, so it is an INDEX (path, what it covers, WHEN) with the catalogue kept in full below because agents grep it. Each piece's how-to lives in its entry under `ui-kit/` (pattern: `.claude/docs/documentation_standards.md` sect. 2; the kit was split 2026-10-16). Section numbers are UNCHANGED, so a citation like "coding_standards.md sect. 14" or "ui-kit.md sect. 14" still resolves - here. Index + quick reference: `.claude/docs/coding_standards.md`._

## 14. Reuse & the UI Kit

Do not re-implement what the codebase already provides. Before writing UI draw code, reach
for the shared helpers; a copy-pasted draw loop is a defect to be collapsed, not a style
choice. This section codifies the `/simplify` consolidation pass, which removed roughly eight
duplicated button-draw loops, six per-screen font loads, five copies of the title-plate math,
and several screen-local color sets. Reusing the kit is now the standard, not an option.

Entries (all in `ui-kit/`; read the one that matches the piece, never all):

- `ui-kit/buttons.md` - `kit_button`, `icon_button`, `press_state`, steppers, the release-inside activation rule. Read before placing, drawing or handling any button or press-and-release control.
- `ui-kit/panels-and-titles.md` - content boxes, title plates, slice compositing. Read before framing a panel, titling a dialog or laying out a panel's contents.
- `ui-kit/toggles-sliders-and-choices.md` - toggles, sliders, segmented control, dropdown, tab strip, settings rows. Read before adding a settings row or any pick-a-value control.
- `ui-kit/layout-pieces.md` - section headings, `row_list`, `two_pane`, item well, item row, footer rule, world label. Read before building a list, split view or headed row stack.
- `ui-kit/progress-bar.md` - progress bars. Read before drawing any bar that shows a fraction.
- `ui-kit/popups.md` - the every-popup-has-a-button, waiting-Cancel and dead-centre rules. Read before writing or changing any popup, confirm, notice or error dialog.
- `ui-kit/list-popups.md` - popup lists that hang from a field (palette, emoji, completions, dropdown list). Read before writing one.
- `ui-kit/text-fields.md` - `edit_core`, `text_box`, `text_area`, `message_input`, focus handling. Read before adding any place the player types.
- `ui-kit/chat-pieces.md` - chat bubbles, chat-log rows, the back-to-newest pill. Read before drawing a message list or chat row.
- `ui-kit/scrolling.md` - `scroll_view`, scrollbar thumb, scrubber, fades. Read before giving anything a scrollbar.
- `ui-kit/shapes-and-borders.md` - rounded boxes, pills, callouts, the three radii, border weights. Read before drawing any rounded shape or choosing a radius.
- `ui-kit/tooltips.md` - hint tooltips, tooltip chrome and inks. Read before showing any hover text or building a tooltip.
- `ui-kit/badges-and-chips.md` - unread badge, chips, presence dot. Read before drawing a small labelled marker.
- `ui-kit/resize-grip.md` - the resize grip. Read before making a surface resizable.
- `ui-kit/rich-text.md` - `rich_text` markup, wrapping, lang templates with arguments (HB-0481). Read before drawing any text that is more than one plain run.
- `ui-kit/status-feed.md` - `status_feed::push` (HB-0480). Read before showing any notice, refusal, pickup, progress, cooldown or system line.
- `ui-kit/colours-fonts-and-icons.md` - `ui_colors`, fonts, glyph icons, scaled lengths, the text memo. Read before using a colour, font, icon or scaled length.
- `ui-kit/widget-family-sheets.md` - one sheet per widget family, frame-role helpers (HB-0546). Read before adding a widget family or a frame role to a sheet.
- `ui-kit/art-on-the-asset.md` - resize, scale and slice art on the asset; the derived-bake cost report. Read before touching, scaling, slicing or deriving anything from sprite art.
- `ui-kit/adding-an-entry.md` - how to add a kit piece and its doc, conventions, review. Read before adding or extending a kit piece.

### Status messages

General status messages go to the status feed (`status_feed::push`), never to the chat log and never to a screen's
own notice line (user rule, 2026-10-12, HB-0480). Detail: `ui-kit/status-feed.md`.

### Text formatting (`rich_text.h`, HB-0481)

Anything richer than one plain run goes through `rich_text`. Detail: `ui-kit/rich-text.md`.

### Shared draw helpers (`content_box.h`)

Kit buttons (`draw_kit_button`, `kit_button`, the label rect = frame size rule): `ui-kit/buttons.md`. Panel content
inset and titles on a content-box plate: `ui-kit/panels-and-titles.md`. Segmented control:
`ui-kit/toggles-sliders-and-choices.md`.

### Widget family sheets (HB-0546)

Each widget family is its own sheet and a control takes the sprite of its own family: `ui-kit/widget-family-sheets.md`.

### Layout pieces (`ui_layout.h`, HB-0459)

Section headings, selectable rows (`row_list`), two panes, item well: `ui-kit/layout-pieces.md`. Progress bar:
`ui-kit/progress-bar.md`. Lock glyph (`ui_icons::lock`): `ui-kit/colours-fonts-and-icons.md`.

### Every popup has a button (user rule, 2026-10-03)

Full user quote and detail in `ui-kit/popups.md`. The sub-rules, all still binding:

- Every popup carries at least one clickable kit button; Esc is an alternative, never the only way out; the
  primary action's label is bold.
- **Waiting popups get their Cancel late** (user rule, 2026-10-03): a "waiting for" popup shows its Cancel only
  after one shared, named delay (5 s).
- **Popups sit dead centre of the window** (user rule, 2026-10-05): the whole window's width AND height, through
  `dialog::center_in_window`.
- Both rules stand; reviewers check them.

### Shared resources

Colours live in `ui_colors.h` and are never redeclared in a screen; fonts come from `screen_context` and are never
loaded per screen; panel and dialog titles use `font_title` (avqest), not the body face ("Panel and dialog titles use
`font_title`"). Detail: `ui-kit/colours-fonts-and-icons.md`.

### Measure once, draw many

Static layout - text metrics, auto-sized panels, button rectangles that never change for a screen's lifetime - is
computed in the constructor and cached; `render()` only draws and never re-measures every frame. The reference
(`exit_screen`) and the rest: `ui-kit/adding-an-entry.md`, sect. 4.

### Before writing UI, and when a helper is missing (revised 2026-10-16)

Binding for every UI writer. The full text, with a worked example and the review rules, is
`ui-kit/adding-an-entry.md` (sects. 1, 4 and 5); read it before adding or extending a kit piece.

- **One-off surfaces may be bespoke**; a generic piece (button, field, list, popup, dialog) goes into the kit from
  its first use (user, 2026-10-16).
- **Extend a control, never fork it**: a property (style, role, shape, behaviour), not `button_round` or `button_yellow`.
- **Find it first** in the catalogue below, then grep `src/client`; **the second copy is the trigger** - reuse it, or
  lift it from a screen into the kit in the same change. Never paste from a sibling screen or pane.
- **A new kit piece gets its catalogue row and entry in the same change**; a piece missing from the catalogue is a
  review finding.
- **One convention per control kind**; if a new control must differ, change the convention in the kit, once.
- **The kit's one activation rule is release-inside** (HB-0618): a pressable fires on a left release inside a press
  that began inside, through `press_state`; selectors pick on the press; every held control has a `cancel_press()`.
  Full rule: `ui-kit/buttons.md`, "The activation rule".
- Why this exists (the dev-22 audit, 2026-10-16: kit widgets nobody could find, duplicated scrollbars, popups,
  tooltips and wells): `ui-kit/adding-an-entry.md`, Gotchas.

### Kit catalogue

What exists, by job. Reach for these before writing a draw. Keep the table current: a new piece adds its row, and
its entry file (`ui-kit/adding-an-entry.md`). The last column is the entry to read for the API, an example and the
gotchas.

| Job | Piece | Where | Entry |
|---|---|---|---|
| Text button (kit art, role, size = its frame, disabled, pressed, release-inside, its click, latched / focused looks) | `kit_button` (`place`, `set_latched`, `set_focused`, `place_centred_pair`, `pair_width`, `place_centred_row`, `row_width`, `place_in_footer`, `unplace`); the draw underneath is `draw_kit_button` | `content_box.h` | [buttons](ui-kit/buttons.md) |
| A kit preset that fits a runtime label | `fit_button_width`, `button_label_air` | `content_box.h` | [buttons](ui-kit/buttons.md#a-preset-that-fits-a-runtime-label-hb-0772) |
| A kit button's event and its owner's action on activation, chained with `\|\|` in a handler | `press_kit_button` | `content_box.h` | [buttons](ui-kit/buttons.md) |
| Icon-only button (the kit_button pointer convention, its own icon look) | `icon_button`, `icon_button_dialog_font` | `ui_icon_button.h` | [buttons](ui-kit/buttons.md) |
| Hover / armed / fire state for any pressable, and its one event convention | `press_state` (`handle`) | `ui_press_state.h` | [buttons](ui-kit/buttons.md) |
| Panels, titles, plates, slice compositing | `draw_content_box`, `draw_content_box_title`, `draw_standalone_title_plate`, `draw_three_slice_h`, `draw_nine_slice`, `draw_eight_slice` | `content_box.h` | [panels-and-titles](ui-kit/panels-and-titles.md) |
| Rounded shapes, pills, callouts, pie sweeps, the radii, borders | `fill_rounded_rect`, `stroke_rounded_rect_crisp`, `draw_pill_frame`, `draw_callout`, `fill_pie_sweep`, `ui_corner_radius_*`, `kit_border_px` | `content_box.h` | [shapes-and-borders](ui-kit/shapes-and-borders.md) |
| Hover hint tooltip and its marker | `draw_hint_tooltip`, `draw_hint_marker`, `hover_dwell` | `content_box.h` (`draw_hint_tooltip`), `settings_controls.h` (`hover_dwell`) | [tooltips](ui-kit/tooltips.md) |
| Tooltip chrome and inks | `tooltip_style::draw_box` (backing, optional header band, border), `tooltip_style::draw_divider` (the section rule); inks `ui_colors::tooltip_*` | `tooltip_style.h`, `ui_colors.h` | [tooltips](ui-kit/tooltips.md) |
| Every tooltip's scale: the UI scale about the cursor, taken by every kit tooltip call (HB-0872) | `tooltip_style::scope` (`front_end_screen` for the unscaled front-end only) | `tooltip_style.h` | [tooltips](ui-kit/tooltips.md) |
| Every tooltip's place at the cursor (down-right, flipped at the view's edges, clamped) | `tooltip_style::cursor_anchor` | `tooltip_style.h` | [tooltips](ui-kit/tooltips.md) |
| Sectioned tooltip (name, stat rows, divided description, optional footer: spell row, status icon) or a label / value table (`stat_line::value`: the Defense breakdown) | `tooltip_style::sections`, `stat_line`, `section_faces`, `measure_sections`, `draw_sections` | `tooltip_style.h` | [tooltips](ui-kit/tooltips.md) |
| Toggle, slider (rail or sky time-of-day look; percent, step, formatted or decimal read-out), segmented control, settings dropdown, tab strip (with badges), checkbox, field box | `toggle`, `slider`, `segmented_control`, `dropdown`, `tab_strip`, `draw_checkbox`, `draw_field_box` | `ui_controls.h` (`draw_checkbox` in `content_box.h`) | [toggles-sliders-and-choices](ui-kit/toggles-sliders-and-choices.md) |
| A value control's bridge report (value as read, options, track and thumb, clipped to the viewport; `DEF_CLAUDE_TESTING`) | `report_toggle`, `report_dropdown`, `report_slider`, `report_segmented` | `agent_widget_controls.h` | [toggles-sliders-and-choices](ui-kit/toggles-sliders-and-choices.md) |
| Settings row (heading walk, label, hint marker, control layout and draw, hint area, scroll height; label widths once per bake) | `settings_row_painter` (`walk`, `height`, `layout_row`, `hint_area`, `draw_row`, `bind_rows`), `settings_row_style`, `window_row_style` (the in-game window's), `settings_row_view`, `settings_row_fonts` | `settings_controls.h` | [toggles-sliders-and-choices](ui-kit/toggles-sliders-and-choices.md) |
| Settings row whose control is a kit button (a binding, an action) | `settings_row_view::button`, `button_label`, `button_sheet` | `settings_controls.h` | [toggles-sliders-and-choices](ui-kit/toggles-sliders-and-choices.md) |
| Sentence choice row: a sentence with an inline dropdown (optional trailing text) and an always-visible explanation of the current choice; not a settings row | `sentence_choice_row` (`set_text`, `layout`, `place`, `draw`, `choice`, `choice_moved`), `sentence_choice_metrics`; ink `ui_colors::choice_explanation` | `settings_controls.h` | [toggles-sliders-and-choices](ui-kit/toggles-sliders-and-choices.md#sentence-choice-row-settings_controlsh-hb-0772) |
| Scrolling viewport (baked rail and thumb), the width its rail takes | `scroll_view`, `scroll_view::rail_reserve` | `ui_controls.h` | [scrolling](ui-kit/scrolling.md) |
| A scrollbar thumb's rect (every scrollbar: scroll_view, list popup, chat overlay) | `scroll_thumb_rect` | `ui_controls.h` | [scrolling](ui-kit/scrolling.md) |
| Thin flat scrubber (list popup, chat overlay) | `draw_scrubber`, `scrubber_geometry` | `ui_controls.h` | [scrolling](ui-kit/scrolling.md) |
| Linear fade to clear (scrims, edge shades) | `fill_fade`, `fade_toward` | `ui_controls.h` | [scrolling](ui-kit/scrolling.md) |
| List popup (palette, emoji, completions, the settings dropdown's open list): chrome, selection, scrollbar, rows, divider, no-match notice | `list_popup_rows`, `draw_list_popup_panel` / `_selection` / `_scrollbar` / `_divider`, `layout_list_popup_notice` / `draw_list_popup_notice`, `list_popup_metrics`, `list_popup_anchor` | `ui_list_popup.h` | [list-popups](ui-kit/list-popups.md) |
| Section headings, row stacks, titled section box, the heading rule | `draw_section_header`, `draw_titled_section`, `section_band_walk`, `draw_section_rule` | `ui_layout.h` | [layout-pieces](ui-kit/layout-pieces.md) |
| Selectable rows (hover, selection, keys, washes); a card grid (columns) and the visible range a long list draws | `row_list` (`set_columns`, `columns_for`, `visible_items`), `draw_row_wash` | `ui_layout.h` | [layout-pieces](ui-kit/layout-pieces.md#card-grid-and-the-visible-range-hb-0802) |
| Two bordered panes with scrolling; the pane gutter and viewport inset | `two_pane` (`column_width`), `compact_pane_gutter`, `pane_viewport_inset` | `ui_layout.h` | [layout-pieces](ui-kit/layout-pieces.md) |
| Item well (empty, filled, hot, locked; accent rim; square or round, a round hot well a soft glow) | `draw_item_slot`, `item_slot_shape` | `ui_layout.h` | [layout-pieces](ui-kit/layout-pieces.md) |
| Item with a use timer: well, icon, `fill_pie_sweep` veil while cooling, lit rim when ready, draining bar while on (HB-0857) | `draw_cooldown_slot`, `cooldown_slot_phase`, `cooldown_slot_size` | `ui_cooldown_slot.h` | [cooldown-slot](ui-kit/cooldown-slot.md) |
| Compact one-line item row (a 24 px icon well, the name; the owner draws the right side) - a long list such as the warehouse (HB-0896) | `item_row{item_row_density::compact}`, `item_row::compact_card_height`, `text_x` / `inner_right` with a density | `ui_item_row.h` | [layout-pieces](ui-kit/layout-pieces.md#compact-item-row-hb-0896) |
| A kit button that carries a price inside its frame (icon + amount, right-aligned; greyed with none) (HB-0896) | `kit_button_cost`, `kit_button::render_with_cost`, `kit_button::costed_width` | `content_box.h` | [buttons](ui-kit/buttons.md#a-button-that-carries-a-price-hb-0896) |
| Item card in a list (icon, localized name cut with "...", type line; the owner draws the right side), an item icon fitted into any box, optionally filled up to it and faded (a slot floor, an animation) | `item_row` (`draw` with row wash / owner second line / name ink, `text_x`, `text_top`, `second_line_top`, `inner_right`, `subtitle`), `draw_item_row_icon` (`icon_options{fill, opacity}`), `item_icon_longer_side` | `ui_item_row.h` | [layout-pieces](ui-kit/layout-pieces.md) |
| Flat filled box with a 1px rim (pane, card, art frame) | `draw_pane_box` | `ui_layout.h` | [layout-pieces](ui-kit/layout-pieces.md) |
| The rule above a window's footer band | `draw_footer_rule`, `footer_rule_thickness` | `ui_layout.h` | [layout-pieces](ui-kit/layout-pieces.md) |
| A footer band's one air, its height, a read-out pinned to one end (buttons: `kit_button::place_in_footer`) | `footer_band_pad`, `footer_band_height`, `footer_edge`, `draw_footer_text` | `content_box.h` | [layout-pieces](ui-kit/layout-pieces.md#footer-band-hb-0772) |
| Drop cue (veil + centred line over a drop target) | `draw_drop_cue`; ink `ui_colors::drop_veil` | `ui_layout.h` | [layout-pieces](ui-kit/layout-pieces.md#section-rule-drop-cue-detail-header-hb-0772) |
| Detail header (icon + title + sub-lines; a banner without the icon) | `draw_detail_header`, `detail_header_style`, `header_line`, `detail_header_icon`, `detail_header_text_x` | `ui_layout.h` | [layout-pieces](ui-kit/layout-pieces.md#section-rule-drop-cue-detail-header-hb-0772) |
| Placeholder row (dashed rim for stand-in UI) | `draw_placeholder_frame`, `placeholder_inner`; ink `ui_colors::placeholder_rim` | `ui_layout.h` | [layout-pieces](ui-kit/layout-pieces.md#placeholder-row-hb-0772) |
| Cooling-down label (shroud receding right to left) | `draw_cooldown_text` | `ui_layout.h` | [layout-pieces](ui-kit/layout-pieces.md#cooling-down-label-hb-0772) |
| Bag UNITS a window holds (a stack with every unit held fades and takes zero input; a partly held one stays live, shows its free count and every action takes only free units; a stack dropped on a holder asks how many first; closing the window or the item leaving the bag releases it) | `dialog::hold_bag_items(span<bag_hold>)`, `release_bag_items`, `bag_item_disabled`, `bag_item_free_units(_for_me)`, `bag_item_held_elsewhere`, `pick_hold_units`; registry `bag_reservations` (`drag_broker::reservations`); alpha `ui_colors::item_reserved_alpha` | `dialog.h`, `drag_broker.h` | [layout-pieces](ui-kit/layout-pieces.md#held-bag-items-hb-0834) |
| Capacity of an upgradable container as stage cells (a base cell + one per stage, bought filled, unbought locked, the next to buy gold-rimmed; the Burst on a just-bought stage) - the warehouse; a bag size or a guild vault would reuse it (HB-0896) | `stage_cells` (`set_stages`, `start_burst`, `update`, `owned_shown`, `count_lit`, `height`, `draw`); inks `ui_colors::stage_cell_*` | `ui_stage_cells.h` | [layout-pieces](ui-kit/layout-pieces.md#stage-cells-and-the-burst-hb-0896) |
| Item stack count (bag, mail attachments, alchemy slots, shop cards via `item_row::draw` `show_stack_count`) | `draw_stack_count` (optional `ink`); ink `ui_colors::stack_count` | `ui_item_row.h` | [layout-pieces](ui-kit/layout-pieces.md#item-stack-count-hb-0772) |
| Empty list or pane notice | `draw_empty_notice`, `empty_notice_inset`; ink `ui_colors::empty_notice` | `ui_layout.h` | [layout-pieces](ui-kit/layout-pieces.md#empty-list-notice-hb-0772) |
| Stat tile (a bordered card: small caption, one big value, optional sub line) | `stat_tile_height`, `draw_stat_tile`, `stat_tile_style` | `ui_layout.h` | [layout-pieces](ui-kit/layout-pieces.md#stat-tile-hb-0794) |
| Label / value row (a name and its value in a column, plain or shadowed, right- or left-aligned) | `label_value_row` (`draw`), `label_value_style`, `value_align` | `ui_layout.h` | [layout-pieces](ui-kit/layout-pieces.md#label--value-row-hb-0772) |
| One line of a list row: lead mark, trailing pieces from the right, the name cut between | `list_row_line` (`lead`, `trail`, `trail_if_name_fits`, `trail_from`, `centre_y`, `draw_name`, `name_clip`) | `ui_layout.h` | [layout-pieces](ui-kit/layout-pieces.md#list-row-line-hb-0772) |
| Price read-out (gold coin + grouped value, Free, unaffordable red; any currency item) | `gold_price` (`draw`, `width`, `draw_currency`, `currency_width`, `amount_width`) | `ui_gold_price.h` | [layout-pieces](ui-kit/layout-pieces.md#gold-price-hb-0772-lifted-from-the-shop) |
| A world-anchored label: one plain run on a tight rounded plate, at the world text scale (ground-item names, the bobber's hint) | `world_label_style`, `world_label_box`, `world_label_box_at`, `draw_world_label`; the in-game face, style and anchor are `in_game_screen::world_label_font` / `world_label_style_at` / `world_label_anchor` | `world_label.h` | [layout-pieces](ui-kit/layout-pieces.md) |
| The game logo (one shared placement for the main menu and loading screen; add it to any other front-end screen the same way) | `game_logo_rect`, `draw_game_logo`, `game_logo_top_margin` | `game_logo.h` | [widget-family-sheets](ui-kit/widget-family-sheets.md#game-logo-hb-0797) |
| Progress bar | `measure_progress_bar`, `measure_labelled_progress_bar`, `labelled_progress_bar_height`, `draw_progress_bar`; a timed craft's bar with its "n left" label: `craft_progress` (`draw`), `craft_bar_palette`, `no_sub_progress` | `ui_layout.h` | [progress-bar](ui-kit/progress-bar.md#craft-progress-hb-0836) |
| A list's meter row (one bar measured once, moved onto each row) | `meter_row` (`stale`, `set`, `on_row`) | `ui_layout.h` | [progress-bar](ui-kit/progress-bar.md#meter-row-hb-0772) |
| Unread badge, chips, presence dot | `draw_unread_badge`, `draw_chip`, `toggle_chip`, `draw_presence_dot` | `ui_badges.h` | [badges-and-chips](ui-kit/badges-and-chips.md) |
| -/+ or arrow stepper (release-inside single step by modifier: 1 / Ctrl 5 / Shift 10 / Ctrl+Shift 100, optional Max button, optional middle-hold repeat; `flank` / `place_around` seat the studs round a field) | `kit_stepper` | `ui_stepper.h` | [buttons](ui-kit/buttons.md) |
| Count field: a digits-only box between -/+ studs, one clamped number (quantity picker, cooking count; optional Max via `enable_max`); the same box read-only | `count_stepper` (`set_range`, `value`, `set_value`, `commit`, `place`, `place_group`, `place_centred`, `field_height`, `handle_event`, `handle_key`, `focus` / `release_focus`), `draw_count_readout` | `ui_count_stepper.h` | [buttons](ui-kit/buttons.md#count_stepper-a-number-field-between---studs-hb-0672) |
| Edit core (value, caret, selection, blink, word stops, caps, input filter, insert / erase) and the field placeholder | `edit_core`, `input_filter`, `field_placeholder` | `ui_edit_core.h` | [text-fields](ui-kit/text-fields.md) |
| Single-line text field, and a tab-ordered group of them; a digits-only field's number and capacity | `text_box` (`set_placeholder`, `number_value`, `digit_capacity`), `text_box_group` | `text_box.h` | [text-fields](ui-kit/text-fields.md) |
| A field's label, beside or above it (text box, dropdown, stepper, slider) | `draw_field_label`, `draw_field_label_above`, `field_label_above_y`, `field_label_style`, `field_label_gap` | `text_box.h` | [text-fields](ui-kit/text-fields.md#field-labels-hb-0772) |
| A window opened beside another (the bag) instead of over it; a window's drawn rect | `dialog::place_clear_of`, `dialog::drawn_bounds` | `dialog.h` | [panels-and-titles](ui-kit/panels-and-titles.md#opening-beside-another-window-hb-0834) |
| A window's text focus handed back on a press outside it | `dialog::on_press_outside`, `dialog_manager::release_focus_outside` | `dialog.h` | [text-fields](ui-kit/text-fields.md#focus-released-by-a-press-outside-hb-0672) |
| Multi-line text field | `text_area` | `ui_text_area.h` | [text-fields](ui-kit/text-fields.md) |
| Text field with a send button and placeholder | `message_input` | `ui_message_input.h` | [text-fields](ui-kit/text-fields.md) |
| A pane's input band (the field at the foot, focus, submit) | `pane_input` | `ui_message_input.h` | [text-fields](ui-kit/text-fields.md) |
| Shared editing interface (emoji picker target) | `editable_text` | `ui_editable_text.h` | [text-fields](ui-kit/text-fields.md) |
| Emoji picker, command palette | `emoji_picker`, `command_palette` | `ui_emoji_picker.h`, `ui_command_palette.h` | [list-popups](ui-kit/list-popups.md) |
| Chat bubbles | `ui_conversation` (`conversation_view`) | `ui_conversation.h` | [chat-pieces](ui-kit/chat-pieces.md) |
| Chat-log row (stamp, one laid-out row in the chat pitch) | `draw_chat_stamp`, `draw_chat_row`, `chat_row_text_offset` | `ui_chat_log.h` | [chat-pieces](ui-kit/chat-pieces.md) |
| "Back to newest" pill (rich-text label, `set_text(template, arguments)`) | `return_pill` | `ui_return_pill.h` | [chat-pieces](ui-kit/chat-pieces.md) |
| Resize grip | `draw_resize_grip`, `resize_drag` | `ui_resize_grip.h` | [resize-grip](ui-kit/resize-grip.md) |
| Yes / No popup | `yes_no_dialog` | `yes_no_dialog.h` | [popups](ui-kit/popups.md) |
| A popup's message and button-row layout (every notice, confirm and waiting popup; arguments may carry inks) | `message_popup_body` (`fit`, `content_height`, `button_row_y`, `draw`) | `ui_message_popup.h` | [popups](ui-kit/popups.md) |
| Formatted text, wrap, measure; template arguments in their own inks | `rich_text::make` / `layout` / `draw` / `paragraph` (`laid`), `draw_centred_in`, `unwrapped_width`, `parse(text, args, argument_inks)`, `template_text::argument_inks` | `rich_text.h` | [rich-text](ui-kit/rich-text.md) |
| A lang template with arguments (`{}` in order, `{N}` by index); the shared "a / b" form (key `world.fraction`), cached for per-frame use | `lang::format`, `lang::fill`, `lang::fraction`, `lang::fraction_text` | `lang.h` | [rich-text](ui-kit/rich-text.md) |
| Typewriter reveal timing and its caret (NPC dialogue) | `ui_typewriter` (`draw_caret`) | `ui_typewriter.h` | [rich-text](ui-kit/rich-text.md) |
| Measure-once memo: a text-derived value (width, fitted cut, laid row) per face bake; one cached measurement's bake stamp | `text_memo<T>`, `face_stamp`, `font::generation()` | `ui_text_memo.h`, `font.h` | [colours-fonts-and-icons](ui-kit/colours-fonts-and-icons.md) |
| Scaled lengths, pixel rounding, alpha strength, a picture fitted into a box | `scaled_length`, `scaled_offset`, `round_px`, `with_alpha`, `fit_inside` | `ui_math.h` | [colours-fonts-and-icons](ui-kit/colours-fonts-and-icons.md) |
| Status notices (one argument in its own ink: `push_inked`) | `status_feed::push`, `push_inked` | `status_feed.h` (HB-0480) | [status-feed](ui-kit/status-feed.md) |
| An item COPY's name (type + affix) and its ink (a pale version of the copy's tint, dye > affix > type; every surface naming a copy) | `item_text::instance_name`, `copy_name_ink`, `name_ink`, `tint_name_ink`; `item_art::color_of_copy`; `pale_toward_white` (`ui_math.h`), `ui_colors::item_name_pale_factor`; `appearance::swatch_of` | `item_text.h`, `item_art.h`, `ui_math.h`, `ui_colors.h`, `appearance_colors.h` | [colours-fonts-and-icons](ui-kit/colours-fonts-and-icons.md#item-copy-names-and-their-ink-hb-0840) |
| Glyph icons (baked set) | `ui_icons::*` | `ui_icons.h` | [colours-fonts-and-icons](ui-kit/colours-fonts-and-icons.md) |
| Colours (neutral names + semantic aliases, `at_alpha`) | `ui_colors::*` | `ui_colors.h` | [colours-fonts-and-icons](ui-kit/colours-fonts-and-icons.md) |
| The kit text shadow (three taps, one logical px): logical, scaled and 1:1 output-pixel runs | `font::draw_text_shadowed`, `draw_text_scaled_shadowed`, `draw_text_pixels_shadowed` | `font.h` | [colours-fonts-and-icons](ui-kit/colours-fonts-and-icons.md) |

The file column was checked against the headers on 2026-10-16 (the earlier audit's column had `hover_dwell` under
`content_box.h`; it is in `settings_controls.h`). Check it again when a row is next touched. Adding a piece, and the
entry skeleton: [adding-an-entry](ui-kit/adding-an-entry.md).

### Resizing art is done ON THE ASSET, not in code

The frames themselves must become the new size; never add render-time draw scaling to resize art unless explicitly
asked (binding user rule). Art that scales with a bar, panel or window keeps a dense source (user, 2026-09-07), and
**How art is scaled** (user rule, 2026-10-03: nearest neighbour or a high-sharpness resample, never plain linear;
`// scale-ok: <why>` marks an exception). Detail and the exceptions: `ui-kit/art-on-the-asset.md`.

### Slicing art is baked too - no client-side slicing

Slices are baked as frames in the pak, composited (corners placed, fills tiled with `draw_tiled`, never stretched)
and never cut in client code (binding user rule). Detail: `ui-kit/art-on-the-asset.md`.

### A derived bake MUST report its cost (binding user rule, 2026-07-28)

Any runtime pass that derives data from sprite art (a mask, a shadow band, a normal map, an atlas) reports input
megapixels, wall time and output bytes at `log::info`, but only past a named cost threshold (user ruling,
2026-10-07). Detail: `ui-kit/art-on-the-asset.md`.
