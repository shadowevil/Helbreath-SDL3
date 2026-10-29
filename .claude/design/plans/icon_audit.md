# icon audit - Material Icons Outlined vs what the client draws today

> **THIS IS A REVIEW, NOT A PLAN** (kept under `plans/` because `shapes_and_icons.md` cites it; indexed in `plans.md`). It is evidence gathered on 2026-09-04 against the working tree on
> `dev-0.0.3-chat-system`. Nothing here has been implemented and nothing here is scheduled. Every claim
> carries a `file:line`; claims that are inference rather than something read are marked **(inferred)**.
> The project manager routes any fix.

## Method

- Every draw site was found by grep over `src/client/`, then read in place - not guessed from file names.
- Every codepoint below was **measured out of the shipped font**, never taken from memory or the web.
  `MaterialIconsOutlined-Regular.codepoints` does **not** exist anywhere in the repo (searched
  repo-wide, excluding `build/`). The name lookup came from
  `external/fonts/MaterialIconsOutlined-Regular.otf`, which carries 2194 named glyphs, cross-checked
  against `external/fonts/MaterialIconsOutlined-Regular.ttf` (the file actually baked into
  `general.hba`): the two cmaps are identical, 2195 mapped codepoints, zero divergence.
- Glyph ink sizes and advances were computed from the font's own outlines at the client's real bake
  height, using the same `stbtt_ScaleForPixelHeight` divisor the client uses (`ascent - descent`, which
  is 512 in this font).
- No `.hba` archive was opened. No code or asset was changed.

## Headline

The infrastructure is complete and correct, and it is drawing **one glyph**.

`ui_icons.h:18-24` declares 7 codepoints; `ui_icons.cpp:14` bakes exactly one of them
(`constexpr std::array<int, 1> all_icons{{info}};`). There is **one drawing implementation** -
`content_box.cpp:535-546` (`hint_marker_width` / `draw_hint_marker`) - reached from **two** call sites,
`settings_screen.cpp:522` and `settings_dialog.cpp:447`, plus a `DEF_CLAUDE_TESTING` probe row at
`settings_screen.cpp:1110-1116`. That is the whole of it.

**But the interesting finding is not "we should use it more".** The single most obvious candidate - the
dropdown caret - measures out **worse** than what it would replace at the icon face's current size, and
the reason generalises: the face is pinned at 9 logical px (`helbreath_game.cpp:46`), and Material's
directional glyphs are wide flat slivers inside their em box, so they collapse at that height. The
glyphs that win are the ones that fill their em: `warning`, `error`, `check_circle`. Those are also the
ones with **no draw site today**, which is the real gap.

---

## 1. Mechanical checks

### 1a. Declared vs baked, and all 7 verified against the shipped font

The header's claim that the lists deliberately differ (`ui_icons.h:26-30`) is accurate, and the current
state is **1 of 7 baked, 0 baked-but-undrawn**:

| constant (`ui_icons.h`) | codepoint | in shipped font? | outline present? | baked (`ui_icons.cpp:14`) | drawn |
|---|---|---|---|---|---|
| `info` (`:18`) | 0xE88E | yes, name matches | yes, 426x426 of 512 em | **yes** | yes - `content_box.cpp:545` |
| `help` (`:19`) | 0xE887 | yes, name matches | yes | no | no |
| `warning` (`:20`) | 0xE002 | yes, name matches | yes, 470x405 | no | no |
| `error_mark` (`:21`) | 0xE000 | yes, upstream name `error` | yes, 426x426 | no | no |
| `settings` (`:22`) | 0xE8B8 | yes, name matches | yes | no | no |
| `check_circle` (`:23`) | 0xE86C | yes, name matches | yes | no | no |
| `close` (`:24`) | 0xE5CD | yes, name matches | yes, 298x298 | no | no |

**All seven declared codepoints are correct.** Each resolves to a real, non-empty outline in
`MaterialIconsOutlined-Regular.ttf`, and each matches the upstream name in its comment. Nothing is
declared wrong, nothing would silently draw nothing. Nothing is baked but never drawn.

Consequence worth naming: the `DEF_CLAUDE_TESTING` icon probe at `settings_screen.cpp:1112` iterates
`baked_codepoints()`, so it currently proves exactly one glyph. It is a working probe of the sparse bake
path, not a coverage check of the declared set.

### 1b. Does the icon atlas honour UI scale the way the text faces do? Yes, at two densities, free.

