# fonts and text - why the glyph atlases, placement and wrapping work the way they do (BUILT)

_Part of the decisions ledger. Index: `.claude/design/decisions.md`. Read before touching `font.cpp`,
`font_cache`, the emoji/icon faces, or how text is placed and wrapped. Display-scale context (why every face
is TTF and re-baked at the output density) is `display-scaling.md`. Moved out of source comments by the
2026-09-29 rationale pass; each bullet keeps the why, not the mechanism._

_Size assessment (2026-09-29, documentation_standards sect. 1): KEPT WHOLE for now - a reader comes for one bullet, but the sections share the atlas-density vocabulary. Natural split if it grows: `fonts-and-text/{atlases,font-cache,emoji-and-text-box}.md` under this index._

## atlases: one white-plus-alpha atlas serves every tint

- **Bake density must equal draw density.** The atlas is NEAREST-sampled, so a glyph is crisp only when its
  bake density equals the density it is drawn at (`font_to_window == m_atlas_scale`). Baking logical-sized and
  letting the presentation magnify would be a visible resample. So every face, sparse ones included, is baked
  at the OUTPUT pixel height and RE-baked (same rasterizer that built it) after a display or UI-scale change,
  or it goes soft. Metrics stay in LOGICAL units (atlas value / device_scale) so layout is scale-independent.
- **`m_atlas_scale` is committed LAST, and a re-bake commits atomically.** All fallible work (atlas overflow,
  texture creation) is done first, so a failed re-bake leaves the previously-working atlas with its matching
  scale intact instead of a half-swapped pair.
- **Text and icon atlases are white glyphs plus alpha** and are tinted at draw time, so one atlas serves every
  colour. Icon glyphs are scattered through the Private Use Area, which is why icons use `PackFontRanges`
  (explicit codepoint array) rather than `BakeFontBitmap` (contiguous range). A sparse face bakes ONLY the
  codepoints listed (sorted + deduped so lookup can binary-search); an ASCII-style range bake would miss them
  or bake an enormous atlas of nothing.
- **The emoji atlas is the opposite: full colour, never tinted.** COLRv0/v1 glyphs are painted multi-layer
  images with their own palette, so `draw_emoji` takes no colour (only an `alpha` fade, e.g. a fading
  notice). stb's packer rasterizes monochrome coverage only, so the bake goes through `colr_truetype` and
  shelf-packs the results itself. `colr_InitFont` is checked for COLR + CPAL: without them every glyph
  would rasterize to nothing, and a silently empty atlas is far harder to diagnose than the thrown error.
- **colr returns PREMULTIPLIED RGBA; the bake un-premultiplies.** Every texture in the client is straight
  alpha (the renderer blends SRC_ALPHA / 1-SRC_ALPHA); un-premultiplying once here beats teaching the
  renderer a second blend mode for one font.
- **The emoji atlas is sized from the glyphs actually rasterized, not an em-square estimate**: a colour
  glyph's box comes from its COLR clip list and is routinely larger than the em. Every bitmap's real size is
  known before the atlas is sized or any member committed. One transparent pixel of gutter between glyphs
  means a NEAREST sample at a glyph edge never picks up its neighbour. The packer is a plain shelf pack -
  the set is a handful of similar glyphs, so the wasted strip is negligible and simplicity wins.
- **Icon atlas sizing** is a grid of em-sized cells with slack for the packer's own spacing, rounded up to a
  power of two (square power-of-two keeps the texture friendly to every backend). The base text atlas is good
  for a ~40 px bake over 95 glyphs and `bake_truetype` grows it proportionally with device scale.
- **`icon` vs `emoji` are the two rasterizers of a sparse face** (`sparse_face`). Neither is ever text
  (both are drawn by codepoint through `draw_icon`/`draw_emoji`), so neither appears in a string literal and
  the ASCII-only source rule is untouched. A missing codepoint is a no-op: a gap, never a wrong glyph.
