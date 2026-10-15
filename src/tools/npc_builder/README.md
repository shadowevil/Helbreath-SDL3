# npc_builder (HB-0517)

Compose NPC sprites from the player body models plus worn item art (by items display_id) and bake them into
creature-format sheets that reuse the player animations. Needs Python with Pillow and numpy; reads copies of
`stage/client/data/{entities,items}.hba` through hba-lib's `hbacli.exe` (override with env `HBACLI`).

    python src/tools/npc_builder/serve.py [--port 8765]     web editor, loopback only: http://127.0.0.1:8765/
    python src/tools/npc_builder/bake.py <recipe.json> [--out DIR] [--refresh-db]
    python src/tools/npc_builder/selftest.py                tint port, pivot and depth-table checks

Output goes to `working/npc_builds/<name>/` (gitignored): `NN_<action>.png` + `NN_<action>.frames.json` for
stand/walk/attack/hit/dying, the validated recipe, `bake_report.json` (the bake cost) and `README.txt`
(the Workbench import steps for entities.hba). Saved recipes live in `working/npc_builds/_recipes/`.

Recipe: name, sex, skin / hair_color / underwear_color (palette ids, or [r,g,b]), hair_style 0-7, underwear,
items `[{display_id, color_id, equip_position?}]`, actions (creature action -> player action; stand
stand_peace|stand_combat, walk walk_peace|walk_combat|run, attack attack_combat|attack_peace|bow_attack).
See `sample_plate_swordsman.json`.

Item equip positions, names and the colour palette come from `hb_world` (read-only SELECT, cached in
`working/npc_builds/_cache/db_catalog.json`; `--refresh-db` re-reads). Displays with no item row get a position
guessed from the model name (marked `?` in the editor) - check it, the draw depth depends on it.

## Authoring item tints (HB-0567)

Item colours are `appearance_colors` rows with a `blend_mode` (HB-0569). Mode 0 = add/subtract: the row holds signed
offsets (-255..255) added per pixel where alpha > 0, clamped, alpha kept (the 1999 item colours). Mode 1 = luminance
recolour: the row holds a 0-255 colour (potion tints; skin / hair / underwear always). A worn piece's colour id indexes
usage 6 (the item definition's colour, which is what the game resolves today) unless the author picked it from the armour
(4) or weapon (5, for right hand / two hand / bow) palette; the recipe stores that as `color_usage` per piece. `tint_recolor.py`
ports both paths of `client/tint_recolor.cpp` (selftest checks the add path against a scalar reference, exactly).

The "Item tints" panel shows the live armour and weapon palettes as swatches (a mode-0 swatch is mid-grey shifted by its
offsets; hover for the numbers), plus your drafts. Tick worn items, click a swatch or a draft's "tint" button to apply it
to the ticked items that use that palette; or pick any `tint N` / `draft N` in a worn item's own dropdown.
The draft form has a palette (armour / weapon), a mode toggle (new drafts default to add / subtract) and R/G/B sliders
and number boxes (-255..255 in add mode, 0-255 in recolour mode, where the colour picker is also live). "Add draft" gives
the new draft the next free id after the live palette (and earlier drafts) of its palette, applied to the ticked items
of that palette. "edit" re-renders the preview live as you change it; "x" deletes it. Recipes may use a draft id and
bake with it. Drafts saved before this change load as usage 6 recolour drafts (they do not apply to worn pieces).

While you move the sliders in the NEW DRAFT form, the ticked worn items re-render live (a transient preview: no id,
nothing saved). "Clear preview", "Add draft", unticking an item or editing a draft restores the real tints.

Drafts are tool-owned state in `working/npc_builds/_tints/drafts.json`. Each shows "not in game", "in game" (the id
exists in the palette with the same mode and values) or "id taken in game" (the id now exists with other values: delete
and re-author the draft). "Export proposal" writes `proposal.json` and `proposal.txt` beside it, listing usage / id /
blend_mode / red / green / blue of every draft not yet in the game, for the PM to hand to the SQL agent as a migration.
The tool never writes `hb_world` or `stage/server/db`. After a migration lands, restart with `--refresh-db` so landed
drafts read "in game". Landed drafts stay in `drafts.json` until you delete them. If the palette came from migrations
rather than the live `hb_world` (the editor then shows a warning), ids may collide, and the exported proposal is marked
UNVERIFIED. Saves are atomic, and an unreadable `drafts.json` is kept as `drafts.json.corrupt` while the editor starts
empty. A recipe that references a draft id which is not in the game bakes fine, but the NPC cannot use that tint in game
until the migration lands.