- The icon face is registered as `face_kind::sparse_icon` and takes its codepoint list from
  `ui_icons::baked_codepoints()` (`font_cache.cpp:128-133`).
- It is pinned in `pin_fonts(density)` at `helbreath_game.cpp:343`, and that function is called for
  **both** densities - so there is a screen-density icon atlas and a dialog-density one, exposed as
  `screen_context::font_icon` (`screen.h:87`) and `screen_context::dialog_font_icon` (`screen.h:147`).
- Display/resolution changes re-bake every pinned entry in place (`font_cache.cpp:519-535`), and UI-scale
  changes re-bake only the dialog-density pins (`font_cache.cpp:537-560`), driven from
  `helbreath_game.cpp:378-379` with `effective_ui_scale(...)`.
- The dialog cache is constructed at the **effective** scale, not the raw setting
  (`helbreath_game.cpp:99`), for the reason given in the comment above it.
- UI scale is capped at 150% (`graphics_settings.h:87-89`: `min_ui_scale = 0.5f`, `max_ui_scale = 1.5f`,
  `ui_scale_step = 0.25f`).

**A new draw site gets all of this for free**, provided it draws through `ctx.font_icon` on a screen or
`ctx.dialog_font_icon` inside a dialog. Nothing new has to be wired.

### 1c. What a new glyph actually costs

`font::bake_icons` (`font.cpp:177-249`) sizes the atlas from a grid of em cells with 2x slack, rounded up
to a power of two (`font.cpp:34-37`). Every baked codepoint rasterizes into **every** icon atlas at
**every** pinned density. Computed from that formula at `icon_height = 9.0`:

| glyphs baked | atlas at 2.25x device scale (1080p default) | total across the 2 pinned densities |
|---|---|---|
| 1 (today) | 64x64 = 16 KiB | ~32 KiB |
| 2 - 3 | 64x64 = 16 KiB | ~32 KiB |
| 4 - 15 | 128x128 = 64 KiB | ~128 KiB |
| 16+ | 256x256 = 256 KiB | ~512 KiB |

**Adding the 2nd and 3rd glyph is free** - the atlas does not grow at all. The 4th quadruples it, and the
16th quadruples it again. This is the single most useful number in this review for sequencing: it argues
for a small, deliberate set, and against "bake the declared seven because they are declared".

Side note, not a fault: at 16 glyphs the 256x256 atlas is about 13% covered by actual glyph pixels
(16 cells of 23x23 in 65536 px). The 2x slack plus power-of-two rounding is what buys that headroom; it
is a deliberate "pack loosely rather than fail a tight fit" (`font.cpp:36`). Flagging it only so nobody
reads 256 KiB as a measure of the art.

---

## 2. The inventory: every icon-shaped thing the client draws

### The constraint that governs the whole review

**`renderer` exposes exactly one fill primitive: `fill_rect` (`renderer.h:444`).** There is no line, no
circle, no polygon. (`push_circle_clip` at `renderer.h:457` is a clip, not a fill.) Everything else is a
texture blit (`renderer.h:162`, `:166`). So **every hand-rolled glyph in this client is built from
axis-aligned rectangles and can never anti-alias a diagonal or a curve.** That is the strongest general
argument for the font face, and it is exactly what `content_box.h:142-144` already says about the hint
marker: "a shape hand-drawn at this size reads as a blob, where a real glyph stays hinted and legible at
any UI scale."

It also means a font glyph sidesteps the resize-art-on-the-asset rule entirely: there is no baked art to
re-bake at a new size, and no re-bake path exists today. A glyph re-rasterizes per density on its own.

### (a) Procedural - hand-rolled from `fill_rect`

| site | what it draws | shape |
|---|---|---|
| `ui_controls.cpp:80-95` | dropdown caret - solid downward triangle, 7x4 logical | 4 stacked rects, stair-stepped |
| `ui_controls.cpp:614-618` | the dropdown **popup's own** scrollbar track + thumb | 2 plain rects |
| `chat_overlay.cpp:1408-1438` | chat resize grip - 3 nested corner "L" notches | 6 rects, alpha-faded |
| `chat_overlay.cpp:1390-1405` | chat log scrollbar scrubber (no track by design) | 1 rect, height driven by content |
| `chat_overlay.cpp:1655-1669` | emoji picker scrollbar track + scrubber | 2 rects |
| `chat_overlay.cpp:1476-1489+` | "return to current" pill - fill, border, 3 states | rounded rect + text, no icon |
| `text_box.cpp:422` | text caret | 1px rect |
| `npc_dialogue_bar.cpp:557-560` | typewriter caret block | 1 rect, blinking |
| `minimap.cpp:220-223` | fallback player dot when no marker sprite | 1 rect |
| `settings_screen.cpp:1045-1046` | category nav plate + gold selected edge | 2 rects, no icon |
| `content_box.cpp:492-533` | `fill_rounded_rect` / `stroke_rounded_rect` | panel geometry, not an icon |

