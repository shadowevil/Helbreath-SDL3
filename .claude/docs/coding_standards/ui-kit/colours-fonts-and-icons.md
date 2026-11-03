# colours, fonts, icons and small maths

_Entry of the UI kit index (`../ui-kit.md`, sect. 14). Read before using a colour, a font, an icon glyph, a scaled length or an alpha in UI code._

**What it is.** The shared resources every kit piece draws with: `ui_colors.h`, the pinned fonts in
`screen_context`, the baked icon set `ui_icons.h`, and the small arithmetic in `ui_math.h`.

## Shared resources

- **Colors live in `ui_colors.h`** - `button_label`, `button_label_shadow`, `title_on_label`,
  `dialog_good`, `dialog_bad`, the panel inks, and so on. Reference them; never redeclare a
  color literal inside a screen `.cpp`. A new shared shade goes in `ui_colors.h`, once.
  World-render colours (weather, smoke, fireflies, lightning, light layer, debug overlays) live in
  `world_colors.h` instead; pure blacks in both alias `ui_colors::opaque_black` / `transparent_black`
  (HB-0622). Defaults that a data file overrides (effect structs) stay with their struct.
- **Fonts come from `screen_context`** - `font_regular`, `font_bold`, `font_title`, `font_combat`,
  `font_label`, `font_icon` (and the `dialog_font_*` set at dialog density). They are pinned
  `font_cache` entries, baked once per process and rebaked in place on rescale. Never load a
  per-screen font (no screen-local `m_label_font` and its rescale plumbing). A size no pinned
  binding covers is asked for through `ctx.fonts` (the cache), never resampled from a near one.
- **Panel and dialog titles use `font_title`** (avqest), not the body face - `draw_content_box_title`
  and `draw_standalone_title_plate` take it explicitly, and `draw_content_box_header1_title`
  resolves it itself from the cache.

## Use it when / don't

- Colour: any ink, fill, rim or wash. Look in `ui_colors.h` first (it is grouped by surface: panel, button, field,
  chat, tooltip, status feed, mastery bar, ...). Add a shade once, with a name that says what it is for. Don't write
  `color{...}` in a screen.
- Font: `screen_context` hands out the pinned faces (`font_regular`, `font_bold`, `font_title`, `font_label`,
  `font_icon`; `dialog_font_*` at dialog density; `dialog_font_label_bold` is the kit button label's bold twin;
  `general_button_faces()` / `dialog_button_faces()`). A size none covers: `ctx.fonts.pin(face, logical_height,
  density)` (long-lived, never evicted) or the cache lookup. Don't load a font in a screen.
- Icon: a Material Icons Outlined glyph by integer codepoint in `ui_icons.h`. Add a constant (and its
  `baked_codepoints()` entry) with the FIRST draw call that uses it; each baked glyph costs memory at every
  density. A glyph left out draws as a gap. `ui_icons::lock` is the lock glyph for locked list entries.
- Maths: `scaled_length(length, factor)` for a kit length at a density (rounded, a positive length never collapses
  below 1 px); `scaled_alpha`, `with_alpha(color, strength)` (fade an ink by 0..1), `with_alpha_value(color, alpha)`.
  Don't write local rounding for these.
- **The kit text shadow** (HB-0772): the original's three-tap drop shadow, one logical px at any scale -
  `font::draw_text_shadowed`, `draw_text_scaled_shadowed` (world-anchored and HUD text: nameplates, damage numbers,
  the map-name band) and `draw_text_pixels_shadowed(target, text, x, y, ink, shadow, shadow_step)` for a 1:1
  output-pixel run (the version stamp; `shadow_step` is whole output pixels). Never draw a single-tap shadow by hand
  (a second `draw_text` one pixel off): it reads thinner than every other shadowed run.
- UI frame sizes from art: `ui_frame_sizes` (`data/ui_frame_sizes.json` in general.hba) carries per-frame logical
  sizes for art whose pixel density differs from its group, so layout follows the art, not constants in code.

## API

- `ui_colors.h`: `namespace hb::client::ui_colors` constants, all `constexpr color`; HB-0840's one factor for item
  names, `item_name_pale_factor`, which `ui_math.h` `pale_toward_white(color, factor)` takes (an HSV shift to
  white, hue kept, saturation x (1 - factor), value raised toward full).
- `screen.h`: `screen_context` fields `font_*`, `dialog_font_*`; `general_button_faces()`, `dialog_button_faces()`.
- `font_cache.h`: `pin(font_face, logical_height, font_density)`.
- `ui_icons.h`: `ui_icons::info`, `lock`, `close`, `check`, `check_box`, `check_box_outline_blank`, `send`, `mail`,
  `group`, `block`, `person_add`, `visibility`, `arrow_down`, `attach_file`, `refresh`; `baked_codepoints()`.
