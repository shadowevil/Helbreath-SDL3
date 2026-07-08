# historical/ - retired tooling and reference material

This directory holds projects, scripts, and documents that are **no longer part of the live
build or workflow** but are kept for reference. Nothing here is compiled by any solution or
invoked by any active pipeline; treat it as read-only history.

Most of it was retired by the 2026-07-08 asset migration, which replaced the loose `.pak`
sprite pipeline with the `.hba` archive format (the client now reads every asset from
`data/*.hba`; assets are authored/managed directly in the archives via the workshop tool and
`hbacs`, so the from-source pak-baking pipeline is obsolete).

## Contents

- `projects/assetc/` - the asset compiler that baked `.pak` sprite/tile/object files + compiled
  `.amd` maps to `.map` + grew the tile/object registries. Its outputs are frozen; the game no
  longer reads `.pak`. **The recipes under `projects/assetc/recipes/` are the durable reference
  for how each pak was assembled** (per-frame crop rects, atlas layout, HD `scale`, overrides).
- `projects/paktool/` - the loose-`.pak` list/extract inspector. Its inputs are gone.
- `projects/mapedit/` - the `.map` editor (Dear ImGui). Retired; its tile-art preview read the
  now-removed loose `tiles.pak`. The `.map` files are final/checked in; if map editing resumes,
  this can be restored and repointed at `tiles.hba`.
- `scripts/` - the retired bake/verify/generation scripts that drove assetc/paktool: pak/tile
  baking (`gen_entity_recipes`, `bake_holiday_tiles`, `tile_art_verify`, ...), item-atlas
  verification, the `.amd`->`.map` map conversion (`map_convert_all`, `map_convert_verify`),
  item-recipe/`items.json` generation, and the mapedit gallery harness.
- `docs/hba/client_migration.md` - the `.pak` -> `.hba` client migration plan, now fully
  executed (kept as the record of what was done).
- `docs/plans/` - design plans for features that have shipped (progression + stats, leveling,
  NPC dialogue, shops, sound). The landed architecture is recorded in the live ledger at `design/decisions.md`; these
  are the original design docs.

## Rebuilding from here

These projects reference the Helbreath tree via `$(SolutionDir)` and are not in any solution;
rebuilding one would need it re-added to a solution and, if moved further, minor import-path
fixups. Everything is also recoverable from git history.
