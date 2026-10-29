# Assets and game data (read before touching art or data)

*Index. Sections 1, 2 and 4 are here in full; 3, 5 and 6 live in `.claude/docs/assets/` under the same numbers, so "assets.md sect. N" resolves to the entry below.*

**There are no loose JSON data files in this project.** Every string, item, spell, effect and tile
definition lives *inside* a `.hba` archive under `stage/client/data/`. A `find` or `grep` for
`lang.json` on disk returns nothing, and that has repeatedly been read as "the file does not exist yet".

## 1. Where each data file lives

Verified by scanning the archives:

| Archive | Data entries |
|---|---|
| `general.hba` | `data/lang.json` - all client UI strings; `data/emoji.json` - the shipped emoji set (sect. 5); `data/critical_static.json` and `data/teleport_smoke.json` - effect tuning; `data/ui_frame_sizes.json` - per-sheet frame sizes for mixed-density UI art |
| `items.hba` | `data/items.json`; `data/doll_layout.json` - the paper-doll overlay anchors per sex and equip slot |
| `entities.hba` | `data/entity_registry.json` |
| `effects.hba` | `data/effects.json`, `data/spells.json`, `data/statuses.json` |
| `sounds.hba` | `data/sounds.json`, `data/music.json`, and the binding tables `data/character_sounds.json`, `data/event_sounds.json`, `data/monster_sounds.json`, `data/spell_sounds.json` |
| `tiles.hba` | `data/light_emitters.json`, `data/map_environments.json`, `data/tiles_{carnival,christmas,day_of_dead,easter,halloween}.json` |
| `minimaps.hba` | (sprites only) |

Sprites live in the same archives under `sprites/<category>/<name>`.

The schema for `effects.json` / `spells.json` - effect blocks, spell layers, staged effects, tile
patterns, pivot authoring - is `.claude/design/effects/schema.md` plus `.claude/design/effects/staged.md`
(indexed from `.claude/design/effects.md`). Read them before editing either; they are the only spec
and it is easy to miss because little else links to it.

## 2. Editing an archive

Through the HBA Workbench MCP server (`hba-workbench-mcp/3.1-observe-tools.md` and `3.2-full-tools.md` for the tool surface). The loop:

1. `open_archive` on the **`stage/client/data/`** copy - never `bin/client`, which is build output.
2. `get_entry {includeText: true}` or `extract_entry` to read.
3. `set_entry_text` (data) / `import_frames_json` (sprite frame tables) to write.
4. `save_archive` **with the archive name passed explicitly**.
5. Re-`open_archive` or `reload_archive` and read the value back. A save that reports success is not
   proof the bytes changed; only a re-read from disk is.
6. Close the client, then deploy to `bin/client` (see `environment.md` section 2) and start it again -
   archives mount once at startup, and a running client holds them open, so a changed archive cannot be
   deployed under it (the deploy fails with a clear message and copies nothing).

Binding habits (keep exactly one archive open; pass `archive` explicitly to `save_archive`, whose default is the ACTIVE
archive; the Workbench stays open - user rule, 2026-10-14 - and is never `taskkill`ed): `.claude/docs/hba-workbench-mcp.md`,
"Binding rules".

Note the backup-before-edit rule applies to archives too, and these are 23-96 MB each, so a change set
is not free. Purge it once the change is confirmed.

## 3. Sprite pivots -> [`assets/pivots.md`](assets/pivots.md)

A multi-frame effect's per-frame pivots ARE its animation path (`dest = anchor + pivot`); an all-zero sheet is
unauthored, not centred; apply the 1999 pak pivots verbatim; check the effect's `light` block before blaming pivots.
Read before authoring or fixing a pivot, or when an effect wanders or shakes.

## 4. Resizing baked art - UNRESOLVED, ask the user

The binding rule is that art is resized **on the asset, never in code** - do not add render-time
`draw_scaled` to make something bigger or smaller.

The tool that rule was written for no longer exists. `assetc` and its successor `assetpack` are both
retired to `working/reference/historical/projects/`, there is no asset-baking project in `helbreath.slnx`, and
the Workbench has no resize tool - its `replace_frame` is explicitly size-locked and rejects an image
whose dimensions differ.

So there is currently **no supported way to re-bake art at a new size.** If a task needs one, ask the
user rather than inventing a path or falling back to code scaling.

## 5. The emoji set -> [`assets/emoji.md`](assets/emoji.md)

`general.hba: data/emoji.json` maps a lowercase shortcode to an uppercase HEX codepoint string; the list IS the colour
atlas (capped at 256). Read before adding or changing an emoji entry.

## 6. Item data and the Forge drift check -> [`assets/forge-and-drift.md`](assets/forge-and-drift.md)

The Helbreath Forge (Items | Shops | Recipes tabs, local) edits item, shop and recipe data; after ANY item data change
run `python src/tools/item_editor/forge_drift.py working/forge/data/item/items` (the live game value is the truth).
Read before touching item data, and before closing an item ticket or opening an item PR.
