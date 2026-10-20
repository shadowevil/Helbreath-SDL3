# reuse & the UI kit (section 14)

_Split out of `.claude/docs/coding_standards.md` to keep lookups cheap, and since 2026-10-16 itself an INDEX with a sidecar directory `ui-kit/` (one entry file per kit piece; pattern: `.claude/docs/documentation_standards.md` sect. 2). Section numbers are UNCHANGED, so an existing citation like "coding_standards.md sect. 14" still resolves - here. The binding rules every UI writer must see stay below in full; the how-to-use detail of each piece lives in its entry. Index + quick reference: `.claude/docs/coding_standards.md`._

## 14. Reuse & the UI Kit

Do not re-implement what the codebase already provides. Before writing UI draw code, reach
for the shared helpers; a copy-pasted draw loop is a defect to be collapsed, not a style
choice. This section codifies the `/simplify` consolidation pass, which removed roughly eight
duplicated button-draw loops, six per-screen font loads, five copies of the title-plate math,
and several screen-local color sets. Reusing the kit is now the standard, not an option.

### Status messages

Moved to `ui-kit/status-feed.md`. Read it before showing any notice, refusal, pickup, progress, cooldown or
system line. The rule in one line: general status messages go to the status feed (`status_feed::push`), never to
the chat log and never to a screen's own notice line (user rule, 2026-10-12, HB-0480).

### Text formatting (`rich_text.h`, HB-0481)

Moved to `ui-kit/rich-text.md`. Read it before drawing any text that is more than one plain run: markup syntax,
escapes, colours, wrapping, lang templates with arguments.

### Shared draw helpers (`content_box.h`)

Moved, by piece:

- Kit buttons (`draw_kit_button`, `kit_button`, the label rect = frame size rule): `ui-kit/buttons.md`.
  Read before placing or drawing any button.
- Panel content inset, titles on a content-box plate: `ui-kit/panels-and-titles.md`. Read before laying out a
  panel's contents or titling a dialog.
- Segmented control: `ui-kit/toggles-sliders-and-choices.md`. Read before adding a settings row or any
  pick-one-of-few control.

### Widget family sheets (HB-0546)

Each widget family is its own sheet, `sprites/ui/<family>/00` (buttons, content_box, close_button, steppers,
select_glow, tab, scrollbar), loaded into `ui_widgets::index` slots by the `family_sheets` table in `asset_ids.h`.
A frame's place is a convention, not a constant: `nine_slice`, `eight_slice`, `three_slice`, `widget_state` and
the per-family helpers (`button_frame`, `content_border_frame`, `scrollbar_frame`, `tab_frame`, `stepper_frame`,
`close_frame`, `label_plate_frame`) turn a role into an index. A control takes the sprite of its own family
(`scroll_view::end` the scrollbar sheet, `tab_strip` the tab sheet), never the content_box sheet by default. A new
family is a new sheet, a new `family_sheets` row and a helper; irregular sheets (hud, bigmap, icons) keep named frames.

### Layout pieces (`ui_layout.h`, HB-0459)

Moved, by piece:

- Section headings, selectable rows (`row_list`), two panes, item well: `ui-kit/layout-pieces.md`. Read before
  building a list, a split view or a headed row stack.
- Progress bar: `ui-kit/progress-bar.md`. Read before drawing any bar.
- Lock glyph (`ui_icons::lock`): `ui-kit/colours-fonts-and-icons.md`.

### Every popup has a button (user rule, 2026-10-03)

Moved to `ui-kit/popups.md`, with the full user quote. Read it before writing or changing any popup, confirm,
notice or error dialog. The sub-rules, all in that entry and all still binding:

- Every popup carries at least one clickable kit button; Esc is an alternative, never the only way out; the
  primary action's label is bold.
- **Waiting popups get their Cancel late** (user rule, 2026-10-03): a "waiting for" popup shows its Cancel only
  after one shared, named delay (5 s).
- **Popups sit dead centre of the window** (user rule, 2026-10-05): the whole window's width AND height, through
  `dialog::center_in_window`.
- Hooks P1 and P2 (log-only) police these; their waivers are `// popup-ok: <why>` and `// centre-ok: <why>`.

### Shared resources

Moved to `ui-kit/colours-fonts-and-icons.md`. Read it before using a colour, a font, an icon glyph or a scaled
length. In one line each: colours live in `ui_colors.h` and are never redeclared in a screen; fonts come from
`screen_context` and are never loaded per screen; panel and dialog titles use `font_title` (avqest), not the body
face ("Panel and dialog titles use `font_title`").

### Measure once, draw many

Static layout - text metrics, auto-sized panels, button rectangles that never change for a
screen's lifetime - is computed in the constructor and cached. `render()` only draws; it does
not re-measure every frame. (`exit_screen` is the reference: it measures its farewell block
and panel once in the constructor.)

