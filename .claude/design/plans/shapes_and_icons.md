# shapes and icons - plan

**Status: designed, not started.** No code, no asset, no `.hba` opened. Written 2026-09-04 against the
working tree on `dev-0.0.3-chat-system`.

Its evidence base is `.claude/design/plans/icon_audit.md` (same day), which is a REVIEW: every draw site in the
client was found and read there, and this plan does not re-derive it. Where a number here differs from
that document, this one is later and was re-measured; the two places that happened are called out.

Every claim carries a `file:line`. Claims that are reasoning rather than something read or measured are
marked **(inferred)**.

---

## 1. Intent

Two user asks, which are one problem:

1. *"We should use it [Material Icons Outlined] instead of drawing our own icons."*
2. *"Create a PLAN document to overhaul any primitives drawn using repeated rectangles that can be
   proper shapes."*

They interlock because **`renderer` exposes exactly one fill primitive, `fill_rect`**
(`src/client/renderer.h:444`). There is no line, no circle, no polygon; `push_circle_clip`
(`renderer.h:457`) is a clip, not a fill. So every non-rectangular thing this client draws is built from
axis-aligned rectangles and can never anti-alias a diagonal or a curve - and "use the font" has been the
only escape hatch available.

Adding real primitives removes that constraint, and the moment it is removed the question at every call
site stops being two-way and becomes **three-way**. A plan that only answers "Material or not" has
answered the wrong question.

---

## 2. The principle that decides every question here

> **A symbol is a glyph. A shape is a primitive. A rectangle is a rect.**

Applied in order, at every site:

1. **Does it MEAN something the reader has to name** - warning, error, confirmed, help, settings? Then it
   is a **Material glyph**. The font is a shared, consistent vocabulary that a designer, a translator and
   a player all already know; hand-drawing a symbol invents a private one.
2. **Is it a geometric FORM with no name to look up** - a triangle, a line, a disc, a rounded corner, a
   gradient? Then it is a **primitive**. A font is the wrong container for geometry: it pins the shape to
   an em box, an atlas, and one bake height, and Material's own geometric glyphs are drawn on a 24 px
   grid and collapse below it (measured, section 5).
3. **Is it actually a rectangle**, or too small for either to add anything? Then it **stays a rect**.

The tie-break that makes this decidable rather than a matter of taste: **ask what a bigger version would
look like.** A symbol at 2x is the same symbol - it is content, and content belongs in a catalog. A
geometric affordance at 2x is the same three points further apart - it is layout, and layout belongs in
code.

### The corollary that reverses the audit's headline finding

`icon_audit.md:183` measured `arrow_drop_down` at the 9 px binding (3.76 x 1.88 px of ink) against the
dropdown caret it would replace (7 x 4, `ui_controls.cpp:81-82`) and concluded the glyph loses. That
measurement is correct and is re-confirmed below. But it was a comparison against a **stair-stepped
`fill_rect` triangle**, and the conclusion drawn from it - "this needs a bigger icon binding" - does not
survive rule 2.

The caret was never an icon problem. It is three points. Once a real anti-aliased triangle exists it wins
against the glyph at *any* binding size, for a reason that does not go away when the atlas grows: it is
geometry, it has no name, and it costs 3 vertices instead of a rasterized cell in every atlas at every
density.

### The second corollary: the sizing tension dissolves

The glyphs that collapse at 9 px are, without exception, the ones rule 2 sends to primitives. The glyphs
that carry meaning all clear 7 px of ink at 9 px. That is not a coincidence to work around; it is the
same split seen from the other side, and it is why section 5 can recommend keeping one icon binding
rather than adding a second.

---

## 3. Settled decisions

### 3.1 The user's, and not open

- **The codepoint map ships as an entry INSIDE `general.hba`. No sidecar file on disk.** Same treatment
  as `data/emoji.json` (`.claude/docs/assets.md` sect. 5).
- **The name source is `external/fonts/MaterialIconsOutlined-Regular.otf`.** The shipped TTF carries no
  glyph names at all.
- **Use the font for icons rather than drawing our own.** Adopted, and scoped by rule 1: for symbols. It
  is not a licence to render geometry through a typeface.

### 3.2 Taken in this plan, and open to the PM/user to overturn

- **One new pure virtual on `renderer`, not fourteen** (section 4.1).
- **Primitives take LOGICAL coordinates**, the same space `fill_rect` takes (section 4.2).
- **`edge::crisp` is the DEFAULT**; anti-aliasing is opt-in per call (section 4.4).
- **The existing `fill_rounded_rect` / `stroke_rounded_rect` signatures do not change** - only their
  bodies (section 7, phase 2). Five call sites get AA with zero call-site edits.
- **One icon binding at 9 px stays**, with a stated trigger for a second (section 5).

---

## 4. What must be built - the primitive layer

### 4.1 One interface extension, one implementation

There is exactly one concrete `renderer`: `sdl_renderer` (`src/client/sdl_renderer.{h,cpp}`; no other
implementation exists in `src/client/`). The backend is SDL3, and **`SDL_RenderGeometry` with per-vertex
colour is already in use**: `sdl_renderer::render_quad` (`sdl_renderer.cpp:1869-1908`) builds four
`SDL_Vertex`, transforms each through `apply_ui_scale` (`:1900`), and submits at `:1906`. That is the
anti-aliasing path - triangles with an alpha fringe - not a hand-written rasterizer.

