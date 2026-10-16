# reuse & the UI kit (section 14)

_Split out of `.claude/docs/coding_standards.md` to keep lookups cheap. Section numbers are UNCHANGED, so an existing citation like "coding_standards.md sect. 14" still resolves - here. Index + quick reference: `.claude/docs/coding_standards.md`._

## 14. Reuse & the UI Kit

Do not re-implement what the codebase already provides. Before writing UI draw code, reach
for the shared helpers; a copy-pasted draw loop is a defect to be collapsed, not a style
choice. This section codifies the `/simplify` consolidation pass, which removed roughly eight
duplicated button-draw loops, six per-screen font loads, five copies of the title-plate math,
and several screen-local color sets. Reusing the kit is now the standard, not an option.

### Status messages

- **General status messages go to the status feed** (user rule, 2026-10-12): every notice, refusal, pickup,
  progress, cooldown or system status line the client shows is pushed through `status_feed::push(kind, text)`
  (top-centre, flowing upward, coloured by kind). The chat log carries only chat and chat-command error
  replies, and no screen draws its own one-off notice line (HB-0480).

### Text formatting (`rich_text.h`, HB-0481)

One syntax for lang.json templates and (later) chat. Each caller passes the parts it allows (`all_syntax`
for our templates, `no_syntax` for server text); anything not allowed, malformed or unclosed shows as plain
text and never errors.