### Before writing UI, and when a helper is missing (revised 2026-10-16)

- **One-off surfaces may be bespoke.** A surface that will only ever appear in one place (the action bar's map/status
  box, for instance) can be drawn by hand; the kit is for anything a second place uses or is likely to use (user,
  2026-10-16). Its colours still come from ui_colors.h and it still measures once.
- **Generic pieces go into the kit from their first use.** A button, field, list, popup or dialog design/layout is
  generic: it is built in the kit even when one screen needs it today, because it will be reused (user, 2026-10-16).
  The second-copy trigger is for anything else that turns out to repeat.
- **Extend a control, never fork it.** When a kit control exists but cannot do what is needed, it gains a property (a
  style, role, shape or behaviour) instead of a sibling such as button_round or button_yellow. Each property can have
  its own render path where it must, and everything else is shared (user, 2026-10-16).
- **Find it first.** Before drawing or handling a control, look it up in the kit catalogue below, then grep
  `src/client` for the same draw or behaviour (a `fill_rect` + `draw_outline` well, a scrubber's position maths, a
  list's row hit-test, a lang template with one argument). Use what you find.
- **The second copy is the trigger.** If the draw or behaviour already exists anywhere in `src/client`, whether in
  the kit or in another screen, reuse it. If it lives in a screen, lift it into the kit in the same change. Never
  paste it from a sibling screen or pane. (This replaces the old "fourth screen" threshold.)
- **A new kit piece gets its catalogue row in the same change.** That covers a new `ui_*` file, or any helper a
  second screen can call. A kit piece missing from the catalogue is a review finding. How to add a piece, with the
  entry template: `ui-kit/adding-an-entry.md`.
- **One convention per control kind.** A new kit control follows the kit's existing conventions: activation (press
  or release), field look, scrollbar and popup chrome. If it must differ, change the convention in the kit, once,
  for every control.
- **The kit's one activation rule is release-inside** (HB-0618, 2026-10-16). A pressable that runs an action fires on
  a left RELEASE inside a press that began inside it, and draws its pressed frame while held. That covers the kit
  button, the icon button, the toggle (every checkbox row), the chip, the return pill and the window close X.
  Dragging off before the release cancels. The pointer state is `press_state`, never hand-written hover booleans.
  Selectors (a tab, a segmented choice, a list row, opening a dropdown) still pick on the press, because a pick is
  not an action. Every release reaches every window and, in a dialog, its header, footer and body controls
  wherever it lands; only the control that took the press fires or consumes it, so nothing stays armed.
  `press_state::handle` is the one pointer core (kit_button, icon_button), and the button plays its own click.
  A modal opening cancels what is held beneath it without a release: every held control (pressables, slider
  and scrollbar thumbs, text drag-selects, a window move or resize) has a `cancel_press()`, a dialog forwards its
  own in `cancel_page_press()`, and the in-game screen's chat block and NPC bar let go through the manager's
  `set_on_modal_opened`. A new held control gets its `cancel_press()` and its owner's call in the same change.

Why (the dev-22 audit, 2026-10-16): eight kit widgets added on that branch (HB-0560: `ui_dropdown`, `press_state`,
`ui_badges`, `icon_button`, `message_input`, `return_pill`, `ui_conversation`, plus `tooltip_style`) never reached
this file. Later work (the Social tab, mail) could not find them and wrote its own. The audit found:
- four scrollbars, three list popups, four tooltip boxes and four item wells;
- five plain-text wrap caches and four lang one-argument formatters;
- a text area that re-implements half of `text_box`;
- two click rules in one window;
- one pane copied into its sibling.

All of these passed twelve correctness reviews that had no kit check.

### Kit catalogue

What exists, by job. Reach for these before writing a draw. Keep the table current: a new piece adds its row, and
its entry file (`ui-kit/adding-an-entry.md`). The last column is the entry to read for the API, an example and the
gotchas.