The interface grows by **one** method, not by a shape vocabulary:

```
struct vertex { float x = 0.0f; float y = 0.0f; color tint{}; };

// Alpha-blended untextured triangles, per-vertex colour. Positions are LOGICAL, like fill_rect.
virtual void draw_geometry(std::span<const vertex> vertices,
                           std::span<const std::uint16_t> indices) = 0;
```

`sdl_renderer::draw_geometry` mirrors `render_quad` exactly: set `SDL_BLENDMODE_BLEND` explicitly (as
`fill_rect` does at `sdl_renderer.cpp:1912` - the light pass leaves `SDL_BLENDMODE_NONE`/`ADD` behind at
`:988` and `:1024`, so inheriting state is a real hazard), convert to `SDL_FColor`, run each vertex
through `apply_ui_scale`, and call `SDL_RenderGeometry(m_renderer, nullptr, ...)`. SDL3 documents the
texture parameter as optional (`external/sdl3/include/SDL3/SDL_render.h:2436-2458`).

**The shape vocabulary lives in the UI kit, not in `renderer`.** A new
`src/client/shapes.{h,cpp}` sits beside `content_box.{h,cpp}` and tessellates:

| entry point | notes |
|---|---|
| `draw_line(x0, y0, x1, y1, width, cap, color, edge)` | plus a two-colour overload for a gradient along the line |
| `draw_polyline(span<point>, width, join, color, edge)` | |
| `fill_triangle(a, b, c, color, edge)` | the 3-point case of the next, named because it has a caller |
| `fill_convex_polygon(span<point>, color, edge)` | convex only; a concave case has no draw site |
| `fill_circle(cx, cy, r, color, edge)` / `stroke_circle(..., width, ...)` | |
| `fill_ring(cx, cy, inner_r, outer_r, color, edge)` / `stroke_arc(..., from, to, ...)` | |
| `fill_rounded_rect` / `stroke_rounded_rect` | **existing signatures in `content_box.h:99` and `:103`, re-implemented** - not new names |
| `fill_gradient_quad(area, near_color, far_color, axis)` | the one thing `fill_rect` fundamentally cannot do |

Why the split: `renderer` stays a thin backend seam (one method to implement, one place a second backend
would have to be correct); the tessellation is backend-independent and reads as ordinary geometry; and it
matches `content_box.h`'s existing role as the place shared draws live
(`.claude/docs/coding_standards/ui-kit.md`, the kit catalogue). Extending the kit, not building a parallel one.

**Build only what has a caller.** `ui_icons.h:26-30` states the rule for the icon bake - a constant is
free, a bake is not - and the same discipline applies to code. Today's sites need butt caps, no joins, a
triangle, a line-with-gradient, a rounded rect and a gradient quad. Round joins, arcs and rings are
declared in the header as the intended vocabulary and implemented when something asks. Every literal is a
named `constexpr` (segment counts, miter limit, minimum feather).

### 4.2 Coordinates: logical, always - with one scope-level exception that already exists

Positions are **UI-logical**, identical to `fill_rect`. Reasons, in order of weight:

- Every caller already lays out in logical coordinates, and `push_clip` (`renderer.h:449`) and
  `push_scale_about` (`renderer.h:465`, pivot documented as 640x480 logical) both take logical. An
  output-space primitive would be a second coordinate system inside the same UI kit.
- `apply_ui_scale` per vertex is what `render_quad` already does (`sdl_renderer.cpp:1900`), so a shape
  inside a scaled dialog scales correctly and for free.
- The world layer needs no special case: `weather.cpp` already draws with `fill_rect` under the world
  presentation, and the same call under the same presentation behaves the same way.

The exception is a property of the **scope**, not of the primitive, and it is already how `fill_rect`
behaves today: inside `begin_overlay()` / `end_overlay()` the logical presentation is DISABLED
(`sdl_renderer.cpp:936-948`, `:978-988`), so draws land in output pixels. Full-window shapes are
output-space for that reason and no other. `renderer::ui_width()` (`renderer.h:99`) remains the anchor for
screen-anchored geometry; nothing here introduces a 640.

The UI and world presentations are swapped around the world composite
(`sdl_renderer.cpp:946-949`), so a shape's space is decided entirely by which pass issues it - three
spaces, one call, exactly as today.

### 4.3 How the anti-aliasing works, and what it costs

A filled shape is emitted as a **core** at full alpha plus a **fringe** ring whose outer vertices carry
alpha 0. The GPU interpolates across the fringe, which is the alpha ramp. The reference implementation is
already vendored - `external/imgui/src` (`ImDrawList::AddConvexPolyFilled` and `AddPolyline`, their
`AntiAliasedFill` / `AntiAliasedLines` branches). **Read it; do not link it.** ImGui is referenced by
nothing in `src/` (section 11).

Cost, as triangle and draw-call arithmetic:

| shape | today | with the primitive |
|---|---|---|
| filled convex n-gon | n rows of `fill_rect` | (n-2) core + 2n fringe triangles, **1 draw call** |
| circle r=4, 12 segments | 9 `fill_rect` (via `fill_rounded_rect`) | 34 triangles, **1 draw call** |
| 1 px line, any angle | 1 rect per step | 2 core + 4 fringe triangles, **1 draw call** |

