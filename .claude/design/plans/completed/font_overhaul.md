# font overhaul - every text display mapped to the locked lineup (BUILT: HB-0275 done 2026-10-04; plan as written 2026-10-01)

_Ticket HB-0275, branch `dev-08-fonts-and-config`. Scoped 2026-10-01 by the client agent, read-only: as written then, nothing
below was built; HB-0275 has since shipped. Source of truth for the 1999 side: `working/fonts/font_usage.md` (gitignored) and
`working/fonts/font_comparer/` (lineup, evidence, sheets). What is built today: `decisions/fonts-and-text.md`._

_Size assessment (2026-10-01, documentation_standards sect. 1): KEPT WHOLE - a plan read start to finish
before a phase is dispatched; the mapping table, the risks and the phases all cite each other's row ids._

_Citations name the function; a line number in parentheses is a snapshot as of 2026-10-01
(documentation_standards sect. 9)._

## Contents

0. Decisions already made, and two unit traps
1. Inventory: the six faces today and every draw site
2. Mapping: our displays -> 1999 display -> lineup role -> today -> proposed
3. What changes in code and assets
4. Risks
5. Phases
6. Open questions for the user

---

## 0. Decisions already made, and two unit traps

User decisions (ticket HB-0275, 2026-10-01):

- Every display maps to a locked lineup, rendered SMOOTH (antialiased through stb_truetype, as today). No
  pixel-snapped reproduction of the 1999 sprites. "Some differences will be expected."
- The original decides WHICH font goes WHERE and ROUGHLY how big. It is not a pixel target.

| Role | 1999 font | Locked face | Licence | File |
|---|---|---|---|---|
| FONT1 ("fancy") | `sprfonts.pak` #0 | Black Chancery | public domain | already shipped, `fonts/black_chancery.ttf` |
| Overhead combat text, large / medium | SPRFONTS2 types 0 / 1 | Niramit Bold | OFL 1.1 | `working/fonts/niramit_bold.ttf` (89,456 B) |
| Small overlay text | SPRFONTS2 type 2 | Gulim | OFL 1.1 | `working/fonts/gulim.ttf` (4,718,604 B) |
| Gauge digits | SprNum | Open Sans Bold | OFL 1.1 | already shipped, `fonts/open_sans_bold.ttf` |
| General UI | GDI Tahoma, 16 px cell | Wine Tahoma + Wine Tahoma Bold | LGPL 2.1 | `working/fonts/wine_tahoma.ttf` (143,884 B), `wine_tahomabd.ttf` (137,836 B) |

**Unit trap 1: our "height" is not an em size.** `font_cache`'s `logical_height` is stb's pixel height
(`stbtt_ScaleForPixelHeight`: hhea ascent minus descent). The comparer's evidence is in EM (ppem). The ratio
differs per face, measured from each file's hhea table:

| Face | height / em | 1999 size (em, from `font_comparer`) | Same size as OUR logical height |
|---|---|---|---|
| Black Chancery | 1.250 | 17 | 21.25 |
| Niramit Bold | 1.300 | ~13.7 to 13.9 (Century Gothic Bold; 15 px sprite cell) | ~18 |
| Gulim | 1.000 | ~9.6 (8 px caps; 11 px cell) | ~10 |
| Open Sans Bold | 1.362 | 11 (Trebuchet MS Bold; 8 px digit cell) | ~15 |
| Wine Tahoma | 1.207 | 13 (GDI `CreateFont(16)`: a 16 px CELL) | 16.0 exactly |
| Open Sans (today's body) | 1.362 | - | - |

So "Tahoma 13" (em) and "Tahoma 16" (our height) are the SAME size. Every size in this plan is OUR logical
height unless it says "em".

**Unit trap 2: UI scale does not go to 2.** `graphics_settings.h`: the dialog UI scale is 0.5 to 1.5 in 0.25
steps and draws at `x 0.75` (`ui_scale_reference`); the action bar is 0.5 to 1.5 and draws at `x 0.95`. "UI
scale 1 and 2" in the brief is verified here as **100% and 150%** (plus 50% as the small-size stress case).

---

## 1. Inventory: the six faces today and every draw site

### 1.1 Faces (`font_cache.h`, `face_files`, in `font_face` order)

| `font_face` | Archive entry | Kind | Bake |
|---|---|---|---|
| `body` | `fonts/open_sans.ttf` | text | ASCII 32..126, `stbtt_BakeFontBitmap` |
| `body_bold` | `fonts/open_sans_bold.ttf` | text | same |
| `icons` | `fonts/material_icons_outlined.ttf` | sparse icon | listed codepoints, `stbtt_PackFontRanges` |
| `emoji` | `fonts/noto_emoji_colr.ttf` | sparse emoji | listed codepoints, `colr_truetype` |
| `title` | `fonts/avqest.ttf` | text | ASCII |
| `damage` | `fonts/black_chancery.ttf` | text | ASCII |

A text face bakes 95 glyphs, no kerning (`font.cpp` never calls `stbtt_GetCodepointKernAdvance`), no hinting
(stb has none), no oversampling. Atlas = `512 x 256 x ceil(device_px / 40)^2`, RGBA: **512 KiB up to 40 device
px, 2 MiB up to 80, 4.5 MiB up to 120** (`font.h` `base_atlas_*`).

### 1.2 Pinned bindings (`helbreath_game.cpp`; heights in `helbreath_game.h`)

`helbreath_game::pin_fonts` runs once per density (screen, dialog):

| `screen_context` member | Face | Logical height | Density |
|---|---|---|---|
| `font_regular` / `dialog_font_regular` | body | 14 (`body_text_height`) | screen / dialog |
| `font_bold` / `dialog_font_bold` | body_bold | 14 | screen / dialog |
| `font_label` / `dialog_font_label` | body | 11 (`label_text_height`) | screen / dialog |
| `font_icon` / `dialog_font_icon` | icons | 9 (`icon_height`) | screen / dialog |
| `font_title` / `dialog_font_title` | title (avqest) | 20 (`title_text_height`) | screen / dialog |
| `font_damage` | damage (black_chancery) | 20 (`damage_text_height`) | screen only (`initialize`, line 94) |
| `font_emoji` | emoji | `emoji_store::emoji_face_height` | screen only (line 95) |

### 1.3 Lazy requests (`fonts.at(face, height, draw_scale)`)

| Site | Face | Height x scale |
|---|---|---|
| `draw_content_box_header1_title` (`content_box.cpp` 370, 380) | title | `title_height` x scope scale (x shrink-to-fit) |
| `spell_book_dialog` layout + rows (59, 308-311) | damage 19 (`name_face_height`), title 14 (`mana_face_height`) | x UI scale |
| `spell_book_dialog` tooltip (827) via `tooltip_style::bind_fonts` | damage 14 x 1.60; body 14 x stat/desc scale | x overlay scale |
| `inventory_panel::render_item_tooltip` (37), `status_icon_bar` tooltip (334) | body_bold 14 x 1.025; body 14 x 0.925 / 0.90 | x overlay scale |
| `tooltip_style::bind_fonts` (`tooltip_style.cpp` 19-23) | body 14 | stat and desc rows |
| `inventory_dialog` stack count (134) | body 11 | effective UI scale x `stack_count_font_scale` |
| `shop_dialog` drag-to-sell cue (849) | body_bold 14 | effective UI scale x `sell_overlay_text_scale` |
| `chat_overlay::faces` (164-170) | body 11, body 9 (`chat_chip_face_height`), emoji | x `m_font_scale` (chat scale) |
| `say_bubbles::draw_face_for` (130) | body 11 (speech) or damage 20 (cast shout) | x glyph scale (zoom steps) |
| `in_game_screen::draw_ground_item_labels` (4399) | body 14 | x world scale |
| `in_game_screen::draw_entity_overlays` nameplate (4517) | body 14 | x `(14 - 3) / 14` x world scale |
| `in_game_screen::draw_entity_overlays` damage numbers (4611) | `readout_style.face` | x value scale x world scale |
| `in_game_screen::draw_hud_number` (6637) | body 14 | x `px / 14` x snapped action-bar scale |
| `settings_screen` debug probe (947) | emoji | pinned size |

### 1.4 Draw-site groups

**Front end (screen density)**

- `login_screen`: fields `font_regular` (62, 64); status overlay (66); title `font_title` (352, 354); body
  (356); kit buttons `font_label` (382).
- `account_create_screen`: four fields `font_regular` (40-43); overlay (44); title (207, 209); body (211);
  buttons (230).
- `character_select_screen`: three password fields (99-101); overlay (102); delete / password prompt titles
  (603, 607, 648, 652) and bodies (606, 651); buttons (634, 687, 797); character card name `font_bold` +
  sub-line `font_label` (697, 698); standalone title plate (764).
- `character_create_screen`: name field (54); overlay (55); body and line metrics (155, 280, 451, 490, 522,
  633); title plate (525); preset and action buttons `font_label` (604, 619).
- `main_menu_screen`: buttons `font_label` (261); version footer `font_regular`, `draw_text_scaled` (272-282).
- `loading_screen`: status and version `font_regular` (91-98).
- `exit_screen`: farewell block `font_regular`, measured once in the constructor (38, 92).
- `overlay` (the connect / login-result / waiting box used by all four account screens): title
  `m_title_font` (98, 104), wrapped body and hint `m_body_font` (23, 111-138).
- `settings_screen` (front-end settings): rows `font_regular` (309, 335, 416, 576, 884); hint marker
  `font_icon` (310, 397); hint tooltip (409); buttons `font_label` (380, 582, 890); title plate `font_title`
  (888); UI-scale preview `dialog_font_regular` / `dialog_font_title` (592-601); debug probes `font_label`,
  emoji, icons (941-961).

**In-game dialogs (dialog density)**

- `dialog` base: title `dialog_font_title` (202, 221, 232) and the header1 variant through the cache; tab
  strip `dialog_font_label` (298, 299, 352, 649); settings confirm body + buttons (1320-1337).
- `settings_dialog`: tabs (54); rows `dialog_font_regular` (309, 465, 513, 564, 716); hint marker
  `dialog_font_icon` (353, 362); hint tooltip (557); buttons (697, 699, 719).
- `character_sheet_dialog`: `dialog_font_label` (170, 480, 562, 707, 716), name `dialog_font_bold` (479),
  banner metrics (635, 636), button (598).
- `shop_dialog`: `dialog_font_label` rows, filters, dropdowns (54, 65, 91, 378-469, 617, 664, 698, 782, 812,
  831); search field `dialog_font_regular` (197); item name and headings `dialog_font_bold` (616, 683, 794);
  sell cue (849).
- `shop_confirm_dialog` (35-88), `quantity_dialog` (47-115), `drop_confirm_dialog` (30-82),
  `resurrect_offer_dialog` (35-113), `revive_dialog` (45, 54), `connection_lost_dialog` (30-64),
  `entering_dialog` (32), `stat_allocate_dialog` (144-186): body `dialog_font_regular`, hints and kit buttons
  `dialog_font_label`. All measure in their layout functions.
- `spell_book_dialog`: names damage 19, mana title 14 (308-356); element line `dialog_font_label` (61, 312,
  409, 868); empty-state body (277); study toggle and dev buttons (657, 671); circle numerals
  `dialog_font_title` (675-683); tooltip (827-952).
- `inventory_dialog` stack count (134); `inventory_panel` item tooltip (37).
- `bigmap_dialog::draw_header_banner`: `font_bold` at screen density, the window opts out of the UI scale (59).
- Shared controls (`ui_controls.cpp`): `slider::render` (251), `tab_strip` measure / layout / render
  (371-427), `dropdown` (566+), checkbox - all take the caller's label font. `text_box` takes its font at
  construction (`set_font` re-seats it for chat).
- `content_box.cpp`: `draw_kit_button` label (426-428), `draw_content_box_title`,
  `draw_standalone_title_plate`, `draw_hint_tooltip`, `draw_hint_marker`.

**In-game world and HUD (screen density, or outside every scope)**

- Names over heads: `draw_entity_overlays` nameplate, body 14 reduced by `name_font_reduction_pixels` (4497,
  4511-4517); ground item labels (4398-4399).
- Floating combat text: `damage_number_style` (4656) is the ONE place face and size are chosen. Prominent
  (figure >= `damage_number_prominent_threshold` = 12, no label): `font_damage` 20 when
  `graphics.damage_numbers_decorative` (default true), else `font_bold` 14. Everything else (figure < 12, and
  every word label): `font_regular` 14 x `damage_number_low_scale` 0.7 = 9.8. Splash figures x 0.7 again,
  floored at the low size. Drawn in `draw_entity_overlays` (4568-4640) at value scale x world scale.
- Say bubbles: speech `font_label` (body 11), cast shout `font_damage` (20), emoji pinned
  (`say_bubbles::face_for`, `draw_face_for`, 123-138, 335).
- HUD gauge text, all through `draw_hud_number` (6622) on `font_face::body`: HP / MP values at
  `bar_number_px` 12 (10070), EXP value 12 (10162), level badge `hud_level_number_px` 11 (10174), map name +
  coordinates 12 (10190).
- Chat overlay: field `font_label` (115); log, input and chip through `chat_overlay::faces` (164-170).
- NPC dialogue bar: name `font_title` (308, 522, 526), role `font_label` (524), body `font_regular` (306,
  531), buttons `font_label` (319, 565).
- Notices and tips in `in_game_screen::render`: body (9354), ground notice (9978-9985), location banner
  (10000-10001), cursor hover tip (10232-10251).
- Dev readouts: `draw_perf_overlay` (6190), `draw_light_overlay_readout` (6282), `draw_object_id_labels`
  `font_label` (6375), `draw_fps_counter` (6576).

---

## 2. Mapping

Columns: our display -> the 1999 display in `font_usage.md` -> role and the original's size (OUR height
units, section 0) -> today -> proposed. "none" in the 1999 column means the original never had it.

