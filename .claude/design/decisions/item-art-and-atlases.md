# item system direction: art, atlases, and on-character models

_Split out of `.claude/design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._


Prior remake's design (reference only) proved out: per-item paks with genders merged
(sprites 0–11 male / 12–23 female), semantic names, an atlas for equip/ground/pack views,
and a preloaded metadata file binding via display id. The remake improves on it:
- one unified entry schema (optional `on_body` section; one name for the inventory index —
  prior version had `pack_frame_index` vs `inventory_frame_index` inconsistency);
- stable **symbolic ids** (`"full_helm"`), numeric ids assigned at compile time;
- atlas **generated** by the asset compiler (tight packing, bleed padding, computed rects);
- **provenance**: every output frame records source original pak/sprite/frame for oracle diffs.
- **Item atlas trimming** (2026-06-26): item icons are hard-edged 1999 pixel art drawn at native
  size (NEAREST), so `item_atlases.pak` (ground/pack/equip) breaks from the general recipe -
  `trim_to_content` crops each baked frame to its content (the removed top-left padding rolls into
  the pivot so `dest = anchor + pivot` is unchanged; a fully transparent frame collapses to 1x1,
  indices never renumbered); colorkey is **fuzzy (tolerance 10)** to strip the near-black background
  while the hard edges survive (tighter leaves a halo, wider eats real edge pixels); and the
  edge-extrude is **disabled** (`extrude_radius = 0` when trimmed) since NEAREST never samples the
  gutter and an extrude would only smear the edge past the frame rect. This is the one place baked
  frames intentionally diverge from the 1:1 source rects.
- **Source frame deletion remap** (2026-06-26): orphan source frames no item references may be
  deleted from `item-ground`/`item-pack` (e.g. sprite 15 frames 16-20, dead ring/gem art). The 1999
  item table uses ABSOLUTE frame numbers, so deletions slide every later frame down -
  `generate_item_recipes.ps1` and `verify_item_atlases.ps1` remap through a shared
  `$deletedSourceFrames` map and the pinned indices in `items_overrides.json` shift to match; every
  item's art was verified byte-identical at its new index afterward.
- **Gender views are wearer-driven; icons are neutral** (2026-06-26): a display_id is the same for an
  item whoever looks at it; the per-sex views exist only because on-body art differs by body shape. The
  CLIENT picks a view by context - worn art (world model + paper-doll) uses the WEARER's gender
  (`appearance.sex`), so a female looks female to every observer; ground/inventory icons are
  gender-neutral (the two views share them); a gender-locked piece (one view null) uses its single view
  for both its icon and its worn art. The viewer's gender is never used. This selection is client logic,
  not data - items.json just carries the two views.
- **On-character model frames are a client convention, not data** (2026-06-26): each item's animated
  model is a per-item pak laid out as 24 action sprites - 0-11 male, 12-23 female - with direction-major
  frames inside each action; the client draws `sprite = action + (female ? 12 : 0)`. That per-gender
  range is uniform across every model pak, so it stays a client constant (the `+12`); items.json holds
  only the `model` pak name, deliberately NOT a per-gender model frame begin/end. The original `appr`
  appearance value (which selected variant/gender ranges in shared 1999 paks) is absorbed into the
  per-item-pak design and survives only in working/reference/analysis/item_art_map.json.
- **Shared-model variants are icon-only** (2026-06-26): 7 models back more than one display (greatsword
  -> 4 displays, esterk, shortbow, longbow, towershield, battleaxe, giantsword); they render IDENTICAL
  on-character art (same pak + convention) and differ only by their inventory/ground icon. Distinct held
  art is not expressed and not wanted; a variant that ever needed it would get its own pak.
- **Item tint is Add/Subtract for 1999 colours** (user, 2026-10-14, HB-0569: "Add/Subtract ... We can choose this one
  as a direction, and a new tint mode. We will use this as our sole tint method for items."): 1999 item colours (dyes,
  armor, weapons, and existing tints standing in for them) are signed R/G/B offsets added per pixel and clamped - a
  pixel-match fit scored 98.96% mean against the 1999 render vs 91.88% for the luminance tint. Corrected the same day:
  "We did author our own item tints which may need to keep the tint method we have today, which is the potions", so
  authored tints keep the luminance tint and storage carries the method per colour. Skin, hair and underwear are not
  covered - ask before changing them.