| Job | Piece | Where | Entry |
|---|---|---|---|
| Text button (kit art, role, size = its frame, disabled, pressed, release-inside, its click, latched / focused looks) | `kit_button` (`place`, `set_latched`, `set_focused`, `place_centred_pair`, `pair_width`, `place_centred_row`, `row_width`, `unplace`); the draw underneath is `draw_kit_button` | `content_box.h` | [buttons](ui-kit/buttons.md) |
| Icon-only button (the kit_button pointer convention, its own icon look) | `icon_button`, `icon_button_dialog_font` | `ui_icon_button.h` | [buttons](ui-kit/buttons.md) |
| Hover / armed / fire state for any pressable, and its one event convention | `press_state` (`handle`) | `ui_press_state.h` | [buttons](ui-kit/buttons.md) |
| Panels, titles, plates, slice compositing | `draw_content_box`, `draw_content_box_title`, `draw_standalone_title_plate`, `draw_three_slice_h`, `draw_nine_slice`, `draw_eight_slice` | `content_box.h` | [panels-and-titles](ui-kit/panels-and-titles.md) |
| Rounded shapes, pills, callouts, pie sweeps, the radii, borders | `fill_rounded_rect`, `stroke_rounded_rect_crisp`, `draw_pill_frame`, `draw_callout`, `fill_pie_sweep`, `ui_corner_radius_*`, `kit_border_px` | `content_box.h` | [shapes-and-borders](ui-kit/shapes-and-borders.md) |
| Hover hint tooltip and its marker | `draw_hint_tooltip`, `draw_hint_marker`, `hover_dwell` | `content_box.h` (`draw_hint_tooltip`), `settings_controls.h` (`hover_dwell`) | [tooltips](ui-kit/tooltips.md) |
| Tooltip chrome and inks | `tooltip_style::draw_box` (backing, optional header band, border), `tooltip_style::draw_divider` (the section rule); inks `ui_colors::tooltip_*` | `tooltip_style.h`, `ui_colors.h` | [tooltips](ui-kit/tooltips.md) |
| Toggle, slider, segmented control, settings dropdown, tab strip (with badges), checkbox, field box | `toggle`, `slider`, `segmented_control`, `dropdown`, `tab_strip`, `draw_checkbox`, `draw_field_box` | `ui_controls.h` (`draw_checkbox` in `content_box.h`) | [toggles-sliders-and-choices](ui-kit/toggles-sliders-and-choices.md) |
| Settings row (heading walk, label, hint marker, control layout and draw, hint area, scroll height; label widths once per bake) | `settings_row_painter` (`walk`, `height`, `layout_row`, `hint_area`, `draw_row`, `bind_rows`), `settings_row_style`, `settings_row_view`, `settings_row_fonts` | `settings_controls.h` | [toggles-sliders-and-choices](ui-kit/toggles-sliders-and-choices.md) |
| Settings row whose control is a kit button (a binding, an action) | `settings_row_view::button`, `button_label`, `button_sheet` | `settings_controls.h` | [toggles-sliders-and-choices](ui-kit/toggles-sliders-and-choices.md) |
| Scrolling viewport (baked rail and thumb) | `scroll_view` | `ui_controls.h` | [scrolling](ui-kit/scrolling.md) |
| A scrollbar thumb's rect (every scrollbar: scroll_view, list popup, chat overlay) | `scroll_thumb_rect` | `ui_controls.h` | [scrolling](ui-kit/scrolling.md) |
| Thin flat scrubber (list popup, chat overlay) | `draw_scrubber`, `scrubber_geometry` | `ui_controls.h` | [scrolling](ui-kit/scrolling.md) |
| Linear fade to clear (scrims, edge shades) | `fill_fade`, `fade_toward` | `ui_controls.h` | [scrolling](ui-kit/scrolling.md) |
| List popup (palette, emoji, completions, the settings dropdown's open list): chrome, selection, scrollbar, rows, divider, no-match notice | `list_popup_rows`, `draw_list_popup_panel` / `_selection` / `_scrollbar` / `_divider`, `layout_list_popup_notice` / `draw_list_popup_notice`, `list_popup_metrics`, `list_popup_anchor` | `ui_list_popup.h` | [list-popups](ui-kit/list-popups.md) |
| Section headings, row stacks, titled section box | `draw_section_header`, `draw_titled_section`, `section_band_walk` | `ui_layout.h` | [layout-pieces](ui-kit/layout-pieces.md) |
| Selectable rows (hover, selection, keys, washes) | `row_list`, `draw_row_wash` | `ui_layout.h` | [layout-pieces](ui-kit/layout-pieces.md) |
| Two bordered panes with scrolling | `two_pane` (`column_width`), `compact_pane_gutter` | `ui_layout.h` | [layout-pieces](ui-kit/layout-pieces.md) |
| Item well (empty, filled, hot, locked; accent rim) | `draw_item_slot` | `ui_layout.h` | [layout-pieces](ui-kit/layout-pieces.md) |
| Item card in a list (icon, localized name cut with "...", type line; the owner draws the right side), and an item icon fitted into any box | `item_row` (`draw` with row wash / owner second line / name ink, `text_x`, `text_top`, `second_line_top`, `inner_right`, `subtitle`), `draw_item_row_icon` | `ui_item_row.h` | [layout-pieces](ui-kit/layout-pieces.md) |
| Flat filled box with a 1px rim (pane, card, art frame) | `draw_pane_box` | `ui_layout.h` | [layout-pieces](ui-kit/layout-pieces.md) |
| The rule above a window's footer band | `draw_footer_rule`, `footer_rule_thickness` | `ui_layout.h` | [layout-pieces](ui-kit/layout-pieces.md) |
| Progress bar | `measure_progress_bar`, `measure_labelled_progress_bar`, `labelled_progress_bar_height`, `draw_progress_bar` | `ui_layout.h` | [progress-bar](ui-kit/progress-bar.md) |
| Unread badge, chips, presence dot | `draw_unread_badge`, `draw_chip`, `toggle_chip`, `draw_presence_dot` | `ui_badges.h` | [badges-and-chips](ui-kit/badges-and-chips.md) |
| -/+ or arrow stepper (release-inside single step, optional middle-hold repeat; `flank` / `place_around` seat the studs round a field) | `kit_stepper` | `ui_stepper.h` | [buttons](ui-kit/buttons.md) |
| Count field: a digits-only box between -/+ studs, one clamped number (quantity picker, cooking count); the same box read-only | `count_stepper` (`set_range`, `value`, `set_value`, `commit`, `place`, `handle_event`, `handle_key`, `focus` / `release_focus`), `draw_count_readout` | `ui_count_stepper.h` | [buttons](ui-kit/buttons.md#count_stepper-a-number-field-between---studs-hb-0672) |
| Edit core (value, caret, selection, blink, word stops, caps, input filter, insert / erase) and the field placeholder | `edit_core`, `input_filter`, `field_placeholder` | `ui_edit_core.h` | [text-fields](ui-kit/text-fields.md) |
| Single-line text field, and a tab-ordered group of them; a digits-only field's number and capacity | `text_box` (`set_placeholder`, `number_value`, `digit_capacity`), `text_box_group` | `text_box.h` | [text-fields](ui-kit/text-fields.md) |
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
| Formatted text, wrap, measure | `rich_text::make` / `layout` / `draw` / `paragraph` (`laid`), `draw_centred_in`, `unwrapped_width` | `rich_text.h` | [rich-text](ui-kit/rich-text.md) |
| A lang template with arguments (`{}` in order, `{N}` by index) | `lang::format`, `lang::fill` | `lang.h` | [rich-text](ui-kit/rich-text.md) |
| Typewriter reveal timing (NPC dialogue) | `ui_typewriter` | `ui_typewriter.h` | [rich-text](ui-kit/rich-text.md) |
| Measure-once memo: a text-derived value (width, fitted cut, laid row) per face bake; one cached measurement's bake stamp | `text_memo<T>`, `face_stamp`, `font::generation()` | `ui_text_memo.h`, `font.h` | [colours-fonts-and-icons](ui-kit/colours-fonts-and-icons.md) |
| Scaled lengths, pixel rounding, alpha strength | `scaled_length`, `scaled_offset`, `round_px`, `with_alpha` | `ui_math.h` | [colours-fonts-and-icons](ui-kit/colours-fonts-and-icons.md) |
| Status notices | `status_feed::push` | `status_feed.h` (HB-0480) | [status-feed](ui-kit/status-feed.md) |
| Glyph icons (baked set) | `ui_icons::*` | `ui_icons.h` | [colours-fonts-and-icons](ui-kit/colours-fonts-and-icons.md) |
| Colours (neutral names + semantic aliases, `at_alpha`) | `ui_colors::*` | `ui_colors.h` | [colours-fonts-and-icons](ui-kit/colours-fonts-and-icons.md) |

The file column was checked against the headers on 2026-10-16 (the earlier audit's column had `hover_dwell` under
`content_box.h`; it is in `settings_controls.h`). Check it again when a row is next touched. Adding a piece, and the
entry skeleton: [adding-an-entry](ui-kit/adding-an-entry.md).

### Resizing art is done ON THE ASSET, not in code

Moved to `ui-kit/art-on-the-asset.md`, together with the next two headings. Read it before touching, scaling,
slicing or deriving anything from sprite art. The rule in one line: the frames themselves must become the new
size; never add render-time draw scaling to resize art unless explicitly asked (binding user rule). The
resolution-dependent exception (user, 2026-09-07: art that scales with a bar, panel or window keeps a dense source
and is scaled in-game) and **How art is scaled** (user rule, 2026-10-03: nearest neighbour or a high-sharpness
resample, never plain linear; `// scale-ok: <why>` marks an exception) are in the same entry.

### Slicing art is baked too - no client-side slicing

Moved to `ui-kit/art-on-the-asset.md`. Read it before drawing a 3-slice or 9-slice widget: slices are baked as
frames in the pak, composited (corners placed, fills tiled with `draw_tiled`, never stretched) and never cut in
client code (binding user rule).

### A derived bake MUST report its cost (binding user rule, 2026-07-28)

Moved to `ui-kit/art-on-the-asset.md`. Read it before adding any runtime pass that derives data from sprite art
(a mask, a shadow band, a normal map, an atlas). It must report input megapixels, wall time and output bytes at
`log::info`, but only past a named cost threshold (user ruling, 2026-10-07).
