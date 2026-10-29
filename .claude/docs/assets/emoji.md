# assets sect. 5 - the emoji set (`general.hba: data/emoji.json`)

*Part of `.claude/docs/assets.md` (the index). Read before adding or changing an emoji shortcode or codepoint.*

The emoji the client ships are **data, not code**. The file is one flat object mapping a shortcode to
a Unicode codepoint, and nothing else:

```json
{
  // faces and emotions
  "smile": "1F600",         // GRINNING FACE
  "skull": "1F480",         // SKULL
  "heart": "2764"           // HEAVY BLACK HEART
}
```

- **Codepoints are uppercase HEX STRINGS**, never literal emoji characters. That keeps the repo-wide
  ASCII-only rule intact all the way through: the file survives any editor, diff and terminal, and
  nothing in `src/` ever holds an emoji character. `//` comments are allowed (the loader parses with
  nlohmann's `ignore_comments`, same as `lang.json`), so entries are grouped under section headings
  and each carries its Unicode name.
- **A shortcode is lowercase ASCII letters, digits and underscores only.** That is the lexical rule,
  not a style preference: it is what lets the chat parser recognise `:name:` in a line without
  confusing it for an emoticon or a URL. Anything else is skipped at load with a warning.
- Malformed entries never fail the load - a bad codepoint, an illegal shortcode or a duplicate logs
  and is skipped, and the rest of the set still reaches the player.

`src/client/emoji_store.{h,cpp}` reads it at boot and is the single source of truth for both
consumers: the codepoint list the colour atlas bakes, and the shortcode lookup chat substitution
uses. Nothing else should hold a hardcoded emoji codepoint.

Two things worth knowing before adding entries:

- **The list IS the atlas.** The shipped face carries 1463 emoji and each is a full-colour picture
  rasterized at the display density, so the bake grows with the set. The store caps it at
  `emoji_store::max_baked_emoji` (256) and warns rather than baking a set that would cost tens of
  megabytes of texture.
- **Verify a codepoint is in the face before adding it.** Not every emoji is present, and a missing
  one is a silent gap on screen plus one warning line. Read the cmap of
  `external/fonts/Noto-COLRv1-noflags.ttf` with `python` + fontTools rather than trusting a
  codepoint chart - and check the glyph is actually painted by the font's `COLR` table, because a
  cmap entry with no colour layers rasterizes to nothing.

The dev probe on the settings screen's **Debug** category draws the whole set (a `DEF_CLAUDE_TESTING`
build only). It is the cheapest way to confirm an edit landed: a colour atlas can only be checked by
looking at it.