**Triangles are not the scarce resource; draw calls are.** Every number in this document is arithmetic
over the source, not a timing. No speedup is claimed anywhere here, and none may be claimed until it is
measured in **both** Debug and Release per `.claude/docs/performance_measurement.md`.

### 4.4 The crispness escape hatch - a 1 px divider must not go blurry

Every entry point takes an `edge` argument:

- **`edge::crisp` (the default)** emits **no fringe** and snaps each vertex to a whole **output** pixel,
  using the identical rounding `apply_ui_scale`'s `snap` branch already uses
  (`sdl_renderer.cpp:2163-2173`: `round(v * to_win) / to_win`, where `to_win` is `m_logical_scale`). A 1 px
  divider, a rect outline, a hairline border stays exactly as sharp as `fill_rect` makes it today.
- **`edge::smooth`** adds the fringe. Diagonals and curves ask for it. Axis-aligned edges must not: a
  fringe on an axis-aligned edge is a wasted grey half-pixel and a strictly worse result.

Because crisp is the default, "convert everything to anti-aliased" is impossible by accident, which is
the failure mode this plan is most exposed to.

**The fringe width is one OUTPUT pixel, and must be derived, never hardcoded.** In logical units:

```
feather_logical = 1.0f / (target.logical_scale() * target.active_ui_scale())
```

`logical_scale()` is `renderer.h:86` (computed at `sdl_renderer.cpp:456-465`, 2.25 at the 1920x1080
default); `active_ui_scale()` is `renderer.h:91` and is 1.0 outside a dialog scope. The second divisor is
required because `apply_ui_scale` multiplies positions *after* the tessellator has emitted them
(`sdl_renderer.cpp:2158-2161`). A fringe written as a literal `1.0f` is a 2.25 px blur at the default
resolution.

### 4.5 Where a primitive sidesteps the resize-art rule - a real argument in their favour

`.claude/docs/coding_standards/ui-kit/art-on-the-asset.md` ("Resizing art is done ON THE ASSET") forbids render-time draw scaling to resize art, and
`.claude/docs/assets.md` sect. 4 records that **there is currently no supported way to re-bake art at a new
size** - the baker is retired and the Workbench cannot resize. That is a hard stop on any answer of the
form "make a bigger sprite".

A vector primitive and a font glyph both sidestep it entirely, and for the same reason: **neither is baked
art.** A primitive is regenerated from its own numbers at whatever size the layout asks for; a glyph
re-rasterizes per density through the existing pin/re-bake machinery (`font_cache.cpp:519-535` on a
display change, `:537-560` on a UI-scale change). Neither has a source frame that would need re-baking,
so neither can violate the rule. `content_box.h:142-144` already makes this argument for the hint marker;
it generalizes to every shape.

This is the strongest structural argument for both halves of this plan, and it is worth stating plainly:
the rules do not merely permit primitives and glyphs, they *prefer* them for anything whose size is
decided by layout.

---

## 5. The icon-face sizing question - settled

### The measurement

Re-measured for this plan with fontTools over the OTF outlines (`unitsPerEm = 512`, `hhea.ascent = 512`,
`hhea.descent = 0`, so `ascent - descent = 512` - the same divisor `stbtt_ScaleForPixelHeight` uses, which
means **1 em = the bake height exactly**). Ink, not advance:

| glyph | ink (em units) | at 9 px | at 12 px | at 14 px | at 16 px |
|---|---|---|---|---|---|
| `info` / `error` / `check_circle` / `help` | 426 x 426 | 7.49 sq | 9.98 | 11.65 | 13.31 |
| `warning` | 470 x 405 | 8.26 x 7.12 | 11.02 x 9.49 | 12.85 x 11.07 | 14.69 x 12.66 |
| `settings` | 415 x 426 | 7.30 x 7.49 | 9.74 x 9.98 | 11.36 x 11.65 | 12.98 x 13.31 |
| `arrow_downward` | 342 x 342 | 6.01 sq | 8.02 | 9.35 | 10.69 |
| `close` | 298 x 298 | 5.24 sq | 6.98 | 8.15 | 9.31 |
| `expand_more` | 256 x 158 | 4.50 x 2.78 | 6.00 x 3.70 | **7.00 x 4.32** | 8.00 x 4.94 |
| `chevron_right` | 158 x 256 | 2.78 x 4.50 | 3.70 x 6.00 | 4.32 x 7.00 | 4.94 x 8.00 |
| `arrow_drop_down` | 214 x 107 | 3.76 x 1.88 | 5.02 x 2.51 | 5.85 x 2.93 | 6.69 x 3.34 |

Confirms `icon_audit.md:181-183` exactly. The face is pinned at `icon_height = 9.0f`
(`helbreath_game.cpp:46`).

The table splits cleanly along rule 1 / rule 2. **Every semantic glyph clears 7 px of ink at 9 px. Every
directional glyph is under 4.5 px on its short axis** - and every directional glyph is geometry that rule
2 sends elsewhere. The 9 px binding was never too small for symbols; it was only ever too small for
shapes, and shapes are leaving.

### The recommendation

**Keep one icon binding at 9 px. Do not add a second one now. Directional affordances become proper
polygons rather than glyphs.**

That is the third option in the brief's list, and it is chosen not as a concession but because rule 2
independently produces it. Adopting it means the user's ask #1 is satisfied in full for the class it
actually covers - named, catalog symbols - at zero atlas cost.

