# fonts

The third-party FONTS the client ships, with their licences. Vendored here for the same reason as
every other `external/` dependency - so the upstream files are on hand without having to open an
archive, and so their licences sit beside them (rule 4 in `../readme.md`).

The client does NOT read these at runtime. All game data lives inside the `.hba` archives
(`.claude/docs/assets.md`), so the copies the game actually loads are entries inside
`stage/client/data/general.hba`. These are the SOURCES those entries were made from - keep them in
step if a font is ever updated or added.

| File | Archive entry | Licence |
|---|---|---|
| `OpenSans-Regular.ttf` | `fonts/open_sans.ttf` | OFL 1.1 |
| `OpenSans-Bold.ttf` | `fonts/open_sans_bold.ttf` | OFL 1.1 |
| `OpenSans-Italic.ttf` | `fonts/open_sans_italic.ttf` | OFL 1.1 |
| `OpenSans-BoldItalic.ttf` | `fonts/open_sans_bold_italic.ttf` | OFL 1.1 |
| `OpenSans-SemiBold.ttf` | `fonts/open_sans_semibold.ttf` | OFL 1.1 |
| `OpenSans-SemiBoldItalic.ttf` | `fonts/open_sans_semibold_italic.ttf` | OFL 1.1 |
| `OpenSans-Light.ttf` | `fonts/open_sans_light.ttf` | OFL 1.1 |
| `OpenSans-LightItalic.ttf` | `fonts/open_sans_light_italic.ttf` | OFL 1.1 |
| `MaterialIconsOutlined-Regular.ttf` | `fonts/material_icons_outlined.ttf` | Apache 2.0 |
| `MaterialIconsOutlined-Regular.otf` | *(not shipped - see below)* | Apache 2.0 |
| `Noto-COLRv1-noflags.ttf` | `fonts/noto_emoji_colr.ttf` | OFL 1.1 |
| `black_chancery.ttf` | `fonts/black_chancery.ttf` | Public domain (stated in the font's own name table) |
| `avqest.ttf` | `fonts/avqest.ttf` | Freeware - no licence text from the author exists here; accepted on the directories' freeware listing by the user, 2026-09-15 |

## The colour emoji face

`Noto-COLRv1-noflags.ttf` is Noto Color Emoji v2.051 in the **COLRv1** flavour (layered vector
glyphs plus a `CPAL` palette), the flag glyphs removed. Two properties make it the one that works
here: it still carries `glyf`/`loca`, so `stbtt_InitFont` accepts it at all, and its colour is COLR
rather than embedded bitmaps, so it rasterizes to any size crisply. The client renders it through
`external/colr_truetype`; only the codepoints `general.hba: data/emoji.json` lists are baked (read by
`src/client/emoji_store.cpp`), because the face carries 1463 emoji and each is a full-colour picture.

## The Material Icons conversion

Upstream ships the Outlined style as an **OTF with CFF (PostScript) outlines**; the filled style is
the only one with a TrueType build. Both files are kept here: the `.otf` is the untouched upstream,
the `.ttf` is our conversion of it, so the derivation is visible rather than implied.

The conversion (cubic CFF curves -> quadratic TrueType, via fontTools + cu2qu) exists so the client
ships ONE font format. Apache 2.0 section 4(b) requires stating that a file has been modified; that
statement is reproduced in the generated `THIRD-PARTY-NOTICES.txt`, not only here, because that is
the file the end user receives.

Note stb_truetype CAN rasterize CFF outlines (it has had CFF support since 1.15), so the conversion
is a shipping-format choice, not a technical necessity.

## Licences

`open-sans-OFL.txt`, `material-icons-Apache-2.0.txt`, `noto-emoji-OFL.txt`,
`black-chancery-public-domain.txt` and `avqest-freeware.txt` are read by
`src/tools/scripts/gen_third_party_notices.py`, which compiles every vendored licence into
`stage/client/licenses/THIRD-PARTY-NOTICES.txt`. They live here rather than under
`stage/client/licenses/` because everything in `stage/client` DEPLOYS: these are the generator's
inputs, and only its output belongs in the shipped tree.