### 2.1 FONT1 role - Black Chancery (original: em 17 = height ~21)

| Id | Our display | 1999 display | Today | Proposed |
|---|---|---|---|---|
| F1 | Spell book spell names | Spellbook names (`DrawDialogBox_Magic`) | damage 19 | Black Chancery 19 (unchanged) |
| F2 | Spell book mana cost | Spellbook mana cost (FONT1) | title (avqest) 14 | Black Chancery 14 - see Q3 (old-style figures) |
| F3 | Spell book circle numerals | none (our footer strip) | title (avqest) 20 | Black Chancery 20 - see Q3 |
| F4 | Spell tooltip name | none (closest: spellbook names) | damage 14 x 1.60 | unchanged |
| F5 | Dialog and panel titles: every `dialog` title, header1 titles, front-end title plates, settings title | none - 1999 titles were painted into the dialog art | title (avqest) 20 | Black Chancery 20: the one display face, and it retires avqest (Q2) |
| F6 | Status overlay title (connecting, login result, waiting, delete character) | Connection and login status box (FONT1) | title (avqest) 20 | Black Chancery 20 |
| F7 | NPC name on the dialogue bar | none (1999 NPC talk had no name line) | title (avqest) 20 | Black Chancery 20 |
| F8 | Overhead spell-cast shout | Spell-cast shout: SPRFONTS2 type 0 in 1999 | damage 20 (spells.md 4.26) | keep Black Chancery 20 - see Q5 |
| F9 | Kit button labels (all screens and dialogs) | Dialog text buttons (FONT1: `Next`, `Cancel`, `Exchange`...) | body 11 | see Q1 - recommended to stay general UI (row G2) |

Not present in our client, so nothing to map: the super-attack counter, the `Level Up!` / `Restart` flash, the
fishing chance, the enchanting tabs, the mob-kill title. When any is built it takes this role.

### 2.2 Overhead combat text - Niramit Bold (original: type 0 and type 1 share a 15 px cell = height ~18; type 1 is the LIGHTER weight, not a smaller size)

| Id | Our display | 1999 display | Today | Proposed |
|---|---|---|---|---|
| N1 | Damage figure, big | `-<n>Pts` at 40+ and criticals, type 0 | no such tier (same as N2) | Niramit Bold 18 - new tier at 40, see Q6 |
| N2 | Damage figure, medium (12 and up) | `-<n>Pts` 12-39, type 1 | damage (Black Chancery) 20, or body_bold 14 with the setting off | Niramit Bold 16 (a size step stands in for the weight step) |
| N3 | Heal figure `+N` | none | same style as damage by amount | follows N1 / N2 / U1 by amount |
| N4 | Word readouts (`Resisted`, miss and the like) | ` * Failed! *` type 1; `Critical!`, `Enemy Kill!`, `Level up!` type 0 | body 14 x 0.7 (always the small style) | Niramit Bold 16 |

