# art derivations - how baked art and its placement numbers were arrived at

_Part of the decisions ledger. Index: `.claude/design/decisions.md`._

Measurements behind values the code now names in one line. Moved here from source comments by the
2026-09-28 short-comments sweep; the code points back at this file.

## status icon bake (`client/asset_ids.h`, `status_icons`) - BUILT 2026-09-08

The icon's on-screen (logical) height and bake density recover it from the baked cell, so the row's
geometry is derived from the frames rather than restated.

**The bake is bounded at both ends.** Never upscale: the user asked for the dense bake explicitly
(2026-09-07) because the action-bar slider scales this row live, so a slot-sized bake would be blown up
as the bar grows. Never downsample past ~2:1: SDL_Renderer's LINEAR filter samples a fixed 2x2 texel
neighbourhood regardless of shrink factor; at 12:1 only ~3% of the bake is sampled and which texels
shift as the bar scales, so a too-dense bake shimmers - the user reported exactly that on 2026-09-08
("quality lossy in-game").

**Sized off a measurement** (2026-09-08, agent bridge, `hud.status0`'s reported rect). Two factors
multiply: the action-bar scale (capped at `max_action_bar_scale` x `action_bar_scale_reference` = 1.425)
and the window presentation (the UI view is 480 logical px tall at any window size, so 1920x1080 is 2.25
output px per logical px, 1440p is 3.0). Measured 21x28 logical at the 105% slider and 40x53 at the
then-200% cap (1.905x), so the mapping is round(logical x scale). At the 150% cap that is 30x40 logical
= 68x90 output px at 1080p and 90x120 at 1440p (the largest display this machine drives) - hence the
cell is baked at 91x120, the measured maximum. A 2160-tall display at the 150% cap would upscale ~1.5x;
that is the stated boundary to revisit. Stored pixels 253x333 -> 91x120 (7.7x cut); sheet compressed
1.08 MB -> 0.18 MB.

**The recipe** (recovered 2026-09-08): premultiply the 1012x1332 source with truncation, resample to
91x120 with Lanczos, unpremultiply with round-half-even. Re-derived by scoring candidate filter and
rounding combinations against the fourteen cells already in the archive; it reproduces all of them
across 611,520 bytes with zero mismatches (the truncation half is unfalsifiable on this art:
exact-float premultiply is byte-identical on all fourteen).

**Derived-bake cost of the four-symbol addition**: sheet 364x480 -> 364x600 (one row, cell unchanged);
raw pixels 698,880 -> 873,600 bytes (+25%); entry compressed 0.184 MB -> 0.241 MB (+59,823 bytes,
+31%); `general.hba` 35,934,404 -> 35,994,276 bytes (+0.17%); the resample read 4 x 1012 x 1332 =
5,391,936 source px and stored 4 x 91 x 120 = 43,680 (123.4x cut per symbol). The +15% the user asked
for on 2026-09-07 ("a bit harder to see") is the LOGICAL size only, independent of the bake.

## mailbox pivots (`client/object_display_ids.h`) - BUILT 2026-09-08, art replaced 2026-10-03

**2026-10-03 (HB-0320):** the pair was re-authored by the user at **32x64** (`working/game_objects/mailbox_32_{sw,se}.png`),
placed 1:1 into the same frames 6/7; size approved in game ("It's good from what I can tell"). Same rule: `pivot_y` =
32 - 64 = -32; the post sits at x 11..20 on BOTH sprites (centre 15.5), so `pivot_x` = 0 (the old index-midpoint floor
would give +1; 0 centres the 10 px post on the tile with 11 px each side). The 40x60 numbers below are history.

Both mailbox variants are 40x60 tight crops, about 1.88 tiles at `tile_pixels` = 32. The art was
re-authored on 2026-09-08: the first bake was 61x89 / 61x91 (2.8 tiles), taller than the player, and
read wrong.

Pivot rule, the convention the 600 ported 1999 object frames follow (measured: crop-centre offset from
tile centre has median -0.5 px; art bottom has median 35 px below the tile's top-left anchor):
- vertical - the art's bottom row sits on the tile's bottom edge, `pivot_y = tile_pixels - h` (-28 for
  both), so the object stands on its base rather than floating centred;
- horizontal - the POST AXIS, not the crop centre, lands on the tile centre,
  `pivot_x = tile_pixels / 2 - post_x` (sw -5, se -2).

The post was measured at the sprite's narrowest rows: sw x 17..25 (post_x 21), se x 15..22 (post_x 18.5,
taken as 18, the exact mirror of sw's 21 about crop centre 19.5). The two silhouettes differ in 80 of
2400 alpha samples, all antialias fringe down the post - near-mirrors, not pixel-exact. This keeps each
frame's ground contact inside the shadow caster's anchor band (`shadow.cpp` scans one tile width right
of column `-pivot_x`), so a placed mailbox hinges its shadow on the post. Two temporary `gameobjects`
rows on `default` at (132,38) / (136,38) were used to eyeball the art on 2026-09-08 and removed the
same day.

The display ids are past the two GENERATED per-id tables (`object_shadow_table.h`, `object_tree_table.h`, each sized 1031
for ids 0..1030), so the mailboxes fall to the defaults, which are all correct for a post-mounted box: casts a shadow, is
not a tree, and has no `light_emitters.json` entry (opt-in, so no entry means no light). If either table is regenerated it
should grow to 1033 to cover the two ids explicitly. The cells the ids resolve to are restated as named constants with
`static_assert`s (`object_sheet_cell_of` is not `constexpr`, so they restate its arithmetic rather than call it) so that a
change to the baked sheet stride breaks the build THERE instead of silently re-pointing the art at some other object.
(How to add object art safely: `tile-registry/object-art-and-streaming.md`.)

## hair tints (`client/appearance_colors.h`, `hair_tints`)

The 1999 client tinted a green-toned base with signed additive shifts (`_GetHairColorRGB`, 5-bit add
units): 0 dark red (14,-5,-5), 1 orange (20,0,0), 2 light brown (22,13,-10), 3 green (0,10,0), 4 bright
blue (0,0,22), 5 dark blue (-5,-5,15), 6 mauve (15,-5,16), 7 black (-6,-6,-6), 8 (10,3,10), 9 (10,3,-10),
10 (-10,3,10), 11 (10,3,20), 12 (21,3,3), 13 (3,3,25), 14 (3,11,3), 15 (6,8,0). Additive brightening does
not map onto a multiply, so the shipped `hair_tints` match each entry's INTENT rather than a formula
conversion.

## the big map frame's open area (`client/bigmap_dialog.h`) - BUILT

The `bigmap.png` chrome is a 516 x 516 source-pixel frame. Its transparent interior, where the live map renders, is
438 x 438 at (40, 40), verified by a centre flood-fill. The dialog stores those source numbers and scales them to
logical px at runtime by the panel sprite's baked `logical_width() / 516`. (Why it is re-derived every frame and how the
feather overlay covers its edge: `map-windows.md`.)

## skin and underwear tints (`client/appearance_colors.h`, `skin_tints`, `underwear_tints_*`)

Both are multiply tints over a neutral base, applied at render time (appearance is data, never baked; the arrays are sized
by the shared appearance counts so a value added without a tint is a compile error). **Skin**: the per-channel ratios
measured between the `Wm`, `Ym` and `Bm` paks, which are frame-identical recolours of one body (June 2026 analysis), applied
over the white-skin art. **Underwear**: the original's eight baked styles are exact single-hue brightness ramps (standard
deviation 0.00), so each tint is the measured ratio times the recipe's `grayscale_base` reference and reproduces its ramp.
Hair is the exception: additive in 1999 and matched by intent, see above.

## the UI widget bake density (`client/asset_ids.h`, `ui_widgets::bake_density`)

Every UI sprite is baked `bake_density` (2.0) times denser than its logical on-screen footprint and drawn at
`atlas / bake_density`. The archive stays resolution-agnostic (the original byte layout); the constant, matching the recipe's
top-level `bake_density`, is the client's half of that contract and the one place the 640x480 mapping lives. Art whose
source is not that dense bakes UPSCALED (soft), which is a deliberate flag for what to redraw at a higher resolution, not a
fault to hide.