- **Cost is reported per bake.** `font` exposes its atlas byte size (w x h x 4) so `font_cache` can report
  what each baked size costs and sum the resident set (coding standards sect. 14, the derived-bake cost rule).

## placement: one baseline on real window pixels

- **Glyphs snap to whole pixels in the FINAL presented space**, which includes any active dialog push-scale.
  Text draws in logical coordinates that `apply_ui_scale` then smooth-scales; aligning to the font's own grid
  only would let that re-scale knock each glyph off the grid by a different fraction - the per-character
  jitter/fuzz. So placement works in WINDOW px and back-computes the logical destination that reproduces it.
  While a UI-scale scope is active the pixel SIZE is also rounded to the nearest half/whole window pixel so
  scaled UI text never renders at a fuzzy fractional size; animated world text draws unscaled (ui == 1) so
  its smooth pop is left alone.
- **A glyph's y offset is NOT rounded per glyph** (staircase incident). At matching bake density the product
  is already whole (y_offset is the atlas's integer offset over `m_atlas_scale`), so the round was a no-op
  there. At any OTHER scale (the action bar's live size slider, popping damage numbers) it quantised each
  glyph's offset independently, two letters whose offsets differ slightly landed a whole pixel apart, and the
  line read as a staircase. The shared rounded baseline is what keeps the line on the pixel grid.
- **Icons and emoji use the same convention** as `draw_glyph_run`: position in DEVICE pixels off the shared
  baseline, then hand the renderer the logical box. Every term rides `scale`, so a glyph keeps its place inside
  a scaled run (a say bubble at the world's scale) instead of standing at full size beside shrunken text.
  `draw_icon` and `draw_emoji` differ only in modulation: WHITE at full RGB is an exact identity for the
  renderer's colour modulation, so the atlas's own painted colours reach the screen untouched.

## drop shadow and world text

- **The three-pass shadow is the original's** (`Game.cpp::PutString`, cBGtype 1): shadow colour at (0,+1),
  (+1,+1), (+1,0), then the text on top. **Its offset stays ONE LOGICAL PIXEL at every text scale on
  purpose** - it is a legibility lift off whatever world pixels lie under the glyph, not a measurement of
  anything in the world, and scaling it with the text would round it to nothing at the far zoom, exactly where
  the text is smallest and needs it most.

## word wrap: one algorithm, two measurers

- **The wrap algorithm is `font.h`'s, parameterised by how a candidate is measured.** `wrap_text_hanging` uses
  the face's own `measure_text`; the chat surfaces pass a measurer that also counts what an authored
  `:shortcode:` draws as (`emoji_text.h`). A line carrying emoji can therefore never wrap by one set of rules
  and draw by another.
- **The force-break helper exists because only ONE of two paths ran it.** A word wider than the whole column
  escaped the break whenever it was not the first word on its line, so "look at this <120 chars>" emitted one
  row nearly three times the column's width. Both paths now start a line through the helper, which
  force-breaks at the column edge for as long as the candidate is wider than the line.
- **The hanging indent is a SECURITY control, not typography.** A continuation row starting at column zero
  can be crafted to read as a fresh `[Name]:` line from another player, so only a message's first row may
  touch the left edge (`plans/completed/chat_system.md`). `first_width` is the first line's column,
  `continuation_width` every line after; pass the same value twice for a plain wrap. Never returns an empty
  vector.

## emoji in chat text (`emoji_text.h`)

- **A chat string is ASCII all the way to the wire; an emoji travels as its `:shortcode:` and becomes a glyph only
  at draw time** (`plans/completed/chat_system.md`). All three chat surfaces (faction log, input field, overhead say
  bubbles) measure, wrap and draw through this one place, so none can disagree about how wide a line is. An
  UNAUTHORED shortcode is never a token: it stays inside a text span and renders exactly as typed.
- **The shortcode is the edit unit.** A token's bytes are the whole `:shortcode:` including both colons, so one
  backspace takes all of it and a caret can never rest inside one (`prev/next edit unit` fall back to one character,
  so callers apply them unconditionally). The input line asks "does a token END here" after every keystroke: a
  closing colon that completes a shortcode is the moment it converts and the picker stops filtering.
- **The shortcode alphabet is `emoji_store`'s own lexical rule restated per CHARACTER** (lowercase ASCII, digits,
  underscore), because the scanner and the picker's back-scan need per-character tests - and it is what tells
  `:name:` from an emoticon or URL without a second, looser rule appearing elsewhere.
- **The token scan is exposed** because measuring, drawing and wrapping all walk the same tokens and none wants a
  vector allocated per row per frame.
- **Width is always the UNSCALED advance in logical px** (text through the body face, each token through the emoji
  face's own advance); a scaled drawer (say bubbles at the world's scale) multiplies, so a line is measured and
  wrapped once whatever it is later drawn at.
- **Emoji get NO drop shadow**: a colour glyph carries its own palette and a dark smear under it is not a lift
  (`draw_emoji` takes no colour for the same reason). `ink.a` fades the emoji with the row, so an aging log line and
  its emoji go together. The scaled draw makes text, emoji and the pen between them all ride the scale, so a mixed
  line stays one line; a say bubble belongs to a character and shrinks with its speaker when the camera zooms out.

## the emoji data set (`emoji_store`; filed 2026-09-30, wave 3 batch w3c3)

- **The set is DATA and codepoints are never characters.** `data/emoji.json` (in `general.hba`) is a flat map of
  `:shortcode:` to a hex codepoint string, the one source for the atlas bake and for chat substitution, so no non-ASCII
  appears in source or data. The face, the licensing and the bake-cap reasoning are `plans/completed/chat_system.md`
  "emoji". The hex parse is hand-rolled, not `std::stoi`: it must never throw, and a stray `0x` prefix or trailing text is a
  rejection, not a silent partial parse (upper and lower case are both accepted; only the authored style is fixed).
- **The bake list is deduplicated (two shortcodes may share a glyph) and sorted (the sparse face constructor wants it
  sorted), and the cap is applied AFTER the sort**, so the kept set stays stable across a reordering of the data file
  instead of depending on authoring order. The cap, `max_baked_emoji` = 256, exists because the full colour face (1463
  emoji) would need a texture in the tens of megabytes; 256 is far above any plausible authored set.
- **A bad entry costs one emoji, never the set**: a malformed entry is skipped with a warning (one bad line must not cost
  the player every other emoji), a missing file leaves the store empty and the client boots with no emoji, and a reload
  replaces the whole set. An EMPTY bake list must be checked by the caller, since the sparse constructor throws on one.

## `font_cache`: sizes on demand, faces pinned, six faces

- **Six shipped faces** (`font_face_count = 6`): the body face and its bold companion, the monochrome UI icon face,
  the COLOUR emoji face, and two decorative script faces - `title` (avqest: panel and dialog titles, NPC names) and
  `damage` (black_chancery: floating combat numbers). A face is the TTF BYTES plus how they rasterize; the SIZE is
  not part of it, which is the whole point of the cache. The two decorative faces are the TrueType originals of the
  1999 sprite-font banks (the same lettering the art was pre-rendered from); the banks were fixed pixel art that
  magnified with the world and could never be crisp at an arbitrary display scale (HB-0021, see `display-scaling.md`).
  Faces are labelled with their archive entry names so a bake log line names a file a reader can go and look at.
- **The cache retired a hardcoded second font family.** The dialogs kept a hand-rolled family that was this cache
  with exactly one extra entry, hardcoded. A surface needing a size no pinned binding covers now asks the cache
  (`fonts.at(face, logical_height, draw_scale)`) instead of resampling a close one - the whole fault the
  `dialog_font_*` set answered. `damage` is pinned at SCREEN density so the numbers rasterize on the display's own
  pixel grid rather than magnifying with the world.
- **Two densities, both live.** The client presents UI at screen density (display magnification alone) and dialog
  density (that times the UI-scale scope movable dialogs render through). A resolution change moves the first, the
  UI-scale setting the second, so a pinned binding records which it tracks and is re-baked IN PLACE.
  `set_device_scale` (display changed) drops every LAZY entry and re-bakes pinned ones - CORRECTNESS, not
  reclamation, since a stale-density atlas is a visible resample. The dialog-scale path re-bakes only DIALOG-density
  bindings: it takes `device_scale` alongside because dialog density is the PRODUCT, and the display scale can have
  moved without a display-changed notification (an aspect/presentation change that leaves the output size alone).
  Screen-density bindings are deliberately NOT re-baked from there - that would sharpen screen text at a moment it
  never used to change; they keep their key until the display path recomputes it. Lazy entries keyed on the old
  dialog density stay (still correct for the size they hold) and age out through the insert-time cap.
- **`at()` vs `pin()`.** `at()` is lazy and its reference is valid only until the next `at()` that MISSES - draw and
  let go, NEVER store it (an LRU eviction would leave it dangling). `pin()` is the long-lived binding
  (`screen_context`'s `font&` members): stable address for the cache's life, never evicted, re-baked in place, so the
  reference survives resolution and UI-scale changes. Both share one table, so a lazy request landing on a pinned
  size reuses that atlas. `at()` never throws (it runs inside render): a failed bake falls back to the nearest
  already-baked size of that face, which is what every surface drew with before the cache - the worst case is the old
  behaviour, not a crash. `pin()` is deliberately not wrapped: a pinned bake failing is a failed font load, already
  fatal. A failed in-place re-bake leaves the previous atlas working and the entry keyed as it was.
- **The size key is HUNDREDTHS of a pixel, as an INTEGER.** A float key never reliably compares equal (0.1 + 0.2 !=
  0.3), so lookups would miss and the cache would re-bake forever - the leak quantisation prevents; and the scale chain
  is CONTINUOUS (`ui_scale * 0.75`, `action_bar_scale * 0.95`, display magnification), so a bucket must absorb the
  near-identical sizes it lands on. Hundredths rather than whole pixels because fractional sizes are legitimate (15.5
  logical px, or 25.3125 device px honoured as 25.31); the residual is at most half a hundredth, three orders of
  magnitude below where the rasterizer's integer glyph boxes shift, so quantising cannot move layout. An entry's
  device scale is the exact ratio of its two key integers, so the density is reproducible from the key alone; a scale
  at or below the minimum usable is a caller error and keeps the previous one rather than dividing by it.
- **The lazy cap is 16 atlases (`max_lazy_font_atlases`), pinned entries not counted.** It was sized as "four shipped
  faces times four sizes in flight" - there are six faces now and the cap is unchanged. A single frame touches at most
  a handful of distinct (face, size) pairs, so LRU never evicts what the frame in progress draws from, and a caller
  feeding a continuously varying size degrades into eviction churn rather than exhausting VRAM. It is self-contained:
  it fires only on insert and needs no scheduler. LRU order is a counter, not a clock (two lookups in one frame are
  indistinguishable by time but strictly ordered here).
- **Reclamation is not this class's job.** It records what a reclaim pass needs (per-entry last-used, count, atlas
  bytes summed from sizes recorded at bake, not queried from the GPU) and exposes `drop`/`drop_idle`, but runs no timer:
  reclaiming idle cached data belongs to one system serving every cache. The wall-clock stamp only tracks LOOKUPS, so a
  PINNED entry (drawn through the long-lived reference that never comes back through the cache) reads as idle however
  hard it is drawn - harmless since pinned entries are never reclaimed, but a reclaim pass must not read it as disuse.
- **Emoji is held to its two pinned entries**, an exception to the size-per-request rule: its atlas is FULL COLOUR
  across the whole baked set (roughly an em square per glyph), so a per-size copy is the memory blow-up
  `emoji_store`'s `max_baked_emoji` cap exists to prevent (`max_emoji_atlases = 2`). A request matching neither pinned
  size reuses the nearer one. It went from lazy to PINNED when chat emoji shipped - the chat surfaces draw it every
  frame, and a full-colour atlas minted lazily is one an LRU eviction can take from under a caller. Say bubbles draw
  through the pinned binding directly (they sit outside every scale scope, so screen density is their density); the
  scaled chat block asks the cache for its own size and lands back on the pinned one whenever the scale is 1. If
  `data/emoji.json` produces no codepoints the face registers as a plain TEXT face cut from the body bytes (the sparse
  bake rejects an empty list): every `draw_emoji` is a silent no-op and `measure_emoji` reports 0, so the client boots
  with no emoji rather than not booting over a data file.
- **Thrash report and layout.** A cache that quietly re-bakes every frame is invisible from outside and just sags the
  frame time; a burst of evictions (`thrash_eviction_threshold = 8` in `thrash_window_seconds = 5`) warns and names
  the size, which with hundredths keys is a caller passing a continuously varying height. Testing builds only, but the
  eviction counter is kept in EVERY build so the class layout is identical with and without `DEF_CLAUDE_TESTING` - a
  struct that changes shape between configurations is an ODR trap, and the codebase has been bitten by a guard that let
  one configuration compile while the other broke. `dump` (per-entry face, sizes, pinned/lazy, idle, bytes, totals) is
  for the agent bridge: a size cache can only be checked by looking at what is IN it (every surface still resolves to
  its old size; a lazy request reused an atlas rather than minting one). Each bake reports its cost with the glyph
  count standing in for "input megapixels" (the input is vector outlines), alongside wall time and atlas bytes.
- **Stale facts caught by this pass.** The removed `font_cache` comments said "four faces" and "the emoji face is
  deliberately not pinned (nothing draws emoji every frame yet)". Both were out of date: six faces, and emoji IS pinned
  (`screen_context` pins it at screen density and `emoji_store::emoji_face_height`). The boot pins cover the
  text/icon/emoji faces at both densities, so the "nothing to fall back to" case is now only a face with no baked entry
  at all.

## the text box (`text_box`)

- **The emoji-token opt-in changes nothing for any other field** (`set_emoji_face`, default nullptr = off; the borderless
  `set_chromeless` look is likewise off by default, so it changes nothing elsewhere). With it on, a `:shortcode:`
  draws as one colour glyph and edits as ONE unit: one backspace takes the whole thing, the caret never rests inside it,
  and a click snaps to its nearer edge (stepping by edit unit rather than by byte is what stops a click landing inside
  one). The stored value stays unchanged ASCII, so `max_length` counts the bytes that will be SENT, not the glyphs
  shown; a picker insert (`replace_range`, REFUSED when it would exceed the cap) therefore obeys the same byte budget as
  typing the shortcode by hand and cannot smuggle a line past the limit.
- **A masked field never becomes an emoji unit**: it shows one star per byte, so a shortcode inside it is not a glyph
  and must not be one edit unit either - the star count would stop matching the password. The agent bridge's widget
  report masks a masked field's value for the same reason: a password belongs in neither a window nor a transcript.
- **The chat input line is a text box on a transparent overlay** (a channel chip plus a gold hairline and nothing
  else, `plans/completed/chat_system.md`), which is what the no-fill/no-border mode is for. It rides `ui_scale`, so it
  re-points at a different baked size per frame (`set_font`) and must never keep the atlas reference across a frame
  (`font_cache::at`); metrics are logical either way, so this cannot move the caret or the box. Character-name fields
  restrict input to letters and digits because the server enforces the same rule - this keeps invalid input from ever
  being sent. `get_caret` is a BYTE index because the emoji picker scans back from it for the opening colon.
- **Bounds are re-set every frame** by a dialog that only knows its field rect once its centred panel position is
  known (`set_bounds` resets the horizontal scroll so the short value stays visible); `bounds()` is the counterpart
  for a caller that must REPORT the rect (widget discovery).

## icons and the dialog-density fonts

- **The icon bake list is deliberately NARROWER than the declared constants** (`ui_icons.h`): each codepoint actually
  baked rasterizes into every icon atlas at every density, so only glyphs with a draw site today are baked. Declaring a
  constant is free; baking it costs. A glyph left out simply does not draw (a gap, never the wrong shape), so add its
  line to `baked_codepoints()` with its first draw call. Icons are named integer CODEPOINTS, never characters, so no
  non-ASCII appears in source. The face is Material Icons Outlined (Apache 2.0), shipped as
  `fonts/material_icons_outlined.ttf` in `general.hba`, licence text in `stage/client/licenses`.
- **Dialog fonts are the same faces baked at the dialog UI scale's density** (`dialog_font_*`, pinned `font_cache`
  entries) so dialog text renders sharp when the dialog windows scale down, rather than a downscaled copy of the
  full-size atlas. Logical metrics match the originals, so dialog layout is unchanged; only sharpness differs. The UI
  scale change re-bakes them IN PLACE and the references stay valid.
- **Where the density product shows up (index, 2026-09-30).** Draw density is the PRODUCT of every scale between the atlas and
  the pixel, so each surface's size-cache chain differs. HUD numbers: glyph fit x action-bar scale, no UI scale, because the
  HUD is outside any scope (`hud-bar.md`). Dialog text: screen x effective UI scale, the `dialog_font_*` set. A tooltip or
  hint: the dialog-density face, its scope being its window's (the 1.33x fault, `dialog-base-and-routing.md`). The inventory
  count badge and the shop's drag-to-sell cue: scope x post-scale, both in the chain (`inventory-interaction.md`,
  `spell-book-and-shop-windows.md`). The big map: screen density, because it opts out of the UI scale (`map-windows.md`).