### 2.3 Small overlay text - Gulim (original: em ~9.6 = height ~10, 8 px caps)

| Id | Our display | 1999 display | Today | Proposed |
|---|---|---|---|---|
| U1 | Damage figure under 12 | Small hits, type 2 | body 14 x 0.7 = 9.8 | Gulim 10 |
| U2 | Splash figures (side columns) | none | the direct style x 0.7, floored at the low size | same rule; the floor becomes Gulim 10 |
| U3 | HUD map name + coordinates line | Mini-map coordinates `<x>,<y>`, type 2 | body via `draw_hud_number`, 12 | Gulim 12 - keeps the slot's size, takes the role's face |

Not present in our client: the `Poisoned` tag on the HP gauge (we show a status icon), the NPC
special-ability tag under the name, crusade map coordinates, the screenshot credit.

### 2.4 Gauge digits - Open Sans Bold (original: em 11 = height ~15, an 8 px digit)

| Id | Our display | 1999 display | Today | Proposed |
|---|---|---|---|---|
| D1 | HP and MP value text on the bars | HP / MP numbers (SprNum) | body (Open Sans regular) 12 | Open Sans Bold 12 |
| D2 | EXP value text | none (closest: gauge digits) | body 12 | Open Sans Bold 12 |
| D3 | Level badge number | none | body 11 | Open Sans Bold 11 |
| D4 | Client version line (loading screen, main menu footer) | Version on the login screen (SprNum) | body 14 | Open Sans Bold 14 - see Q8 |

Sizes stay at today's because our HUD art is not the 1999 gauge panel: the bars' own height sets the digit
size. 1999 has no SP number equivalent here; we draw no SP value.

### 2.5 General UI - Wine Tahoma / Wine Tahoma Bold (original: height 16)

"13 / 10" below is the layout-neutral recommendation of Q4; the original's size would be 16.

| Id | Our display | 1999 display | Today | Proposed |
|---|---|---|---|---|
| G1 | Front-end body text and text fields (login, account create, character select / create, exit, loading status) | Login flow (Tahoma) | body 14 | Tahoma 13 |
| G2 | Kit button labels, front end and dialogs | Text buttons were FONT1 (see F9 / Q1) | body 11 | Tahoma 10 |
| G3 | Dialog body text (quantity, drop, shop confirm, resurrect, revive, connection lost, entering, stat allocate, settings confirm) | Item drop, exchange, resurrect prompt, warnings (Tahoma) | body 14 dialog | Tahoma 13 dialog |
| G4 | Dialog small text: tabs, dropdowns, sliders, checkboxes, shop rows, sheet rows, spell element line | Shop, character, skill, guild menus (Tahoma) | body 11 dialog | Tahoma 10 dialog |
| G5 | Bold headings: character card and sheet name, shop item name and headings, big-map banner | Tahoma (`PutString2`, drawn doubled) | body_bold 14 | Tahoma Bold 13 |
| G6 | Item and status tooltips (name bold, stat rows, description) | Item info text (Tahoma) | body_bold / body 14 x 1.025 / 0.925 / 0.90 | Tahoma Bold / Tahoma 13, same post-scales |
| G7 | Spell tooltip stat and description rows | Spellbook text other than names (Tahoma) | body 14 x spell scales | Tahoma 13, same scales |
| G8 | Names over heads and ground item labels | `DrawObjectName`, `DrawNpcName` (Tahoma) | body 14 x 11/14, body 14 | Tahoma 13 x same reduction, Tahoma 13 |
| G9 | Overhead speech bubbles | Overhead chat line (Tahoma) | body 11 | Tahoma 10 - see Q7 (the original was 16) |
| G10 | Chat overlay: log, input line, channel chip | Chat log window (Tahoma) - the overlay itself is ours | body 11, chip body 9 | Tahoma 10, chip Tahoma 8 |
| G11 | In-game notices, location banner, cursor hover tip | In-game messages, `DrawTopMsg` (Tahoma) | body 14 | Tahoma 13 |
| G12 | NPC dialogue bar body and role label | NPC talk (Tahoma) | body 14, body 11 | Tahoma 13, Tahoma 10 |
| G13 | Status overlay body lines and hint | Second line of the login result box (Tahoma) | body 14 | Tahoma 13 |
| G14 | Settings window: front-end screen and in-game dialog, hint tooltips | none as a window (closest: `SysMenu`, Tahoma) | body 14 / 11 | Tahoma 13 / 10 - it is general UI and must match every other dialog |
| G15 | Inventory stack count badge | none (1999 showed counts in the item text) | body 11 x badge scale | Tahoma 10 x same scale |
| G16 | Shop drag-to-sell cue | none | body_bold 14 x cue scale | Tahoma Bold 13 x same scale |
| G17 | Dev readouts (perf, light, object ids, fps; testing builds mostly) | none | body 14 / 11 | follow the body face - no separate decision |

### 2.6 Stays as it is

| Id | Our display | Why |
|---|---|---|
| S1 | Material Icons (settings hint marker, debug probe) | the original had no icon font; the face is ours and is not text |
| S2 | Noto colour emoji (chat log, input, say bubbles, debug probe) | the original had no emoji; never tinted, never text |

### 2.7 Counts per role (display rows above)