Baked set after this plan, at the 9 px binding: `info` (today, `ui_icons.cpp:14`), plus `warning` and
`error_mark` once a severity surface asks. Atlas arithmetic from `font.cpp:193-199` at the 1080p default
(device scale 2.25, `cell = ceil(9 * 2.25) + 2 = 23`, `wanted = 23 * 23 * N * 2 = 1058N`, next
power-of-two square): N=3 needs 3174 <= 4096, so it stays **64 x 64, 16 KiB per density - the atlas does
not grow at all**. `check_circle` would be the fourth and quadruples it to 128 x 128; it waits for a draw
site, per `ui_icons.h:26-30`.

### The trigger for a second binding, stated so the deferral is not a dodge

Add one when a draw site needs a Material glyph that is **not an inline annotation on a label** - a
settings-category nav icon (`settings_catalog.h:39-55` has no icon field today), a toolbar, an action-bar
overlay. Bind it at **14 px**, for two independent reasons: it equals `body_text_height`
(`helbreath_game.cpp:41`), so a glyph beside body text shares its height; and it is precisely where
`expand_more` reaches 7.00 x 4.32, i.e. the exact footprint of the caret at `ui_controls.cpp:81-82` - the
size at which Material's own geometry stops collapsing.

Its cost, same formula, `cell = ceil(14 * 2.25) + 2 = 34`, `wanted = 2312N`:

| glyphs at a 14 px binding | atlas | bytes per density |
|---|---|---|
| 1 | 64 x 64 | 16 KiB |
| 2 - 7 | 128 x 128 | 64 KiB |
| 8 - 28 | 256 x 256 | 256 KiB |

Doubled across the two pinned densities (`helbreath_game.cpp:343` is called for both), and on top of the
9 px binding's own. Plus wiring: `bound_fonts` is a fixed 5-tuple (`helbreath_game.cpp:341-345`),
`screen_context::font_icon` (`screen.h:87`) and `dialog_font_icon` (`screen.h:147`) each gain a sibling,
and `pin_fonts` pins one more per density.

**Settings-category iconography is a design question for the user, not a cleanup** - it crosses the
1999-look line. It is listed in section 10, not scheduled here.

---

## 6. The codepoints deliverable

### The problem it solves

A wrong codepoint **silently draws nothing**. Confirmed rather than assumed: `.notdef` in this face has
**no outline at all** (measured - `BoundsPen` returns `None`), so an absent codepoint packs to a 0 x 0
rect and `font::draw_icon` leaves a gap (`font.h:171-173`). Nobody may guess a codepoint, and today
nothing stops them: `ui_icons.h:14` points the reader at
`MaterialIconsOutlined-Regular.codepoints`, **a file that does not exist anywhere in the repo**.

### Correcting the audit

`icon_audit.md:278-281` says the shipped TTF "carries names for just 38 glyphs" and infers cu2qu dropped
the rest. That is wrong, and the correction matters because it changes where the names must come from.

Measured directly from both files' `post` tables: **both are format 3.0**, which by definition stores
**zero** glyph names. The TTF carries no names on disk at all; the ~39 that a tool appears to show are
synthesized from the cmap by fontTools, not read from the file. The OTF's names live in its **`CFF`
charset**, which the TTF does not have.

So: **the OTF is the only name source in the repo**, exactly as the user stated.

### What ships

**Entry: `general.hba: data/icon_codepoints.json`**, beside `data/emoji.json`, `data/lang.json`,
`data/effects.json` and `data/spells.json`.

**Format, deliberately identical in shape to `data/emoji.json`** (`.claude/docs/assets.md` sect. 5): a flat
object of `"name": "HEXSTRING"`, uppercase hex, `//` comments allowed (the loader parses with nlohmann's
`ignore_comments`, as `emoji_store.cpp:169` does). ASCII throughout - **no Private Use Area character
appears anywhere**, which is the same reason `emoji.json` stores hex strings.

```json
{
	// generated - see the header block for source and version
	"arrow_drop_down": "E5C5",
	"error": "E000",
	"favorite_border": "E07F",  // also E87E
	"info": "E88E",
	"warning": "E002"
}
```

Contents, measured: **2182 glyphs are reachable through the cmap; 2181 carry a usable name** (the 2182nd
is `uni0020`, the space). The cmap has 2195 entries because 13 glyphs are reached by two codepoints each.

Three generator rules, each measured rather than assumed:

- **Strip a leading `_` only when a digit follows it.** 58 names begin with `_` because a PostScript name
  may not start with a digit (`_10k`, `_10mp`, `_18_up_rating`, ...). Exactly one of those 58 is the bare
  name `_` - the underscore glyph itself - which must NOT be stripped. The naive rule breaks that one
  entry.
- **Aliases: emit the lower codepoint, record the other in a trailing comment.** The 13 are
  `content_copy`, `content_cut`, `content_paste`, `favorite_border`, `fluorescent`,
  `format_underlined`, `more_horiz`, `no_luggage`, `radio_button_checked`, `radio_button_unchecked`,
  `wallpaper`, `widgets`, `wifi_tethering_error`. "Lower wins" is a convention chosen here for
  determinism; whether upstream's own codepoints list prefers the other is **(inferred - not checkable
  offline)**, which is exactly why the second is kept as a comment rather than discarded.
- **Skip `uniXXXX` names and `.notdef`.** They are not names anyone would look up.

