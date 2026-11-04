# rich text: formatted text, wrapping, lang templates, typewriter

_Entry of the UI kit index (`../ui-kit.md`, sect. 14). Read before drawing any text that is more than one plain run, or filling a lang.json template with arguments (HB-0481)._

**What it is.** `rich_text.h` is the single source of formatted text: one syntax for lang.json templates and chat,
parsed once, wrapped once, drawn per frame. `lang::format` / `lang::fill` fill templates. `ui_typewriter` is the
timing for a typed-out reveal.

## Text formatting (`rich_text.h`, HB-0481)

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

## Use it when / don't

- Any dialog body, tooltip row, status line, bubble or label with styles, colours, emoji or wrapping: go through
  `rich_text`. **Anything `rich_text` can express goes through it; no hand-rolled formatting** (user rule,
  2026-10-12: "If the preprocessor can do it, then it should be using the preprocessor. One source is better than
  30 different sources."). Touching old text code converts it; what `rich_text` cannot express stays separate with
  the reason stated.
- Server-authored content (item / creature / map names, descriptions) is passed as an ARGUMENT or with `no_syntax`
  and is never parsed.
- A one-line label with no formatting can use `font::draw_text` directly.
- A lang template with `{}` arguments and no layout: `lang::format(id, {args})`; with an explicit pattern:
  `lang::fill(pattern, args)`. Don't write a fifth one-argument formatter (the audit found four). Never fill a lang
  template with `std::vformat`: it throws on a malformed translation, where `lang::fill` leaves the placeholder
  visible (HB-0772). A template carries no format spec (`{:02}`, `{:.0f}`, `{:+}` are not placeholders to
  `lang::fill`): the code formats the number (`std::format("{:02}", seconds)`) and passes the text.
- "a / b" (durability, experience, HP / MP / SP): `lang::fraction(a, b)` (signed, template `world.fraction`). Drawn every
  frame: hold a `lang::fraction_text` and call `get(a, b)`, which rebuilds only when a number moves (the HUD bars, the
  shop's repair durability). Never write a `"{} / {}"` of your own (HB-0836).

## API

- `rich_text.h`: `faces{regular, bold, italic, emoji, scale, line_gap}`; `parse`, `layout(spans, faces, width)` (and a
  hanging-indent overload), `make(template, args, faces, width)`, `draw(target, laid, faces, left, width, top,
  align, ink, shadow, alpha)`, `align::left | centre`; `no_shadow`, `unwrapped_width`.
- Cached per surface: `rich_text::paragraph::layout(text, args, allowed, faces, width, inks = {})` re-parses and
  re-wraps only when the text, arguments, their inks, syntax, face, scale or width change; `laid()` returns the block.
- Whole-body helpers: `draw_centred(target, cache, text, args, allowed, face, line_gap, left, width, top, ink,
  shadow, inks = {})` (every dialog body in one call; returns the height drawn) and `draw_centred_in(target, cache, text,
  allowed, face, box, inset, ink, shadow)` (a hint in the middle of a box, e.g. an empty list's line).
- Arguments in their own colours (HB-0840): `parse(text, args, inks, allowed)` takes `argument_inks`, a span of
  `std::optional<color>`, one per argument (empty, or past the end = the surrounding ink); it is the shared parse's
  `argument_inks`, so the argument stays data and no template is rewritten. `template_text::argument_inks` carries
  them with a template; `paragraph::layout`, `draw_centred`, `message_popup_body` and
  `yes_no_dialog::set_message` pass them through, and `status_feed::push_inked` uses them (a tinted item's name in
  a feed line or the drop prompt).
- Single spans for edit fields: `measure_span`, `draw_span`. Emoji helpers `is_shortcode_char`, `emoji_ends_at`,
  `revealed_markers`; `visible_units(block | spans)` and `visible_length` count what a reader sees.
- `lang.h`: `lang::get(id)`, `lang::localized(id)`, `lang::format(id, {args})`, `lang::fill(pattern, args)`,
  `lang::inject(text, key, value)`.
- `ui_typewriter.h`: `ui_typewriter(hold_seconds, chars_per_second)`; `begin(total_units)` (pass
  `rich_text::visible_units`, so markup costs nothing), `update(step)`, `visible_count()`. Pure timing: the owner
  draws and wraps.

## Example

A dialog body, laid out once and drawn per frame (from `yes_no_dialog.cpp`):

```cpp
// header: rich_text::paragraph m_body;  std::string m_message;  std::vector<std::string> m_arguments;
rich_text::draw_centred(target, m_body, m_message, m_arguments, rich_text::all_syntax, ctx.dialog_font_regular,
                        message_line_gap, area.x, area.width, area.y + content_top_pad, ui_colors::panel_body);
```

A made-once block for a changing text: `m_block = rich_text::make(template_text, args, faces, width);` when the text or
width changes, then `rich_text::draw(target, m_block, faces, left, width, top, rich_text::align::left, ink,
ui_colors::text_shadow, 1.0);` per frame.

## Properties and variants

The allowed syntax is the property (`all_syntax` / `typed_syntax` / `no_syntax`); the faces carry bold, italic and
emoji. A new markup element is added to the parser once, and every caller gets it; don't add a second parser.

## Gotchas

- Measure once: `make` / `paragraph::layout` when text or width changes, never in `render()`.
- Strings are lang.json entries (client-authored UI text and shared enum labels), not literals; un-localized server
  content shows raw on purpose.
- A pinned face re-baked in place by a UI rescale keeps its address but not its metrics: `paragraph` handles that,
  a hand-rolled cache would not.
- The wrap cache is the paragraph; don't keep your own plain-text wrap cache (the audit found five).
- A newline (`\n`) is a hard row break (HB-0657): each extra one leaves a blank row, leading and trailing ones are dropped, and
  styles carry across the break. Chat never carries one (the server rejects non-printable bytes).

## Typewriter caret (HB-0772)

`ui_typewriter::draw_caret(target, x, y, line_height, ink)`: the caret block (`caret_width` 6, line height less
`caret_height_inset` 2) at the reveal head, blinking on the typewriter's own clock (`caret_blink_seconds` on, then
off; `begin` restarts it). The head comes from `rich_text::draw_revealed`. Never run a second blink clock beside it.
