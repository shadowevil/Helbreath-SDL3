# prior work and the pak verification state

_Split out of `.claude/design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._

## prior work (reference only â€” never used directly)

User directive (emphatic): this is a ground-up remake; prior artifacts inform design and are
desired-output examples. Improvements expected, not copies.

| artifact | what it is |
|---|---|
| `working/reference/sprites_final/` | prior processed sprite output, semantically renamed/categorized (e.g. `abaddon-effect2/3/4` = `yseffect2/3/4`, `crusade-effect` = `CruEffect1`; structure preserved for effects; items fully redesigned) |
| `working/reference/item_sprite_metadata.json` | prior item metadata (313 items; lint-clean) â€” design reference for the new item system |
| `working/reference/pak_editor_settings/` | **324 per-pak settings JSONs** from ConvertPAK2 â€” complete machine-readable human decisions keyed to original pak names/sprite indices; replayable as recipe v0 (copied in from repos2 for self-containment) |
| `working/reference/png_sprites.7z` (266MB) | 1:1 PNG-payload versions of all sprite paks (322/324 coverage + Scarecrow) |
| `C:\Users\ShadowEvil\source\repos2\ConvertPAK2` | interactive WinForms tool used for prior processing (color keys exact/fuzzy/cluster, outside-rect cleanup, brightnessâ†’alpha ramp) |
| `C:\Users\ShadowEvil\source\repos\PAKLibC` (C++), `...\PAKLib` (C#) | reference pak readers (paktool is a faithful port of PAKLibC) |

## verification state (2026-06-10)

- All 326 original paks swept with paktool. Strict parsing flags 5 (`Gate` has no frames;
  `MHelm3`, `NWHelm2`, `NWHelm4`, `WFireBow` have invalid sprite signatures); with empty-sprite
  tolerance `Gate` passes, leaving the 4 invalid-signature anomalies flagged in place. Parsing
  paks are 8bpp or 24bpp BMP (one 1bpp). All 323 PNG paks parse (all PNG).
- Structure 1:1 verified for 316/317 comparable pairs (sole mismatch: Wyvern frame count).
- Sweep tooling + CSVs: `build/pakverify/` (incl. `pakerrors.log` from the resolved quarantine).