| Role | Rows | Of which the original never had |
|---|---|---|
| General UI - Tahoma | 17 (G1-G17) | 4 (G14-G17) + the chat overlay as a surface |
| FONT1 - Black Chancery | 8 (F1-F8; F9 is counted under G2 pending Q1) | 4 (F3, F4, F5, F7) |
| Overhead combat - Niramit Bold | 4 (N1-N4) | 1 (N3) |
| Small overlay - Gulim | 3 (U1-U3) | 1 (U2) |
| Gauge digits - Open Sans Bold | 4 (D1-D4) | 2 (D2, D3) |
| Unchanged - icons, emoji | 2 (S1, S2) | 2 |

38 rows. Only F1, F4, F8, S1 and S2 keep today's face; the other 33 change face.

---

## 3. What changes in code and assets

### 3.1 `font_face` and `face_files` (`font_cache.h`)

Rename the enum to the ROLE, so a call site says what it is for and the file can change under it:

| Today | After | Entry |
|---|---|---|
| `body` | `body` | `fonts/tahoma.ttf` (Wine Tahoma) |
| `body_bold` | `body_bold` | `fonts/tahoma_bold.ttf` (Wine Tahoma Bold) |
| `icons` | `icons` | unchanged |
| `emoji` | `emoji` | unchanged |
| `title` (avqest) | removed - call sites move to `display` | - |
| `damage` (black_chancery) | `display` (the FONT1 role) | `fonts/black_chancery.ttf`, unchanged bytes |
| - | `combat` | `fonts/niramit_bold.ttf` |
| - | `overlay_small` | `fonts/gulim.ttf` (or its Latin subset, 3.4) |
| - | `digits` | `fonts/open_sans_bold.ttf`, unchanged bytes |

`font_face_count` goes 6 -> 8. `max_lazy_font_atlases` (16) was sized for four faces and is already stale at
six; re-derive it for eight faces (the frame's worst case is what matters: world text at one zoom step, chat
at one scale, HUD digits at one bar scale, tooltips) and say how in the constant's comment.

The emoji fallback in `font_cache::load_faces` copies the BODY bytes when there are no emoji codepoints: it
keeps working, on Tahoma.

### 3.2 Pins and `screen_context` (`helbreath_game.cpp`, `screen.h`)

- `pin_fonts`: `title` becomes `display` at 20, both densities (same members, `font_title` /
  `dialog_font_title`, so no call site that takes `font_title` changes).
- `font_damage` (Black Chancery, screen) is renamed for what it now serves - the cast shout and spell-name
  metrics - e.g. `font_display`; a new `font_combat` (Niramit Bold) and `font_overlay_small` (Gulim) are pinned
  at screen density because `damage_number_style` hands out a pinned base for its measurements.
- Heights move per Q4: `body_text_height` 14 -> 13, `label_text_height` 11 -> 10 (or 16 / 13 for the original's
  size).

### 3.3 Call sites

- `in_game_screen::damage_number_style` + `readout_style`: three tiers (big / medium / small) instead of two,
  faces `combat` / `combat` / `overlay_small`; new named constants for the 40 threshold and the three heights;
  `damage_number_low_scale` and the `damage_numbers_decorative` branch go away (Q6). The splash floor is
  re-expressed against the small tier.
- `in_game_screen::draw_hud_number`: takes the face as an argument (digits vs small overlay) instead of
  hardcoding `font_face::body`, and measures against that face's pinned height.