- `ui_math.h`: `scaled_length`, `scaled_alpha`, `with_alpha`, `with_alpha_value`; `fit_inside(width, height, box,
  max_enlarge = 1)` (HB-0802: a picture fitted into a box, aspect kept, centred; whole-factor growth only - the item
  icons and the Object Editor's art cards).

## Example

Fading a scrim by a strength and sizing a gap at a density (from `chat_overlay.cpp`):

```cpp
const color veil = with_alpha(ui_colors::chat_scrim, strength);
const int gap = scaled_length(base_gap, draw_scale);
```

An icon-button glyph: `m_send.set_icon(ui_icons::send);` (`ui_message_input.cpp`).

## Properties and variants

A theme variant of a colour is another named constant (`checkbox_ink`, `checkbox_ink_hover`,
`checkbox_ink_disabled`), not a computed tweak at the call site.

## Gotchas

- ASCII in source: icons are codepoints, never pasted glyphs.
- Never redeclare a colour literal in a screen; a new shared shade is added to `ui_colors.h` once.
- Fonts rebake in place on a UI rescale: keep the reference, not a copy of its metrics.

## Rounding, aliases, the icon face (HB-0620)

`round_px(double)` and `scaled_offset(int, float)` (`ui_math.h`) replace hand `std::lround` casts for pixel values.
Near-duplicate colours were merged onto neutral names (`field_well`, `parchment_scrubber`, `warm_shade_hover`,
`dark_shade_pressed`, `secondary_ink`, `icon_button_fill`); a screen's semantic name is an alias of one, and
`ui_colors::at_alpha(c, a)` builds a translucent variant. `icon_button_dialog_font(fonts)` is the one icon face
getter for dialogs.

## Measure once, per bake (HB-0620)

A cached measurement is keyed on the face AND its bake: `font::generation()` takes a fresh process-wide value at
every (re)bake and for every new font, so neither a re-bake in place (a UI-scale change) nor a new font at a freed
font's address can reuse a stale width. One value: keep a `face_stamp` beside it and re-measure when
`!stamp.current(face)`. Many values by text: `text_memo<T>` (`get(face, detail, text, make)`, heterogeneous lookup,
starts over at its cap). Never store a reference from `font_cache::at()`; fetch it at draw.
`rich_text::ink_open(color)` + `rich_text::ink_close` colour a template slot in an exact kit colour from code (the
return pill wraps its count in `gold_title` that way, whatever the lang entry carries).

## Item copy names and their ink (HB-0840)

User, 2026-11-03: the item NAME "should reflect a lighter version of the item coloring that would be applied if any",
by a "Saturation shift to white", "Everywhere it shows". Every surface that names an item COPY (not a type) takes both
helpers; never compose a name or pale a tint by hand.

- `item_text::instance_name(content, internal_name, affix_id)`: the type's display name joined with the affix's
  `loc_affix` name (`item_text::affix_name`: `affix.<attribute>.name`, one per affix attribute for every version,
  G.10 / decision #2; the attribute's raw internal name until delivered) through lang.json `item.name.with_prefix` / `item.name.with_suffix`; affix 0
  or an uncached one gives the bare name. Plain text. The templates are positional, `{0}` the item and `{1}` the
  affix (`lang::format`). Memoised per (affix, item) until loc_item / affixes / loc_affix change, so a per-frame
  call is a lookup.
- `item_text::copy_name_ink(content, item_id, dye_id, affix_id, plain)`: the copy's resolved tint
  (`item_art::color_of_copy`: dye > affix > type, the affix only on a weapon, melee or ranged: shared
  `affix_tints`) as a pale ink, `plain` when untinted. `name_ink(item_color, plain)`
  takes a tint already resolved (a ground or worn piece: `color_of_piece`); `tint_name_ink(item_color)` returns it
  empty when untinted, for a name set inside a line of another ink (an argument ink: `status_feed::push_inked`,
  `yes_no_dialog::set_message`). The inks are memoised per palette entry until the palette changes.
- `appearance::swatch_of(palette_tint)`: the flat colour a palette tint reads as (an add row's offsets over mid grey);
  the dye swatch and the name ink both use it.
- Users: the item tooltip title, `item_row` (shop wares, buy-back), the shop repair slot and confirm, the ground
  labels, the pickup and "not ready" feed lines, the drop prompt.