## the shipped faces, their licences, and the boot pins (`helbreath_game.cpp`)

- **Every face is redistributable and NO proprietary font is loaded or shipped.** Body: Open Sans (SIL OFL 1.1). Icons:
  Material Icons Outlined (Apache 2.0). Emoji: Noto Color Emoji COLRv1 (OFL 1.1). Their licences travel in
  `stage/client/licenses`, which the client deploy copies next to the exe. **Open Sans took over from Tahoma**: the
  original renders its text in Tahoma 16 px (`DXC_ddraw.cpp` CreateFont), but Tahoma is Microsoft's and carries no
  redistribution grant - shipping it inside the archive had been a licence violation. (The decorative `avqest` and
  `black_chancery` faces are the TrueType originals of the 1999 sprite-font banks; their licence status is not recorded
  in the removed comments - check `stage/client/licenses` before a release.)
- **Sizes are chosen to keep what the player always saw.** The two decorative script faces sit at 20 logical px because
  that is the glyph box the sprite-font banks they replaced were pre-rendered at (bank 00 was a uniform 20 px), so
  titles and damage numbers keep their on-screen size - only the crispness changed. The icon face's bake height is
  deliberately smaller than the 14 px body text: icons are inline MARKERS beside a label, read as an annotation on the
  words rather than another word (an icon glyph is an em square, so the bake height IS its on-screen size). The kit
  button label is the same body face at 11 px - "a size is an argument, not a font".
