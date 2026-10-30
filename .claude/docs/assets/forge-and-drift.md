# assets sect. 6 - item data and the Forge drift check

*Part of `.claude/docs/assets.md` (the index). Read before editing item, shop or recipe data in the Forge, and after any item data change (the drift check).*

The Helbreath Forge is ONE local tool with tabs **Items | Shops | Recipes** (user, 2026-10-19; the forges left
claude.ai 2026-10-17): `python -u src/tools/item_editor/local_forge.py` -> http://127.0.0.1:18520/ (`--forge item` /
`--forge shop` still run the old single forges, :18520 / :18521, until retired). Data is JSON per doc in
`working/forge/data/<item|shop|recipe>/<items|shops|recipes>/`; the pages are `working/forge/<item|shop|recipe>_forge/`,
framed by the shell `helbreath_forge/`. Recipes (id, internal_name, profession, required_skill, station, cook_ms,
skill_gain_percent, inputs[], outputs[], status draft/completed) are seeded from `0118_cooking_recipes.sql` with
`--seed-recipes`. Item art is read live from `stage/client/data/items.hba` (read-only copy, cached by its mtime; a
new display appears on reload); `export_icons.py` stays as the fallback. The Forge and `hb_world` have no automatic
sync.

**Effects (HB-0665)**: an item effect carries named fields by kind - kinds 10/12/13 `spell_id`; 6 `pet_id` + `pet_tier`; 11 `color_id`; 14 `gameobject_id` + `lifetime_seconds` (their `value_min`/`value_max` are 0); every other kind keeps the `value_min`..`value_max` range. The Items tab shows only the fields of the chosen kind (ids, no name pickers yet). `forge_drift.py` compares the named columns and, until the migration is applied, reads the game's old `value_min`/`value_max` and maps them onto the named fields.

**Block and requirements (HB-0775)**: items carry `block_chance` (a shield's own block %, 0-100, Numbers group) and `required_level` (0-160), `required_str` / `required_dex` / `required_spi` / `required_agi` (0-200, Requirements group beside Wearing's sex / faction). 0 = none; a stat requirement below 10 never applies; a melee weapon's `required_str` is its full-swing need, wearable at max(ceil(R/2), 10). `forge_drift.py` compares all six and `--seed-from-game --reseed` copies them (both read `forge_drift.COLUMNS`); they need the matching `items` migration applied first.

**Live update**: the shell polls `/_version` every 2 s. A data change on disk (or a new icon build from `items.hba`) updates the lists and icons in place; a page-code change soft-reloads the tab, restoring tab, selection and scroll, or shows "Update available" when edits are unsaved. If the open doc changes on disk while you edit, an inline note offers "Reload from disk".

**Recipe drift**: `python src/tools/item_editor/forge_drift.py --recipes working/forge/data/recipe/recipes` compares
the docs with `hb_world.recipes`, `recipe_inputs`, `recipe_outputs`; "not in game" is expected until 0118 is applied.

**After any item data change, run the drift check** (user-approved 2026-10-13: "Whatever is actually true"):
`python src/tools/item_editor/forge_drift.py working/forge/data/item/items` before closing an item ticket and before
each item PR; exit 1 lists every difference. The live game value is the truth unless the Forge edit is an open
proposal, which becomes a migration. Draft -> ready is the user's move; the PM sets an item completed once the game
matches it, and never moves a draft to ready.