### (b) Baked sprite art - **UI CHROME** (the candidate class)

All inside the merged `ui_kit` sheet unless noted; frame indices from `asset_ids.h`.

| art | frames | states |
|---|---|---|
| content-box close button + ornament | `cb_close_ornament` 28, `cb_close_normal/hover/pressed/disabled` 29-32 (`asset_ids.h:247-251`) | 4 |
| bigmap close button | `bigmap_close_normal/hover/pressed` 5-7 (`asset_ids.h:82-84`) | 3 |
| checkbox box + tick | RETIRED 2026-10-03 (HB-0295): frames 73-74 are blank 1x1 placeholders; the checkbox is now the Material Icons `check_box` / `check_box_outline_blank` glyph (`content_box::draw_checkbox`, inks in `ui_colors.h`) | off/on, hover brightens the ink, disabled greys it |
| scrollbar rail + thumb, 9-slice | 84-110 (`asset_ids.h:175-185`) | normal + active |
| character-creation steppers | `step_arrow_left/right_*`, `step_plus/minus_*` 53-64 (`asset_ids.h:91-102`) | 3 each |
| tab buttons, 3-slice | 75-83 (`asset_ids.h:164-166`) | normal/hover/selected |
| kit buttons, 5 widths | 33-52 (`asset_ids.h:267-271`) | 4 each |

### (b') Baked sprite art - **GAME ART** (emphatically not candidates)

`hud_stance_peace/combat/safe` (`asset_ids.h:129-131`), `hud_player_marker` (`:147`, drawn rotated to
heading at `minimap.cpp:215-216`), `hud_minimap_frame` (`:146`), `hud_level_holder` (`:148`),
`hud_action_*` cells (`:142-144`), the vital/exp bar fills (`:124-139`), plus item icons, portraits and
spell art. Authored 1999-styled content. Replacing any of it with a Material glyph would be wrong, and
this review does not consider it further.

### (c) Text / ASCII standing in for an icon

Only two, and **both are text truncation rather than an icon**:

- `in_game_screen.cpp:250` - `ground_label_stack_ellipsis = "..."`, the ground-item label overflow.
- `shop_dialog.cpp:110` - `ell = "..."`, shop row truncation.

`in_game_screen.cpp:3871` builds `"+"` / `"-"` damage numbers - that is game text, not an icon.

**No ASCII stand-in for a real icon exists in this client.** There is no `"x"` close button, no `">"`
chevron, no letter faking a glyph. The chat channel chips are localized WORDS by design
(`chat_overlay.cpp:44-47`, `:1518-1528`), which is the right call and is covered in the keep list.

---

## 3. Candidates, ranked