- **Boot order.** The `.hba` set is mounted first (file-backed and lazy, so mounting every archive incl. the split
  minimaps is cheap; every shipped asset - fonts, data JSON, sprites, audio - reads from it). The emoji set is DATA
  (`general.hba: data/emoji.json`) and is read BEFORE the fonts, because the colour emoji atlas bakes exactly the
  codepoints it lists. A failure there is deliberately NOT fatal: the store is left empty and the emoji face falls back
  to one that carries no emoji, so a broken data file costs the emoji rather than the client. Fonts, the loading/splash
  screens and their widgets load first and synchronously so something is on screen from the first frame; everything else
  loads under the loading bar (`client-architecture.md`).
- **Dialog bindings pin at the EFFECTIVE UI scale, not the raw setting.** Dialogs render through `effective_ui_scale`
  (the raw value times `ui_scale_reference`); pinning at the raw value would leave every dialog glyph baked at one
  density and drawn at 0.75x of it - a resample rather than a 1:1 blit, and it would break the exact cancellation in
  `draw_glyph_run` that keeps a line's glyphs on one baseline. The dialog density is `display_scale * ui_scale`, with the
  display scale read LIVE (a presentation change can recompute it without changing the output size). The eight
  `screen_context` bindings (regular, bold, label - the body face at a smaller LOGICAL size - icons and title, plus the
  pinned damage and emoji faces) keep their references valid while the cache re-bakes in place. A failed re-bake stays inside the
  cache (the old atlas survives; this runs from the main loop, outside the entry-point try/catch) and the session keeps
  playing on previous-scale text. Every face is in the cache, including the two decorative ones, so a display change
  re-bakes all of them - no fixed-resolution font sits outside it.
