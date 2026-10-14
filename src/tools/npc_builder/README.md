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