| where | what it draws now | how | proposed Material | verdict | why |
|---|---|---|---|---|---|
| `settings_screen.cpp:519-523`, `settings_dialog.cpp:445-448` | hint marker | **already the font** (`ui_icons::info` 0xE88E) | - | **keep as is** | This is the reference implementation. Nothing to do. |
| a failed/blocking dialog or form (`ui_colors.h:39-40` `form_bad`, `:50` `dialog_bad`) | severity carried by **colour alone** | text tinted red | `warning` **0xE002** or `error` **0xE000** | **replace / add - best win** | Both fill their em: 8.26x7.12 px and 7.49x7.49 px at the current 9px binding. No new face size, and glyphs 2 and 3 cost **zero** extra atlas. Adds a second, non-colour channel to severity. |
| a confirmation ("saved", "applied", "verified") | nothing today | - | `check_circle` **0xE86C** | **needs a call** | Cheap and already declared, but there is no surface asking for it yet. Do not bake a glyph before its draw site (`ui_icons.h:29-30`). |
| `ui_controls.cpp:80-95` | dropdown caret, 7x4 solid triangle | 4 stair-stepped `fill_rect` rows | `arrow_drop_down` **0xE5C5** | **needs a call - do NOT do naively** | **Measured: at the current 9px icon face this glyph is only 3.76 x 1.88 px** - roughly half the size of the caret it replaces, and 2px of ink tall. It only wins at a ~17px icon binding (to reach the present 7px width needs a 16.75px bake height), which means a **second icon face size**, its own atlas at both densities. The crispness argument is real - the current triangle is stair-stepped and cannot anti-alias - but it is not free, and at today's size it is a regression. `expand_more` 0xE5CF is thinner still (4.50 x 2.78 px). |
| `ui_controls.cpp:614-618` | dropdown popup's scrollbar | 2 plain `fill_rect`, local `field_border` / `caret_color` | **none - not an icon problem** | **replace, but with the UI KIT** | The `scroll_view` beside it draws the baked 9-slice rail + thumb (`ui_controls.cpp:186-187`); the popup hand-rolls a second, differently-coloured scrollbar. This is a kit-reuse inconsistency, not a Material candidate. Flagged for routing. |
| `chat_overlay.cpp:1408-1438` | resize grip, 3 corner notches | 6 `fill_rect` | *nothing in the font fits* | **keep** | Searched the 2182-name set: no corner-hatch grip exists. `drag_handle` 0xE25D is horizontal bars, `open_in_full` 0xF1CE is a diagonal double-arrow - neither is this shape. It also fades on hover, swaps to gold while held (`:1416`), and its size is layout-derived (`:544-545`). |
| `chat_overlay.cpp:1390-1405`, `:1655-1669` | scrollbar scrubbers | `fill_rect` | *not applicable* | **keep** | A scrubber's height encodes content ratio; a glyph has one fixed shape. Also 4/2/1 logical px - below any glyph's legible floor. |
| content-box + bigmap close buttons | baked X buttons, 3-4 states | sprite art | `close` 0xE5CD | **keep** | Covered in the keep list. |
| checkbox | baked box + tick | sprite art | `check` 0xE5CA / `check_circle` | **keep** | Covered in the keep list. |
| character-creation steppers | baked `<`/`>`/`+`/`-`, 3 states each | sprite art | `arrow_left`/`add`/`remove` | **keep** | Covered in the keep list. |

---

## 4. The keep list - what should NOT change, and why

This is the part that matters most, and it is most of the client.

1. **Every close button** (`asset_ids.h:247-251`, `:82-84`; drawn `content_box.cpp:228-246`,
   `bigmap_dialog.cpp:141-142`). Load-bearing to the 1999 Citadel look: a decorated bracket plus a round
   X, in four states. Material's `close` is a bare stroked cross with no plate, no ornament and no
   pressed state. Swapping it would replace a designed control with a symbol and lose three states.

2. **The checkbox** (`asset_ids.h:154-155`, drawn `ui_controls.cpp:685-708`). Same reason - the box IS
   the art. Note the existing comment at `ui_controls.cpp:701-703`: there is no baked hover frame, so
   hover is faked with an additive pass. That is a known gap in the **art**, and the fix is a baked hover
   frame, not a font glyph.

3. **The character-creation steppers** (`asset_ids.h:91-102`, drawn `character_create_screen.cpp:631-651`).
   Baked art with normal/hover/pressed, sitting on the original parchment. Material glyphs would read as
   a modern web form dropped onto 1999 art, and the three states would have to be rebuilt in colour.

4. **All scrollbars and sliders that already use the kit** (`ui_controls.cpp:186-187`, `:310-312`).
   Baked 9-slice, correctly reused. Not icon-shaped.

5. **Both chat scrubbers and the resize grip** (`chat_overlay.cpp:1390-1405`, `:1655-1669`, `:1408-1438`).
   Deliberate designs with recorded rationale (`ui_colors.h:76-90`), variable geometry, and sizes
   (4/2/1 logical px) far below where a glyph is legible. The grip additionally has no matching glyph in
   the font at all.

6. **Both text carets** (`text_box.cpp:422`, `npc_dialogue_bar.cpp:557-560`). A blinking 1px insertion
   bar is not an icon.

7. **The chat channel chips** (`chat_overlay.cpp:44-47`, `:1518-1528`). These are localized WORDS, and
   should stay words. An icon would have to carry Aresden-vs-Elvine, which the project has already ruled
   must never be carried by a symbol-plus-colour alone (`ui_colors.h:64-67`: told apart by tag TEXT). A
   `lock` or `block` glyph on the blocked chip would be strictly worse than the word already there.

8. **Every piece of game art** - stance toggle, minimap facing marker, level medallion, action-bar cells,
   item and spell icons, portraits. Authored content, not chrome.

9. **The two `"..."` truncations** (`in_game_screen.cpp:250`, `shop_dialog.cpp:110`). These are elided
   text, mid-string. `more_horiz` 0xE5D3 is an overflow-menu affordance and would misrepresent them as
   clickable.