**Size: 53,451 bytes (52.2 KiB)** for the 2181 entries, before the header block - computed by generating
the exact output in memory. Against a 23-96 MB archive that is nothing, and shipping the whole font's map
rather than only the seven we declare is the point: it is the lookup source, and a partial one recreates
the stale-pointer problem `ui_icons.h:14` already has. A release build carries 52 KiB it never reads;
that is the correct trade **(inferred)**.

**Header block**, generated into the file so staleness is visible without re-running anything: the source
file path, its SHA-256, the Material Icons version read from the OTF `name` table, the glyph count, the
generator's path, and the generation date.

### The generator

`src/tools/scripts/gen_icon_codepoints.py`, beside `gen_third_party_notices.py` - which already reads
`external/fonts/` and is the closest existing precedent. Python + fontTools (present, 4.63.0, measured).
It reads the OTF and writes the JSON to a path given on the command line. **It never touches the `.hba`**:
a human puts the file in the archive through the Workbench (`.claude/docs/assets.md` sect. 2), so archive
writing stays on one surface.

**It reports its cost** (the derived-bake rule, `.claude/docs/coding_standards/ui-kit/art-on-the-asset.md`, applied to
an offline generator): on completion it prints the input file and its byte count, the glyph count
scanned, wall time, and output bytes. ASCII output only - the console is cp1252.

**Ownership note, and it is a real routing problem: `src/tools/scripts/` is PROJECT work, not the client
agent's.** So is `external/fonts/readme.md`, which wants a row for the new archive entry. The archive
entry itself, `ui_icons.{h,cpp}` and `font.cpp` are the client's. The PM must split this item.

### How `ui_icons.h` gets validated - two layers, catching different faults

**Layer 1 - absent codepoint. Always on, every build, free.** `font::bake_icons` already has the answer
and throws it away: `stbtt_PackFontRanges` fills `packed[i]` (`font.cpp:217`), and `font.cpp:238-243`
copies the resulting rect into the glyph. A codepoint the cmap does not carry resolves to `.notdef`,
which has no outline, so its rect is 0 x 0. Add, right after the pack:

> any baked codepoint whose `source.x1 - source.x0 == 0` or `source.y1 - source.y0 == 0` logs
> `log::warning("icon face {} carries no glyph for U+{:04X}", m_ttf_label, codepoint)`.

Zero cost, no map needed, present in release, and it converts today's silent gap into a log line. **This
is the highest value-per-line item in the whole plan.**

**Layer 2 - wrong-but-present codepoint. `DEF_CLAUDE_TESTING`.** A codepoint that exists but names the
wrong icon draws a wrong shape and fires no warning. Change `ui_icons.h` from bare ints to a table of
`{name, codepoint}` pairs - the codepoints stay named integer constants, and the name is an ASCII
*identifier* string, not user-facing text, so the `lang.json` rule (`CLAUDE.md`) does not apply. At boot,
under `DEF_CLAUDE_TESTING`, read `data/icon_codepoints.json` and check each declared pair agrees:
`log::error` per mismatch, and a count on the settings Debug probe beside the existing icon row
(`settings_screen.cpp:1110-1116`).

### The stale pointer

`ui_icons.h:14` currently reads: *"The upstream name for each is in the comment, matching
MaterialIconsOutlined-Regular.codepoints."* That file does not exist. Replace with a pointer to
`general.hba: data/icon_codepoints.json` and its generator, and note that the OTF's `CFF` charset is where
the map comes from because both shipped font files are `post` format 3.0.

---

## 7. The per-site verdicts

Verdict key: **GLYPH** = a Material glyph. **PRIMITIVE** = a real anti-aliased shape. **RECT** = stays
`fill_rect`. **KIT** = neither; a reuse fix.

`icon_audit.md` sect. 2 is the inventory this is drawn from. Sites under `DEF_CLAUDE_TESTING` are listed
separately at the end because they are diagnostics, not chrome.