- **The emoji face's pin costs 12.79 ms and 256 KiB, measured.** At the 1920x1080 default (x2.25 device scale, 60
  authored codepoints): a 256x256 colour atlas = 256 KiB, baked once at boot and again on a resolution change. That is
  well under the ~25 ms / half a mebibyte an earlier note quoted for pinning it at BOTH densities. It is pinned at
  SCREEN density only, not on the both-densities list, because that function runs for both densities and the emoji face
  has no dialog-density consumer (say bubbles draw at screen density; the scaled chat block resolves its own size through
  the cache). Pinning also mints it under the loading screen instead of on the first line somebody types. The `damage`
  face is pinned at SCREEN density because the numbers draw in the UI overlay pass, which puts them on the display's own
  pixel grid instead of magnifying with the world the way the fixed-resolution sprite bank did.
- **UI screens' backdrops load LINEAR; `ui_widgets` chrome stays NEAREST.** `ui_widgets` art is baked
  `bake_density` times its on-screen size and drawn at `atlas / bake_density` (the archive stays resolution-agnostic).
- **The colour path is checked by LOOKING.** The Debug settings page draws a SAMPLE of the baked emoji set (the
  heading reports the full count, which is what proves the data reached the atlas) beside the monochrome icon set,
  because a colour atlas can only be verified visually: a wrong channel order, a lost premultiply or a stale bake density
  all still produce a texture, just the wrong one. It draws only a sample because drawing the whole set (dozens) buried the
  settings panel behind emoji. Testing builds only. **Stale in the removed comment: "the colour face has no pinned binding
  (nothing draws emoji in a release build yet), so the probe mints it through the LAZY path"** - emoji is pinned now (see
  above), so the probe reads the pinned binding.


## the stb_truetype vertex override (`stb_config.h`)

- **`colr_truetype` needs stb's vertex type as FLOATS.** It rasterizes COLRv0/v1 colour glyphs by TRANSFORMING glyph outlines (COLR
  layers carry affine transforms), which stock stb's 16-bit integer vertex cannot express; its documented usage pre-defines the
  vertex as float coordinates before stb_truetype is compiled (stb explicitly supports this via `#ifndef stbtt_vertex`). The struct
  name and the two macros are verbatim from `colr_truetype.h`'s usage block - do not rename them.
- **The config lives in ONE header that every TU including `<stb/stb_truetype.h>` must apply, byte for byte, BEFORE it (never
  after).** stb_truetype's vertex type is baked into its public header, so two TUs disagreeing about it is a silent ODR violation
  that links fine and misbehaves at runtime. The single stb_truetype implementation TU is `truetype_implementation.c` (shared with
  `colr_truetype`, C-only code that must compile in stb_truetype's own TU); `stb_implementation.cpp` keeps the image codecs.