---

## 5. What the font offers that we are not exploiting

Genuine gaps, i.e. affordances currently absent because drawing them by hand was not worth it:

- **Severity marks.** Today a warning or an error is red text and nothing else (`ui_colors.h:39-40`,
  `:49-50`). `warning` 0xE002 and `error` 0xE000 both render legibly at the *existing* 9px binding with
  no atlas growth. This is the cheapest real improvement in the review.
- **A settings-category iconography.** `settings_catalog.h:39-55` has no icon field; the nav is text
  plates (`settings_screen.cpp:1043-1049`). The font has `tune` 0xE429, `volume_up` 0xE050,
  `settings` 0xE8B8, `visibility` 0xE8F4 and so on. **Needs a call** - at 9px these are too small to
  identify, so it implies a second, larger icon binding, and it pushes the baked set past the 4-glyph
  atlas step. It is also a modern-UI idiom that may simply not suit the look.
- **A direction mark on the "return to current" pill** (`chat_overlay.cpp:1476+`), which is text-only
  today. `arrow_downward` 0xE5DB or `keyboard_double_arrow_down` 0xEAD0. Marginal; the pill already
  reads as a button through its three states.
- **`help` 0xE887 as a distinct marker from `info`.** Declared but unused. Only worth baking if a
  surface genuinely needs to distinguish "explanation" from "guidance"; today nothing does.

## 6. If we do this, the order

1. **Nothing, if the answer is "not yet".** One glyph in use is not itself a fault - `ui_icons.h:29-30`
   is explicit that a constant is free and a bake is not. The declared-but-unbaked six are a documented
   intent list, working as designed.
2. **`warning` / `error` at the existing 9px binding**, once a surface asks for one. Two lines in
   `ui_icons.cpp:14`, zero atlas growth, and it buys severity a second channel besides colour.
3. **The dropdown-popup scrollbar** (`ui_controls.cpp:614-618`) onto the kit's baked rail and thumb.
   Not a Material change at all - a UI-kit reuse fix, and independent of everything else here.
4. **Only then, the dropdown caret**, and only with an explicit decision to add a larger icon face size.
   Measure it in the running client before committing: the glyph is 3.76 x 1.88 px at the current
   binding, so this is a size decision first and an icon decision second.
5. **Settings-category icons** are a design question for the user, not a cleanup. They cross the
   1999-look line and cost an atlas step.

## 7. Discrepancies noticed in passing

Reported per the standing rule; none blocked this review, and none were changed.

- **No `.codepoints` file ships, and the only local name lookup is in a file we do not ship.**
  `ui_icons.h:14` points a reader at `MaterialIconsOutlined-Regular.codepoints`, which does not exist in
  the repo. The name-to-codepoint mapping survives **only** in
  `external/fonts/MaterialIconsOutlined-Regular.otf` - and `external/fonts/readme.md:23` records that
  the OTF is deliberately not shipped. The converted TTF we do ship carries names for just 38 glyphs
  (Latin letters and digits); the other 2144 are bare `uniXXXX`, so the cu2qu conversion dropped them
  **(inferred** - the readme at `:41-42` documents the conversion but says nothing about glyph names).
  Given `ui_icons.h:29-30` warns that a wrong codepoint silently draws nothing, the comment should point
  at the OTF, or a `.codepoints` sidecar should be vendored beside the fonts. Small doc fix; I have not
  made it, since `external/` is not mine to write.
- **"Icon glyphs are an em square, so this IS the icon's on-screen size"** (`helbreath_game.cpp:43-46`)
  is true of the *advance* and not of the *ink*. Measured: every glyph checked has a full 512/512 em
  advance, so `measure_icon` (`font.cpp:141-145`) always returns exactly the bake height - a clean,
  uniform 9px column, which is good. But the ink varies enormously: `info` is 426x426 of the em (7.49 px
  at a 9px bake) while `arrow_drop_down` is 214x107 (3.76 x 1.88 px). A caller sizing a non-square glyph
  from `icon_height` will be wrong, which is precisely the trap the dropdown-caret candidate falls into.
  Worth a sentence in that comment.
- `content_box.cpp:537` and `:545` each call `find_sparse` through `measure_icon`/`draw_icon` for the
  same codepoint every frame. Not a fault at one glyph - the lookup is a `lower_bound` over a 1-element
  array (`font.cpp:131-139`) - noted only so it is on record if the baked set grows.