| # | site | what it draws now | verdict | why |
|---|---|---|---|---|
| 1 | `content_box.cpp:492-512` `fill_rounded_rect` | 1 middle rect + 2 strips per corner row = **9 `fill_rect` at r=4**; arcs from an integer chord (`:465-470`) | **PRIMITIVE** | A curve made of integer rows is the definition of stair-stepping. Replace the BODY, keep the signature (`content_box.h:99`). |
| 2 | `content_box.cpp:514-533` `stroke_rounded_rect` | 4 straight edges + 4 rects per corner row = **20 `fill_rect` at r=4** | **PRIMITIVE** | Same. Keep the signature (`content_box.h:103`). |
| 3 | `chat_overlay.cpp:1593-1594` emoji picker panel | items 1+2 at `chat_picker_radius = 4` (`chat_overlay.h:218`) - **29 `fill_rect` per frame while open** | **PRIMITIVE (via 1+2)** | The chrome the user pointed at. Fixed by items 1 and 2 with **no edit in this file**. |
| 4 | `content_box.cpp:601-602` hint tooltip | items 1+2 at `hint_corner_radius = 4` (`:477`) | **PRIMITIVE (via 1+2)** | Same, no call-site edit. |
| 5 | `inventory_panel.cpp:259-260` item tooltip | items 1+2 at `tooltip_corner_radius = 4` (`:60`) | **PRIMITIVE (via 1+2)** | Same, no call-site edit. |
| 6 | `ui_controls.cpp:80-95` dropdown caret | 4 stacked rects, 7 x 4 (`:81-82`), stair-stepped | **PRIMITIVE - not a glyph** | Rule 2. Three points with no name. Same footprint, 1 draw instead of 4, and it anti-aliases. `arrow_drop_down` is 3.76 x 1.88 at the 9 px binding and needs a whole second atlas to compete - and would still be the wrong container. |
| 7 | `weather.cpp:975-983` rain streak | `ceil(streak_length / 2)` rects per drop along a shear, with a stepped alpha ramp | **PRIMITIVE - gradient line** | At thunderstorm (`weather.cpp:21`: `drop_count = 380`, `streak_length = 16`) that is 8 rects x 380 drops = **up to 3040 `fill_rect` per frame** before the off-view cull (`:967-974`). One 4-vertex quad per streak, head alpha `rain_streak_color.a`, tail alpha 0, reproduces the ramp exactly and makes it continuous instead of 8 bands. 3040 -> 380 calls. They interleave with the world by impact tile (`:962-963`), so they cannot batch into ONE call without breaking draw order. |
| 8 | `chat_overlay.cpp:1347-1376` chat scrim | 1 solid rect + `chat_scrim_steps = 24` (`chat_overlay.h:85`) banded rects = **25 per frame** | **PRIMITIVE - gradient quad** | The clearest case in the tree where per-vertex colour buys LOOK, not just call count: 24 discrete bands become one true gradient, in 2 draws. |
| 9 | `ui_controls.cpp:610-618` dropdown popup scrollbar | 2 plain rects, `track_w = 2`, file-local `field_border` (`:38`) and `caret_color` (`:41`) | **KIT** | Its own item - see section 8. Not shapes, not icons. |
| 10 | a failed / blocking form or dialog (`ui_colors.h:39-40` `form_bad`, `:50` `dialog_bad`) | severity carried by **colour alone** | **GLYPH** | `warning` 0xE002 (8.26 x 7.12) and `error` 0xE000 (7.49 sq) both render well at the *existing* 9 px binding, and glyphs 2 and 3 cost **zero** atlas growth. Adds a second, non-colour channel to severity. Needs a draw site first. |
| 11 | a confirmation surface ("saved", "applied") | nothing today | **GLYPH, deferred** | `check_circle` 0xE86C is cheap but would be the 4th glyph and quadruples the atlas. No surface asks yet. `ui_icons.h:29-30`. |
| 12 | `panel.cpp:8-11`; `npc_dialogue_bar.cpp:477-480`; `ui_controls.cpp:72-75` | a 1 px rect outline as 4 `fill_rect`, **three separate copies** | **RECT + KIT** | They ARE rectangles - rule 3. But `stroke_rounded_rect(target, area, 0, line)` is already byte-identical to all three: at r=0 it draws exactly those four edges (`content_box.cpp:517-520`) and the corner loop runs zero times. **The helper already exists and three sites are not using it.** No new API. |

### Under `DEF_CLAUDE_TESTING` - diagnostics, not chrome

`in_game_screen.cpp:4855` onward is all debug (`draw_path_debug`, `draw_tile_grid`, `draw_tile_tints`,
`draw_light_overlay_world`). The dotted bearing ray (`:5102-5106`) and the shadow ray (`:5117-5123`) are
`ray_dot`-sized rects stepped along a vector - textbook lines. They become one `draw_line` each **if and
only if** the primitive already exists; they are never a reason to build it. Not scheduled.

---

## 8. The dropdown popup's second scrollbar - an independent UI-kit item

Flagged at `icon_audit.md:184`; it is neither a shape problem nor an icon problem and is listed here as
its own thing.

`scroll_view::end` draws the baked 9-slice rail and thumb (`ui_controls.cpp:186-187`) from
`ui_widgets` frames 84-110 (`asset_ids.h:175-185`). Thirty lines later in the same file,
`dropdown::render_popup` (`ui_controls.cpp:610-618`) hand-rolls a second scrollbar out of two `fill_rect`
in two **file-local anonymous-namespace colours** (`field_border` at `:38`, `caret_color` at `:41`) that
are not in `ui_colors.h`. Two scrollbars, two looks, one file.

`render_popup(renderer&, sprite& kit, font&)` (`ui_controls.h:138`) **already receives the kit sprite**.
It simply does not use it. The fix is `draw_nine_slice` with `rail_frames` / `thumb_normal_frames`, the
arrays already declared at `ui_controls.cpp:55-67`.

**The one thing that needs a decision before it is written:** the kit rail is `scrollbar_width = 8`
(`ui_controls.cpp:26`) with `scrollbar_min_thumb = 18` (`:28`); the popup's is 2 wide with a minimum of 8
(`:613`, `:615`). Adopting the kit widens the popup's right gutter from 2 to 8 logical px, which eats into
the option text column (`option_rect` gives a row the full popup width, `:550-555`). Either
`popup_rect` widens or the option text insets. That is a look decision, not a code one.

---

## 9. The keep list - what stays a rectangle or stays baked art, and why

**"Convert everything" is the failure mode of this plan.** Most of the client is correct as it stands.
`icon_audit.md` sect. 4 is the icon keep list and holds unchanged - a primitive is no more an argument for
throwing away authored art than a glyph was. What follows adds the *shape* keep list.

**Stays a rect (rule 3 - it genuinely is a rectangle, or is too small for either to help):**

