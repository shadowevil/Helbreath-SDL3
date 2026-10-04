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
| `niramit_bold.ttf` | `fonts/niramit_bold.ttf` | OFL 1.1 |
| `gulim.ttf` | *(not shipped whole - see below)* | OFL 1.1 |
| `gulim_latin.ttf` | `fonts/gulim_latin.ttf` | OFL 1.1 |
| `wine_tahoma.ttf` | `fonts/wine_tahoma.ttf` | LGPL 2.1 or later |
| `wine_tahoma_bold.ttf` | `fonts/wine_tahoma_bold.ttf` | LGPL 2.1 or later |
| `avqest.ttf` | `fonts/avqest.ttf` | Freeware - no licence text from the author exists here; accepted on the directories' freeware listing by the user, 2026-09-15 |

## The colour emoji face

`Noto-COLRv1-noflags.ttf` is Noto Color Emoji v2.051 in the **COLRv1** flavour (layered vector
glyphs plus a `CPAL` palette), the flag glyphs removed. Two properties make it the one that works
here: it still carries `glyf`/`loca`, so `stbtt_InitFont` accepts it at all, and its colour is COLR
rather than embedded bitmaps, so it rasterizes to any size crisply. The client renders it through
`external/colr_truetype`; only the codepoints `general.hba: data/emoji.json` lists are baked (read by
`src/client/emoji_store.cpp`), because the face carries 1463 emoji and each is a full-colour picture.

## The Gulim subset

`gulim.ttf` is the whole upstream face (Version 2.21, 22,522 glyphs, 4,718,604 bytes), almost all of
it Hangul and CJK. The client bakes ASCII 32..126 of a text face and nothing else, so what ships is
`gulim_latin.ttf`: Basic Latin plus Latin-1 (192 glyphs, 29,856 bytes), hinting dropped because
stb_truetype has no hinting interpreter. No outline is altered. The OFL permits it, the face declares
no Reserved Font Name, and the generated notices say it is a subset. Re-derive it with fontTools:

```
python -m fontTools.subset external/fonts/gulim.ttf --unicodes=U+0020-007E,U+00A0-00FF --no-hinting --layout-features= --name-IDs=* --output-file=external/fonts/gulim_latin.ttf
```

Cost of the derivation (2026-10-01, fontTools 4.63.0): 0.4 s wall, 4,718,604 -> 29,856 bytes. A later
need for Hangul is a re-subset of the file already here, not a re-fetch.

## Wine Tahoma

`wine_tahoma.ttf` / `wine_tahoma_bold.ttf` are Wine's metric-compatible Tahoma replacement (family
name "Tahoma", Version 0.001; upstream names `tahoma.ttf` / `tahomabd.ttf`), built from the Wine
tree's `fonts/tahoma.sfd` and `fonts/tahomabd.sfd`. LGPL 2.1 or later: each ships as its own entry in
`general.hba`, a data file replaceable without relinking, with the licence text and the source
location in the notices. Their embedded bitmap strikes are never used - stb_truetype reads outlines
only.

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
`black-chancery-public-domain.txt`, `avqest-freeware.txt`, `niramit-OFL.txt`, `gulim-OFL.txt` and
`wine-tahoma-LGPL-2.1.txt` are read by
`src/tools/scripts/gen_third_party_notices.py`, which compiles every vendored licence into
`stage/client/licenses/THIRD-PARTY-NOTICES.txt`. They live here rather than under
`stage/client/licenses/` because everything in `stage/client` DEPLOYS: these are the generator's
inputs, and only its output belongs in the shipped tree.

Where the three licence texts added on 2026-10-01 (HB-0275, HB-0287) came from:

| File | Bytes | Source |
|---|---|---|
| `wine-tahoma-LGPL-2.1.txt` | 30362 | LGPL 2.1: the FSF text as carried verbatim in `external/mysql/LICENSE`. Bitstream Vera notice: read from `https://raw.githubusercontent.com/dejavu-fonts/dejavu-fonts/master/LICENSE` (its "Bitstream Vera Fonts Copyright" section) on 2026-10-01 and transcribed. Copyright and licence records: the fonts' own name tables. |
| `niramit-OFL.txt` | 4593 | Copyright line as in upstream `https://raw.githubusercontent.com/google/fonts/main/ofl/niramit/OFL.txt` (read 2026-10-01; no Reserved Font Name declared); OFL 1.1 body is the standard text already vendored in `noto-emoji-OFL.txt`. |
| `gulim-OFL.txt` | 4699 | The `OFL.txt` shipped with the font (`https://github.com/googlefonts/gulim`), kept at `working/fonts/gulim_ofl.txt` since 2026-09-27, under a header naming the subset. |

The pages were READ and transcribed, not saved as files: replace them with byte-exact upstream copies if
that ever matters.