| Write | Shows |
|---|---|
| `**bold**` | bold (the face's bold, or a synthetic bold) |
| `*italic*` | italic (synthetic slant until an italic face exists) |
| `***both***` | bold and italic |
| `__underline__` | underlined, in the run's colour, under the baseline |
| `~~strike~~` | struck through mid-glyph, in the run's colour |
| `[gold]text[/]` | a named colour (gold, parchment, hint, good, bad, warning, alert, loot, world) |
| `[#ff8000]text[/]` | a hex colour, exactly six digits |
| `[255,128,0]text[/]` | an r,g,b colour, each 0-255 |
| `:smile:` | an emoji from emoji.json |

- Colours nest; `[/]` closes the most recent. A tag counts only when it pairs: `[gold]` with no later `[/]`,
  a lone `[/]`, `[*]`, `[hi]` and `[256,0,0]` stay plain text.
- Styles are independent flags and combine freely: `**bold *both* bold**`, `*__x__*`, `**~~x~~**`.
- `*` / `**` / `__` / `~~` open only with text right after and close only with text right before, so `5 * 3`
  stays plain. Chat (`typed_syntax`) allows all four styles and emoji, never a colour.
- Escapes: `\[`, `\**`, `\*`, `\__`, `\_`, `\~~`, `\~`, `\:` show the character; `\\` shows a backslash. Unspaced markers inside a
  word DO format (`5*3*4` italicises the 3), so write `5\*3\*4` for the literal text (user ruling 2026-10-12:
  escapes, not a word-boundary rule).
- Template arguments (`{}` / `{0}`) are inserted as plain text and never parsed, so a name cannot inject markup.
- Code: `rich_text::make(template, args, faces, width)` once (when the text or width changes), then
  `rich_text::draw(...)` per frame. Draw code never sees markup.

### Shared draw helpers (`content_box.h`)

- **Kit buttons** -> `draw_kit_button(target, buttons_sprite, label_font, area, label, base_frame, hovered, pressed)`.
  It owns the normal/hover/pressed frame selection (`base_frame` + 0/1/2) and the centered,
  shadowed label. Never re-write the "pick the frame by state, draw it, then center the label"
  loop in a screen. It blits the kit frame at its NATIVE size (`content_box.cpp:451`, no stretching) and
  only centres the label on the rect you pass, so **the rect must equal the frame's own size** - query
  `buttons.get_frame(ui_widgets::kit_btn_*_normal).logical_width()/logical_height()` rather than
  trusting the size comments in `asset_ids.h`, which go stale when art is re-baked. References:
  `main_menu_screen::button_rect`, `login_screen::button_rect`.
- **Panel content starts past the frame, plus a gap** - `draw_content_box` insets its interior by the
  border SLICE thickness (the corner frames' `logical_width/height`, `content_box.cpp:141-144`). Lay
  content out from that inset plus a constant gap of about 5px (the user's figure), never by measuring
  padding from the panel's outer rect - content placed that way hugs the frame. There is no helper for
  the inset yet; derive it from the same corner frames.
- **Title on a content-box plate** -> `draw_content_box_title(...)` centers a title on a
  dialog header's label plate; `draw_standalone_title_plate(...)` draws a floating plate above
  a headerless panel. Do not hand-roll the label-rect + `measure_text` + centering math.
- **Segmented control** -> `segmented_control` (`ui_controls.h`, HB-0396): one bordered field split into adjacent
  option buttons, the selected one filled (`segment_selected_fill`), 1px dividers, labels in the kit button face,
  measured once and clipped to their own segment. A settings row gets it on both Settings surfaces by declaring
  `kind::segmented` with an options list in `settings_catalog`. The field box itself is the shared
  `draw_field_box` (also behind dropdowns). The user's spec for strength settings (2026-10-07): "a rectangle with
  internal buttons for 0%, 10%, 25%, 50%, 75%, 100%".

### Layout pieces (`ui_layout.h`, HB-0459)

- **Section headings** -> `draw_section_header(target, face, text, x, y, width, metrics, section_ink)`: the heading in
  `ui_colors::section_heading` (pale parchment over gold rows), a 1px `section_rule` under it, `section_metrics` giving
  the band, gap above, rule gap and row indent. `section_band_walk` places a row stack with a heading wherever the
  section changes; both Settings surfaces lay out and draw through it (plain ink in-game, `shadowed` on the front end).
- **Selectable rows** -> `row_list`: items of one height (`set_item_height(h, gap_above)`), optional group headings
  (`add_header`, drawn with the section-heading style), laid into a scroll viewport with `layout(viewport, top_y,
  item_width)`. It owns `item_rect` / `item_visible` / `item_at`, hover (`track_hover`), a selected item, optional
  Up/Down/Home/End keys (`handle_key`) and `draw_washes` (`draw_row_wash` with `ui_colors::row_hover` /
  `row_selected`). The owner draws item content. Users: the spell book (book + dev pages; the armed spell is keyed by
  spell, so it passes its own state to `draw_row_wash`) and the shop's Buy / Sell cards (geometry + hover; a card's
  hover is its border, not a wash).
- **Two panes** -> `two_pane`: one rect split by `two_pane_style` (`split_percent`, `gutter`, `viewport_inset`) into two
  bordered boxes (`ui_colors::pane_fill` / `pane_border`), each optionally owning a `scroll_view` (`set_scrollable`,
  `begin` / `end`, `handle_event`, `update`). The character sheet's two stat columns use it.
- **Progress bar** -> `measure_progress_bar(row, size, readout_font)` once, then `draw_progress_bar(target, layout,
  fraction, palette, readout_font, sub_fraction)`. Rounded (radius half the height), drawn from primitives: track,
  1px rim, a top-to-bottom shaded fill with a faint top highlight, an optional right-aligned `NN%` readout and, on
  `thick` only, a pale sub-progress line along the bottom. Sizes thin / normal / thick are 2 / 3 / 5 logical px (the
  3 / 6 / 11 px mockup at the 1440p / UI 150% target, ~0.45 logical per mockup px, floored at 2). `mastery_bar_palette`
  takes the `ui_colors::mastery_bar_*` shades; another bar passes its own `progress_bar_palette`.
- **Lock glyph** -> `ui_icons::lock` (Material "lock", 0xE897), baked, for locked list entries.

### Every popup has a button (user rule, 2026-10-03)

> "all popup dialogs need to have an OK or some kind of button, not "esc to do action" type of thing. Escape should
> be an option, and any action button requested by the user should be boldened to represent an action the user should
> take. But when disconnected or unable to login, a button would be nice along side the ESC key"

- Every popup (confirmations, notices, errors, the disconnect and login-failure messages) carries at least one
  clickable kit button (`draw_kit_button`; the overload taking `screen_context::general_button_faces()` / `dialog_button_faces()` and a `kit_button_role` picks the bold face for the primary action). A "press Esc to ..." prompt is never the only way out.
- Esc stays as a keyboard alternative: it does what the dismiss / cancel button does.
- The button for the action the popup asks the user to take (OK, Confirm, Buy, Reconnect) has a **bold** label;
  secondary buttons (Cancel, Close) keep the regular label face.
- **Waiting popups get their Cancel late** (user rule, 2026-10-03: "The button should only show when N seconds have
  passed and allows the player to cancel, returning to the character screen or login screen. Further more, any
  "waiting for..." screen should only have a button after N seconds, as a standard rule."). A busy / "waiting for" /
  "entering" popup shows no button at first; after one shared, named delay it shows a Cancel that returns to the
  screen the wait started from (character select or login). The delay is one constant (5 s, user 2026-10-03), never per-popup literals.
- Hook P1 (log-only, `.claude/hooks/RULES.md` sect. 29) flags a popup-shaped `src/client` file with no button draw
  (P1d) and an Esc/any-key prompt lang key (P1k); `// popup-ok: <why>` marks a file that only looks like a popup.
- **Popups sit dead centre of the window** (user rule, 2026-10-05: "all popup/alert dialogs should sit in the exact
  center of the width and height of the window, regardless of UI content unless with reason, which no popups
  currently do today."). Centre on the whole window's width AND height, never on the view above the HUD band or
  the 640x480 classic view; the HUD, action bar and open windows do not shift it. An exception needs a stated reason
  in a comment at the placement call (none exists today). Placement goes through `dialog::center_in_window`; a popup
  says so with `is_popup()` and the dialog manager keeps it centred. Hook P2 (log-only, `.claude/hooks/RULES.md`
  sect. 30) flags view-height placement and hand-rolled centring in a popup; `// centre-ok: <why>` marks an exception.

### Shared resources

- **Colors live in `ui_colors.h`** - `button_label`, `button_label_shadow`, `title_on_label`,
  `dialog_good`, `dialog_bad`, the panel inks, and so on. Reference them; never redeclare a
  color literal inside a screen `.cpp`. A new shared shade goes in `ui_colors.h`, once.
- **Fonts come from `screen_context`** - `font_regular`, `font_bold`, `font_title`, `font_combat`,
  `font_label`, `font_icon` (and the `dialog_font_*` set at dialog density). They are pinned
  `font_cache` entries, baked once per process and rebaked in place on rescale. Never load a
  per-screen font (no screen-local `m_label_font` and its rescale plumbing). A size no pinned
  binding covers is asked for through `ctx.fonts` (the cache), never resampled from a near one.
- **Panel and dialog titles use `font_title`** (avqest), not the body face - `draw_content_box_title`
  and `draw_standalone_title_plate` take it explicitly, and `draw_content_box_header1_title`
  resolves it itself from the cache.

### Measure once, draw many

Static layout - text metrics, auto-sized panels, button rectangles that never change for a
screen's lifetime - is computed in the constructor and cached. `render()` only draws; it does
not re-measure every frame. (`exit_screen` is the reference: it measures its farewell block
and panel once in the constructor.)

### Before writing UI, and when a helper is missing (revised 2026-10-16)

- **Find it first.** Before drawing or handling a control, look it up in the kit catalogue below, then grep
  `src/client` for the same draw or behaviour (a `fill_rect` + `draw_outline` well, a scrubber's position maths, a
  list's row hit-test, a lang template with one argument). Use what you find.
- **The second copy is the trigger.** If the draw or behaviour already exists anywhere in `src/client`, whether in
  the kit or in another screen, reuse it. If it lives in a screen, lift it into the kit in the same change. Never
  paste it from a sibling screen or pane. (This replaces the old "fourth screen" threshold.)
- **A new kit piece gets its catalogue row in the same change.** That covers a new `ui_*` file, or any helper a
  second screen can call. A kit piece missing from the catalogue is a review finding.
- **One convention per control kind.** A new kit control follows the kit's existing conventions: activation (press
  or release), field look, scrollbar and popup chrome. If it must differ, change the convention in the kit, once,
  for every control.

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

What exists, by job. Reach for these before writing a draw. Keep the table current: a new piece adds its row.

| Job | Piece | Where |
|---|---|---|
| Buttons (kit art, roles, bold primary) | `draw_kit_button` | `content_box.h` |
| Icon-only button | `icon_button` | `ui_icon_button.h` |
| Hover / armed / fire state for any pressable | `press_state` | `ui_press_state.h` |
| Panels, titles, plates | `draw_content_box`, `draw_content_box_title`, `draw_standalone_title_plate` | `content_box.h` |
| Rounded shapes, the three radii, borders | `fill_rounded_rect`, `stroke_rounded_rect_crisp`, `ui_corner_radius_*`, `kit_border_px` | `content_box.h` |
| Hover hint tooltip | `draw_hint_tooltip`, `hover_dwell` | `content_box.h` |
| Tooltip chrome and inks | `tooltip_style` | `tooltip_style.h` |
| Toggle, slider, segmented control, settings dropdown, tab strip (with badges), checkbox, field box | `toggle`, `slider`, `segmented_control`, `dropdown`, `tab_strip`, `draw_checkbox`, `draw_field_box` | `ui_controls.h` |
| Scrolling viewport (baked rail and thumb) | `scroll_view` | `ui_controls.h` |
| List popup from an input (palette, emoji, completions) | `draw_dropdown_panel`, `dropdown_metrics`, `dropdown_anchor` | `ui_dropdown.h` |
| Section headings, row stacks | `draw_section_header`, `section_band_walk` | `ui_layout.h` |
| Selectable rows (hover, selection, keys, washes) | `row_list`, `draw_row_wash` | `ui_layout.h` |
| Two bordered panes with scrolling | `two_pane` | `ui_layout.h` |
| Progress bar | `measure_progress_bar`, `draw_progress_bar` | `ui_layout.h` |
| Unread badge, chips, presence dot | `draw_unread_badge`, `draw_chip`, presence dot | `ui_badges.h` |
| Single-line text field | `text_box` | `text_box.h` |
| Multi-line text field | `text_area` | `ui_text_area.h` |
| Text field with a send button and placeholder | `message_input` | `ui_message_input.h` |
| Shared editing interface (emoji picker target) | `editable_text` | `ui_editable_text.h` |
| Emoji picker, command palette | `emoji_picker`, `command_palette` | `ui_emoji_picker.h`, `ui_command_palette.h` |
| Chat bubbles | `ui_conversation` | `ui_conversation.h` |
| "Back to newest" pill | `return_pill` | `ui_return_pill.h` |
| Resize grip | `draw_resize_grip`, `resize_drag` | `ui_resize_grip.h` |
| Yes / No popup | `yes_no_dialog` | `yes_no_dialog.h` |
| Formatted text, wrap, measure | `rich_text::make` / `layout` / `draw` / `paragraph` | `rich_text.h` |
| Status notices | `status_feed::push` | the status feed (HB-0480) |
| Glyph icons (baked set) | `ui_icons::*` | `ui_icons.h` |
| Colours | `ui_colors::*` | `ui_colors.h` |

The file column was taken from the audit and should be checked when a row is next touched.

### Resizing art is done ON THE ASSET, not in code

To make a sprite / panel / widget bigger or smaller, **the frames themselves must become the new
size**, so the draw code - which derives all geometry from the frame sizes - follows automatically.

> **The baker this rule was written for no longer exists.** `assetc` and its successor `assetpack` are
> both retired to `working/reference/historical/projects/`, and the HBA Workbench has no resize tool (its
> `replace_frame` is size-locked). There is currently **no supported way to re-bake art at a new
> size** - if a task needs one, ask the user rather than inventing a path. See `.claude/docs/assets.md`
> §4. The prohibition below still stands regardless.

Do **not** add render-time draw scaling (a `draw_scaled` pass, a
`chrome_scale` factor, new `*_scaled` sprite methods) to resize art. The only thing code may adjust
after a re-bake is an absolute-pixel layout offset that needs to re-seat the resized art - that is
positioning, not scaling. Reach for in-code scaling ONLY when explicitly asked for it. (Binding
user rule.)

**The resolution-dependent exception (user, 2026-09-07).** The rule assumes ONE target draw size. Where
an element's draw size is not fixed - it scales with a bar, a panel or the window resolution - the
user's reasoning inverts it:

> "If we keep the asset 75% of the original size, we can scale in-game manually to preserve it's
> quality, so when we scale up/down with the action bar scaling, we can keep quality without having
> to do too much."

Baking to today's slot size would force an UPSCALE whenever the bar grows, which is the quality loss the
rule exists to prevent; a high-resolution source downsampled to the current slot stays crisp at every
scale. So for resolution-scaled UI, art kept near its source resolution and scaled at draw time is not a
violation. The user corrected one misreading the same day: "75% downscale" means reduce BY 75% (a quarter
remains), not keep 75%. Concrete case: the status-effect icon row, drawn with `draw_scaled`
(`status_icon_bar.cpp:225,228`) into slots that follow the action-bar scale. To tell which applies, ask
whether the element has a single fixed draw size: fixed -> bake at it; scales with something -> keep the
art high and scale down. When unsure, ask. (The re-bake at a new size still has no supported path, per
the note above.)

**How art is scaled (user rule, 2026-10-03):** "no art scaling without using nearest neighbor or a high
sharpness upscale/reduction to ensure quality". Whether art is scaled offline or at draw time, the
filter is nearest neighbour or a high-sharpness resample (Lanczos-class); plain bilinear/box filtering
is not acceptable. The UI is authored for 1440p at 150% scale (`working/UI Assets/index.md`, HB-0291). Hook A1
(log-only, `.claude/hooks/RULES.md` sect. 28) flags violations; `// scale-ok: <why>` marks a deliberate exception.

### Slicing art is baked too - no client-side slicing

9-slice / 3-slice widget art (panels, tabs, scrollbars) is baked as **individual slice frames
(rectangles) in the pak**, exactly like the content-box slices live under the ui_kit sprite. Slice
art is authored **9-patch style**: 1px **fully-transparent guide rows/columns** mark the slice
boundaries. The recipe declares `"slice": "horizontal" | "vertical" | "grid"` and the baker (assetc, now retired - see the note above) read the
guides - dropping the guide lines and emitting one frame per opaque span (left..right / top..bottom /
row-major). A fill piece therefore never carries the empty guide pixels, which would otherwise tile as
gaps. Do NOT hand-author fixed-inset crop rectangles for slice art; let the guides drive it. The
widget then COMPOSITES the baked slices at draw time: blit the corner frames
(position only) and **TILE the fill pieces** (the 3-slice middle, the 9-slice edges + center) with
`draw_tiled` - tiling repeats the texture at native scale; **never stretch the fills** (it loses
texture quality), the way `draw_content_box` already tiles its header parchment. Do **not** slice an
image in client code (no runtime sub-rect extraction, no `draw_region`). The slices live in the pak
under their sprite as rectangles; the code only positions, blits, and tiles whole frames. (Binding
user rule.)

### A derived bake MUST report its cost (binding user rule, 2026-07-28)

Any pass that DERIVES data from sprite art at runtime - a light mask, a shadow band, a normal or depth
map, an atlas built from frames - has to **measure and report what it cost**, per asset and in total, at
`log::info`. **Report only when costly** (user ruling, 2026-10-07): the report fires when a bake crosses a named
`constexpr` cost threshold (time, and memory where measured), so a routine bake is silent and a slow or large
one still shows. The figures it carries:

- **input megapixels** (the source area actually scanned or blurred),
- **wall time**,
- **output bytes** (texture and any retained CPU buffer).

Three reasons, and the third is the one that bites:

1. **Caching is then a decision, not a guess.** Whether a bake is worth persisting to disk depends
   entirely on what it costs; without the number the argument is vibes. The light-mask bake measured
   ~60 ms/Mpx release and ~300 ms/Mpx debug, which is what let the caching question be settled by
   arithmetic rather than opinion.
2. **Where the cost lands matters as much as its size.** The same 220 ms is nothing once per process at a
   loading screen and painful on every world entry. The number has to be attributable to a phase.
3. **Bake cost regresses silently.** Nothing fails, nothing warns - a widened blur or a lowered threshold
   just makes loading slower, and it is attributed to "the game got bigger" months later. A logged
   per-asset cost makes the regression visible in the run that caused it.

The existing counter-example is `shadow_caster::build`, which bakes a shadow band per (sheet, frame) from
sprite alpha and memoizes it, reporting nothing. New bakes should not copy that; it predates the rule.

Do NOT make this a debug-only measurement. It is `log::info` in every build, because the interesting
number is the one on a player's machine, not a developer's.