1. **Both chat scrubbers** - `chat_overlay.cpp:1390-1405` (log) and `:1654-1669` (picker). A scrubber's
   height encodes the content ratio; it is a rectangle whose size means something. The geometry is
   4 / 2 / 1 logical px (`chat_overlay.h:74`, `:77`), below any curve's legible floor. The log's track is
   deliberately unpainted (`:1386-1389`) - do not "complete" it.
2. **The chat resize grip** - `chat_overlay.cpp:1408-1438`. Six axis-aligned bars at
   `chat_grip_size = 9` (`chat_overlay.h:203`). They are rectangles. `icon_audit.md:185` searched all
   2182 names and found no matching glyph, and an AA fringe on a 1 px axis-aligned bar makes it blurrier,
   not better.
3. **Both text carets** - `text_box.cpp:422`, `npc_dialogue_bar.cpp:557-560`. A blinking 1 px insertion
   bar is a rectangle.
4. **The minimap fallback player dot** - `minimap.cpp:221-223`. A circle is tempting and wrong: this is
   the no-sprite fallback, and making it prettier than the real marker (`asset_ids.h:147`, drawn rotated
   at `minimap.cpp:215-216`) inverts which one looks authored.
5. **Every field box, option hover fill, selection plate, dim veil, tile tint and vital / EXP bar fill**
   (`ui_controls.cpp:70-77`, `:604-607`; `settings_screen.cpp:1045-1046`; `asset_ids.h:124-139`). All
   rectangles. All correct.
6. **The scrim's solid hold band** - `chat_overlay.cpp:1355-1357`. Only the 24-step ramp beside it
   becomes a gradient; the hold really is a solid rect.
7. **`chat_pill_radius = 0` and `chat_chip_radius = 0`** (`chat_overlay.h:114`, `:129`). These pass
   through `fill_rounded_rect`/`stroke_rounded_rect` but short-circuit to a single `fill_rect`
   (`content_box.cpp:495-499`). They are **square today by choice**, and converting the helper must not
   change that.

**Stays baked art (authored chrome and content - not a shape problem at all):**

8. **Every close button, the checkbox, the character-creation steppers, the tab and kit buttons, the
   9-slice scrollbars** - `asset_ids.h:247-251`, `:82-84`, `:154-155`, `:91-102`, `:164-166`,
   `:267-271`, `:175-185`. Multi-state authored art carrying the 1999 Citadel look. Full reasoning at
   `icon_audit.md:197-212`.
9. **All game art** - stance toggle, minimap facing marker, level medallion, action-bar cells, item and
   spell icons, portraits (`asset_ids.h:129-131`, `:142-148`).
10. **The chat channel chips** - localized WORDS by design (`chat_overlay.cpp:44-47`, `:1518-1528`), and
    they must stay words: `ui_colors.h:64-67` records that faction must never be carried by symbol plus
    colour alone.
11. **The two `"..."` truncations** - `in_game_screen.cpp:250`, `shop_dialog.cpp:110`. Elided text
    mid-string, not an affordance.

---

## 10. What must be built, in order

Phases 0-4 are the client's own. Phase 5 crosses into project-owned files and must be split by the PM.

0. **BLOCKER - prove untextured geometry draws.** Section 11. A ~15-line probe, not a design. Nothing
   below starts until it passes.
1. **`renderer::draw_geometry` + `sdl_renderer::draw_geometry` + `src/client/shapes.{h,cpp}`.** The
   tessellator, `edge::crisp` as the default, the derived feather. **No call site converted.** Verify by
   drawing one of each shape on the settings Debug category, beside the existing icon probe
   (`settings_screen.cpp:1110-1116`), under `DEF_CLAUDE_TESTING`.
2. **Re-implement `fill_rounded_rect` / `stroke_rounded_rect` on the tessellator.** Signatures unchanged
   (`content_box.h:99`, `:103`). **Zero call-site edits**, and three surfaces - the emoji picker panel,
   the item tooltip and the hint tooltip - get anti-aliased corners at once, while the two radius-0 sites
   keep their square look. This is the single highest-leverage change in the plan and the reason the
   phases are ordered this way.
3. **The dropdown caret -> `fill_triangle`.** One function body, `ui_controls.cpp:80-95`.
4. **The icon bake warning.** `font.cpp`, right after `stbtt_PackFontRanges` (`:217`). Always on, every
   build. Independent of everything else; could go first if it is wanted sooner.
5. **The codepoints deliverable** (section 6), split by owner: the generator in `src/tools/scripts/` and
   the `external/fonts/readme.md` row are **project work**; the `general.hba: data/icon_codepoints.json`
   entry, the `ui_icons.h` name/codepoint table, the `DEF_CLAUDE_TESTING` cross-check and the
   `ui_icons.h:14` pointer fix are the client's.
6. **`warning` + `error_mark` baked**, once a severity surface asks for one. Two lines at
   `ui_icons.cpp:14`; zero atlas growth. Do not do it before the draw site exists.
7. **The dropdown popup scrollbar onto the kit rail** (section 8). Independent of phases 0-6; can land any
   time the gutter-width decision is made.
8. **The chat scrim gradient and the rain streak line.** Both are look-and-call-count wins, and both touch
   files with work in flight - `chat_overlay.cpp` is untracked on this branch, and `weather.cpp` carries
   the lighting rework's notes. They go last.

---

## 11. Blockers to clear BEFORE starting