- `say_bubbles::face_for` / `draw_face_for`: `font_face::damage` -> `display`.
- `spell_book_dialog`: `font_face::damage` / `title` -> `display`; `mana_column_width` (34, "three digits of
  avqest plus air") re-measured for the new mana face.
- `content_box.cpp` `draw_content_box_header1_title`: `font_face::title` -> `display`.
- `tooltip_style::bind_fonts` callers: `font_face::damage` -> `display`.
- `loading_screen`, `main_menu_screen` version line -> `digits` (Q8).
- No user-facing string changes. If the decorative-numbers setting is retired, its row leaves
  `settings_catalog.cpp` / `graphics_settings.*` and its `lang.json` keys are removed in the same change.
- No packet changes. Nothing here needs the server.

### 3.4 Assets (`stage/client/data/general.hba`, 35,995,860 B today)

| Entry | Action | Bytes |
|---|---|---|
| `fonts/tahoma.ttf` | add (Wine Tahoma) | +143,884 |
| `fonts/tahoma_bold.ttf` | add (Wine Tahoma Bold) | +137,836 |
| `fonts/niramit_bold.ttf` | add | +89,456 |
| `fonts/gulim.ttf` | add | +4,718,604 full, or about +18,000 as an ASCII subset |
| `fonts/open_sans.ttf` | retire once nothing draws the regular weight (after phase 3) | about -147,500 |
| `fonts/avqest.ttf` | retire (Q2) | -51,536 |
| `fonts/open_sans_bold.ttf`, `fonts/black_chancery.ttf` | unchanged | 0 |

**Gulim's size.** The full file is 22,522 glyphs, almost all Hangul and CJK. A text face bakes ASCII 32..126
only, so 95 of them are ever used; the cost of shipping it whole is +4.7 MB of archive (+13%) and 4.7 MB held
resident (`face_source::ttf` keeps the bytes for re-bakes). Measured in memory with fontTools (nothing
written): an ASCII subset is 17,984 B hinted; Latin-1, unhinted, 29,856 B. **A subset is warranted** (Q9). The
OFL allows it, the Gulim licence names no Reserved Font Name, and the notice already has to say when a shipped
font is derived (the Material Icons entry is the precedent). The source file stays in `external/fonts/` whole,
so a later need for Hangul is a re-subset, not a re-fetch. This plan does not subset.

The archive edits go through the HBA Workbench (`assets.md` sect. 2), one archive open, saved by name, read
back from disk. Adding a NEW entry to an archive is an operation this plan has not exercised - confirm the
Workbench supports it before phase 1 is dispatched (its MCP server was not connected during scoping).

### 3.5 Licences and notices (project work - the PM's, listed so nothing ships unlisted)

- `external/fonts/`: add the three source TTFs' licence texts - `niramit-OFL.txt`, `gulim-OFL.txt`
  (`working/fonts/gulim_ofl.txt` is the text), `wine-tahoma-LGPL-2.1.txt` - and, by the folder's existing
  habit, the source binaries. `external/readme.md` gets the three entries.
- `src/tools/scripts/gen_third_party_notices.py` `MANIFEST`: add Niramit, Gulim, Wine Tahoma; fix the Black
  Chancery note (no longer "damage numbers"); fix the Open Sans note (bold only, gauge digits); remove AvQest
  if it is retired. Regenerate `stage/client/licenses/THIRD-PARTY-NOTICES.txt`.
- LGPL 2.1 for a font shipped as a separate, replaceable data file: ship the licence text and say where the
  source is (the Wine tree, `fonts/tahoma.sfd`). Worth one line of confirmation from the user (Q10).
- `working/fonts/font_comparer/lineup.json` and `font_usage.md` still say Century Gothic Bold and Trebuchet MS
  Bold, and `font_usage.md` still cites `reference/original/`; the ticket asks for both to be updated when
  the overhaul starts.

### 3.6 avqest - every place it is used today

`avqest.ttf`: fsType 1 (restricted licence embedding), copyright GemFonts (Graham Meade), 1998; no licence
text from the author was found, and it ships today on "freeware" terms (`external/fonts/avqest-freeware.txt`).
It is NOT in the locked lineup. Uses:

1. `font_face::title`, `face_files` entry `fonts/avqest.ttf` (`font_cache.h`).
2. Pinned `font_title` and `dialog_font_title` at 20 (`helbreath_game::pin_fonts`).
3. Every dialog title: `dialog.cpp` (title panel width, plate width, title draw) and
   `draw_content_box_header1_title` (`content_box.cpp`, lazy).
4. Front-end titles: `login_screen` (`login.title`), `account_create_screen` (`account.title`),
   `character_select_screen` (`charselect.title`, `.delete_title`, `.password_title`),
   `character_create_screen` (`charcreate.title`), `settings_screen` (`settings.title` and the UI-scale
   preview's title).
5. The status overlay's title on all four account screens (`overlay`, `m_title_font`).
6. `npc_dialogue_bar`: the NPC name line and its line-height in the bar layout.
7. `spell_book_dialog`: the mana cost column (lazy, 14) and the ten circle numerals (pinned dialog title, 20)
   - chosen there for its LINING figures (`plans/partial/spells.md` 4.26).
8. Notices: `gen_third_party_notices.py`, `THIRD-PARTY-NOTICES.txt`, `external/fonts/avqest*`.
9. Docs that name it: `coding_standards/ui-kit.md` ("Panel and dialog titles use `font_title` (avqest)"),
   `decisions/fonts-and-text.md`, `decisions/display-scaling.md`, `plans/partial/spells.md`,
   `plans/completed/magic-shop.md`; comments in `screen.h`, `font_cache.h`, `spell_book_dialog.{h,cpp}`.

With rows F2, F3, F5, F6, F7 moved to Black Chancery, nothing uses it and it retires (Q2).

### 3.7 Atlas cost per bake

Every bake already reports itself (`font_cache::report_bake`: `font atlas: <file> <logical>px logical ->
<device>px device, <KiB>, <ms> (pinned|lazy)`), so the binding cost rule is met by construction for the new
faces; the bridge's `font_cache` state field (`debug_summary`) gives the resident total. ESTIMATES from the
atlas formula in 1.1, at 1920x1080 (device scale 2.25):

| Bake | Device px | Atlas |
|---|---|---|
| Tahoma 13 / Tahoma Bold 13 / Tahoma 10, screen | 29.3 / 29.3 / 22.5 | 512 KiB each |
| same three, dialog at UI 100% (x 0.75) and 150% (x 1.125) | 21.9 to 32.9 | 512 KiB each |
| Black Chancery 20, screen | 45.0 | 2 MiB (as avqest and Black Chancery cost today) |
| Black Chancery 20, dialog at 100% / 150% | 33.8 / 50.6 | 512 KiB / 2 MiB |
| Niramit Bold 18, screen | 40.5 | 2 MiB - half a pixel over the 40 px step; at 17.5 it is 512 KiB |
| Gulim 10, screen | 22.5 | 512 KiB |
| Open Sans Bold 12 x bar scale 0.95, lazy | 25.7 | 512 KiB |

Pinned text atlases today, 1080p, UI 100%: about 7.5 MiB (seven at 512 KiB, avqest and Black Chancery screen
at 2 MiB each). After: about 8.0 MiB (Niramit at 2 MiB and Gulim at 512 KiB come in; the damage pin merges into
the title pin, both Black Chancery 20) - **+0.5 MiB, or -1 MiB if the Niramit pin lands under the 40 px step**. At 4K
(device scale 4.5) every 13 px face crosses into 2 MiB and the 20 px faces into 4.5 MiB, exactly as today's
faces do. Wall time per bake is not estimated here: read it from the log lines in phase 1 (the only measured
figure on record is the emoji face's 12.79 ms).

---

## 4. Risks

**4.1 Advances change, and the layouts were measured against Open Sans.** Per pixel of height, on one mixed
sample string: Tahoma is 9.2% wider than Open Sans, Tahoma Bold 18.5% wider than Open Sans Bold, and Tahoma's
capitals are 15% taller. At 13 / 10 the regular face lands within about 1.5% of today's widths with capitals
about 7% taller; **the bold lands about 10% wider than today** even then. At the original's 16 the body is
about 25% wider than today. Tight layouts to check, in order of risk:

- Kit button labels: frames are fixed art, 44 to 118 px wide and 14 to 18 px tall (`asset_ids.h`,
  `kit_btn_*`); `draw_kit_button` only centres, it does not shrink. Longest labels: `world.switch_character`,
  `settings.confirm_revert`, the character-select nav row, the NPC bar's buttons.
- Measured-once statics: `exit_screen` block, `character_create_screen` and `character_select_screen` line
  metrics, `overlay` wrap width, `quantity_dialog` / `shop_confirm_dialog` / `drop_confirm_dialog` /
  `resurrect_offer_dialog` stacked heights, `spell_book_dialog` row lines (`m_name_line`, `m_element_line`,
  `m_circle_line`) and `mana_column_width`.
- Bold names: character sheet banner, shop item name and headings, character-select cards, the big-map banner.
- Tab strips and dropdowns (width = measured label + padding): the settings dialog's tab row is sized by
  `tab_strip::measure_total_width`.
- HUD: HP / MP values right-aligned in the bar; the level badge; the map line in the middle band (Gulim is
  37% wider per pixel of height than Open Sans - at 12 the line grows by about that much).
- Titles: avqest -> Black Chancery is 21% NARROWER per pixel of height, so plates shrink; nothing overflows,
  but `content_box_title_plate_width` results change and the header1 shrink-to-fit triggers less.
- Chat: wrap columns are measured through the face, so wrapping follows automatically; the row height follows
  the line height (Tahoma's line is the full height, no line gap).
- Nameplates and ground labels are centred and free-standing: low risk.

**4.2 Wine Tahoma's bitmap strikes are ignored.** The file carries EBDT / EBLC strikes at ppem 8 to 13, 15 and
16 (the bold from 9). stb_truetype reads outlines only (`glyf`), has no embedded-bitmap path and no hinting
interpreter, so the strikes never render. Consequences:

- The crisp pixel look of 1999 Tahoma does not come back - by the user's decision it is not wanted.
- At a device scale of 1 (a 640x480 window), Tahoma 13 is a ppem of 10.8 rasterized unhinted from the
  OUTLINE: stems fall between pixels and read soft and slightly uneven. Wine's Tahoma was drawn for its
  strikes first; whether its outlines hold up at small ppem has to be LOOKED at
  (`font_comparer/sheets/lineup_smooth.png` exists for this; extend it with our actual heights).
- At the default 1920x1080 (device scale 2.25) the same text is ppem 24 and up, where outline quality, not
  hinting, decides the look.
- 4:3 at 640x480 is the regression baseline and also the worst case for every small face (Gulim 10, Tahoma
  10, chip 8).

**4.3 No kerning, no hinting, ASCII only.** `font` uses the baked per-glyph advance and never applies `kern` or
GPOS pairs. Black Chancery carries a `kern` table and Niramit a GPOS one; both are ignored, as Black Chancery's
is today. Display text in a chancery italic shows it most ("To", "Wa" pairs in titles). Adding kerning is a
separate change to `font`, outside this plan. The ASCII-only bake is why Gulim's Hangul never matters, and it
is the same limit the original's sprite fonts had.

**4.4 Black Chancery has old-style figures** (`plans/partial/spells.md` 4.26: digit baselines vary by 254 units of a
1000 em against avqest's 13; no GSUB alternates). Moving the mana column and the circle numerals to it brings
the bounce back in an aligned column (Q3).

**4.5 Density and which sizes get baked.** Bake density must equal draw density (`fonts-and-text.md`). Three
chains exist and each new face joins one: screen (display scale), dialog (display x effective UI scale), and
lazy products (world zoom steps, chat scale, HUD glyph fit x snapped bar scale, tooltip post-scales). The
combat face draws at value scale x world scale through the lazy path - up to five zoom steps a face
(`say_bubbles` notes the same bound) - so three combat tiers can put several lazy atlases in flight at once;
this is what the lazy cap in 3.1 has to cover. The thrash warning (`thrash_eviction_threshold`) is the tripwire
to watch in every phase's log.

**4.6 `draw_hud_number` measures against `font_regular`.** Its glyph fit is `px / font_regular height`; when
the body height changes (14 -> 13) and the digits move to another face, the fit must be computed from the face
actually drawn or every HUD number changes size silently.

**4.7 The Niramit sprite sizes are from a different face.** The em 13.7 to 13.9 evidence was measured for
Century Gothic Bold; Niramit Bold's capitals are a touch shorter per em (0.70 against about 0.72). 18 is a
starting point to be judged in phase 1, not a derived constant.

---

## 5. Phases

Each phase is one buildable change set, verified by the tester over the agent bridge with the tracked flows
(`hb_flow.py`), and reviewed by the user from the screenshots before the next starts. Every phase captures the
same matrix: **4:3 at 640x480 and one widescreen size (1920x1080), at UI scale 100% and 150%** (plus 50% for
dialogs in phase 3), and records the `font atlas:` log lines and the bridge's `font_cache` summary so the bake
cost is a number in the report. `build/screenshots/` stays under its 20 MB cap: keep only the phase in flight.

**Phase 0 - assets and faces, nothing visible.** PM: licences and notices inputs (3.5). Client: the new
archive entries (3.4), `font_face` renamed and extended (3.1), no call site changes its face yet. Verify: the
client boots, `font faces registered: 8`, screenshots identical to before, notices regenerate.

**Phase 1 - floating combat text and gauge digits** (rows N1-N4, U1-U3, D1-D4). Touches
`in_game_screen` (`damage_number_style`, `readout_style`, `draw_hud_number` and its four callers), the pins,
the version lines, and the decorative-numbers setting if Q6 retires it. Verify: bridge kit character takes
and deals hits in each tier (small, medium, big), a heal, a resisted spell, a splash; HUD bars at action-bar
scale 50 / 100 / 150%; zoomed in and out. Read the journal for the readouts, not only the screenshot.

**Phase 2 - the FONT1 role** (rows F2, F3, F5-F7; F1, F4, F8 re-pointed to the renamed face). Touches
`pin_fonts`, `content_box.cpp`, `spell_book_dialog`, `say_bubbles`, `tooltip_style` callers; then retires
avqest (archive entry, notices, docs named in 3.6). Verify: every titled surface - login, account create,
character select (and its two prompts), character create, settings screen, each in-game dialog's title, the
status overlay in the connecting and failed-login states, the NPC dialogue bar, the spell book (rows, mana
column, circle strip, tooltip), a cast shout.

**Phase 3 - general UI on Tahoma** (rows G1-G17). The face swap is two lines in `face_files`; the work is
the size decision (Q4) and re-seating what it moves. Split for review: 3a front end (login, account create,
character select / create, main menu, loading, exit, settings screen); 3b in-game dialogs (inventory +
tooltip, character sheet, shop + confirm, quantity, drop confirm, spell book text, stat allocate, settings
dialog, resurrect / revive, connection lost); 3c world and HUD text (nameplates, ground labels, say bubbles,
chat log / input / chip, notices, hover tip, NPC bar, big map). Then retire `open_sans.ttf` regular. Verify:
the full matrix per sub-phase, with the tight layouts of 4.1 checked by name.

**Phase 4 - close out.** `decisions/fonts-and-text.md` (faces, sizes, licences), `coding_standards/ui-kit.md`
(the avqest line), this plan moved to `completed/`, both changelogs; `lineup.json` and `font_usage.md` brought
in line with the final lineup.

Order rationale: phase 1 is the smallest and the only one with new faces on screen, so the asset path is proven
early; phase 2 changes few pixels per screen; phase 3 touches every screen and is where layout shifts land.

---

## 6. Open questions for the user

**Q1. Kit button labels: Black Chancery (the original's text buttons were FONT1) or Tahoma?** Our buttons are
framed art 14 to 18 px tall; Black Chancery at the original's size is 21 tall and cannot fit, and at a size
that fits (about 13) its small x-height makes short labels hard to read. Recommendation: **Tahoma** on kit
buttons; keep FONT1 for the spell book, titles and status box. If the user wants the original's look, it
needs taller button art, which has no supported re-bake path.

**Q2. Retire avqest and put titles on Black Chancery?** avqest is not in the lineup, is fsType 1, and has no
licence text from its author. Recommendation: **yes** - one display face, and the unclear licence leaves the
client. Full use list: 3.6.

**Q3. Spell book mana costs and circle numerals in Black Chancery, whose digits bounce (old-style figures)?**
`spells.md` 4.26 moved them to avqest for exactly that. The original drew the mana cost in FONT1. Options:
(a) Black Chancery, accept the bounce, as 1999 did; (b) Open Sans Bold, the lineup's digit face, lining
figures. Recommendation: **(b) for the circle strip and the mana column** - they are aligned numerals, which
is the digit role's job - unless Q2 is answered "keep avqest".

**Q4. General UI size: 13 / 10 (layout-neutral) or 16 / 13 (the original's size)?** Tahoma at height 16 is
exactly the 1999 text but about 25% wider and 30% taller than today's body, and every measured layout and
fixed button frame was built around today's. Recommendation: **13 / 10**, judged on phase 3a's screenshots
before 3b and 3c are dispatched.

**Q5. Overhead cast shout: Niramit Bold (1999 used the combat font) or Black Chancery (decided in `spells.md`
4.26)?** Recommendation: **keep Black Chancery** - the shout is a spell NAME and matches the book.

**Q6. Combat text tiers and the "decorative damage numbers" setting.** The lineup needs three tiers (small
under 12, medium 12-39, big 40+); we have two. The original's big and medium differ in weight, not size, and
only Niramit Bold is locked. Recommendation: **add the 40 tier, big 18 / medium 16 in Niramit Bold, and retire
the setting** (its two choices, Black Chancery or Open Sans Bold, are both outside the lineup for this role).
Alternative: also lock Niramit SemiBold for medium.

**Q7. Overhead speech bubbles: 10 (today's size) or the original's 16?** Recommendation: **10**, same reason
as Q4; revisit with Q4.

**Q8. Version line in Open Sans Bold (the original drew the version in the gauge digits)?** It contains
letters ("client 0.x.y"). Recommendation: **yes**, it is a small faithful touch and costs nothing; fall back to
Tahoma if it reads wrong.

**Q9. Ship Gulim as an ASCII subset (about 18 KB) instead of the whole 4.7 MB file?** Recommendation: **yes**,
with the notice saying it is a subset and the full file kept under `external/fonts/`.

**Q10. LGPL 2.1 for Wine Tahoma: is shipping the licence text plus a pointer to the Wine source enough for
you?** It is a separate data file inside the archive, replaceable without relinking. Recommendation: **yes**,
and name the source file in the notice.