- **Nothing in `src/` has ever called `SDL_RenderGeometry` with a null texture.** `render_quad` always
  passes one (`sdl_renderer.cpp:1906`). Untextured geometry must be proven to draw on the backends we
  actually ship before a single call site is converted. This is not paranoia: `renderer.h:400-418`
  records at length that this codebase has already been bitten by a GPU driver silently swallowing draws
  that reported success at every other layer. A probe that draws one magenta triangle and is LOOKED AT is
  the whole task.
- **The feather divisor must be confirmed against a scaled dialog, not just a screen.** `apply_ui_scale`
  runs after the tessellator (`sdl_renderer.cpp:2158-2161`), and UI scale caps at 150%
  (`graphics_settings.h:87-89`). A shape drawn inside `push_scale_about` at 1.5 with a
  screen-derived feather is 1.5 output pixels of fringe. Verify at 0.5, 1.0 and 1.5 before phase 2.
- **The generator's home is not the client's to create.** `src/tools/scripts/` and
  `external/fonts/readme.md` are project work (`CLAUDE.md`, the team table). Phase 5 cannot be dispatched
  to the client agent whole.
- **`chat_overlay.cpp` is untracked on `dev-0.0.3-chat-system`** (git status). Phase 2 is safe because it
  edits `content_box.cpp` only; phase 8 is not, and must wait for the chat work to land.

---

## 12. Traps

- **"Convert everything" is the failure mode.** The keep list (section 9) is most of the client. A fringe
  on an axis-aligned edge makes it worse.
- **A fringe measured in logical units is a blur.** 1 logical px is 2.25 output px at the 1920x1080
  default. Derive it (section 4.4); never write a literal.
- **A rounded rect is half straight and half curved.** Feather the arcs; SNAP the four straight edges.
  Feathering the straights puts a grey half-pixel along a panel border that is exactly 1 px today.
- **Do not restore rounding that was deliberately removed.** `chat_pill_radius` and `chat_chip_radius` are
  0. An AA rewrite is the easiest place in the world to change a look nobody asked to change.
- **"It drew nothing" is more often a wrong codepoint than a missing font.** `.notdef` has no outline in
  this face (measured), which is precisely why the failure is silent.
- **Do not bake a glyph before its draw site** (`ui_icons.h:26-30`), and do not build a cap or join with
  no caller. Same discipline, two materials.
- **Draw-call counts are not timings.** Every number here is arithmetic over the source. A performance
  claim needs Debug AND Release per `.claude/docs/performance_measurement.md`.
- **Material's geometric glyphs are drawn on a 24 px grid.** `arrow_drop_down` is 214 x 107 of a 512 em -
  10 x 5 px at 24. It was never meant for 9, and no binding size makes a typeface the right home for a
  triangle.
- **Three coordinate spaces, one call.** Logical under the UI presentation, world-logical inside the world
  pass (`sdl_renderer.cpp:946-949`), output pixels inside an overlay scope (`:936-948`). Decided by the
  scope, exactly as `fill_rect` is today.

---

## 13. Still open - needs a call

- **Settings-category iconography.** `settings_catalog.h:39-55` has no icon field; the nav is text plates
  (`settings_screen.cpp:1043-1049`). It is the one real candidate for a second icon binding, it costs an
  atlas step, and it is a modern-UI idiom that may simply not suit the 1999 look. The user's call, not a
  cleanup.
- **The popup scrollbar's gutter**, 2 px -> 8 px (section 8). A look decision.
- **`help` 0xE887 as a marker distinct from `info`.** Declared (`ui_icons.h:19`), unused, and nothing
  today needs to tell "explanation" from "guidance".
- **Whether the 52.2 KiB codepoint map should ship in release builds** at all, given nothing reads it
  there. Recommended yes (section 6); it is cheap and splitting it recreates the stale-pointer fault.

---

## 14. Discrepancies noticed in passing

Reported per the standing rule. None blocked this plan; none were changed.

- **`icon_audit.md:278-281` is wrong about the TTF's glyph names** and is corrected in section 6. Both
  font files are `post` format 3.0 and carry zero names; the OTF's names are in its `CFF` charset. The
  audit's inference that cu2qu dropped them is also wrong - there were never any to drop.
- **`ui_icons.h:14` cites a file that does not exist** (`MaterialIconsOutlined-Regular.codepoints`).
  Already recorded at `icon_audit.md:273-282`; scheduled for repair in phase 5.
- **`external/imgui` is vendored and referenced by nothing in `src/`.** The only match repo-wide outside
  `external/` is `src/tools/scripts/gen_third_party_notices.py`, i.e. we compile a licence notice for a
  dependency no project consumes. It is genuinely useful here as a *reference* for the AA fringe
  technique, but that is a reason to read it, not to keep it wired into the notices generator. Worth a
  decision from the user, since `external/` is not the client's to prune.
- **`helbreath_game.cpp:43-46` still says an icon glyph's em square "IS the icon's on-screen size".** True
  of the advance, false of the ink - `info` is 426/512 of the em and `arrow_drop_down` 214 x 107. Already
  reported at `icon_audit.md:283-289`; repeated because sections 5 and 7 both turn on it.
- **`content_box.cpp:537` and `:545` each resolve the same codepoint through `find_sparse` every frame.**
  Harmless at one glyph (a `lower_bound` over a 1-element array, `font.cpp:131-139`); on record in case
  the baked set grows. From `icon_audit.md:290-292`.
