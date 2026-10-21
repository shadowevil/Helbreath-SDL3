# Assets and game data (read before touching art or data)

**There are no loose JSON data files in this project.** Every string, item, spell, effect and tile
definition lives *inside* a `.hba` archive under `stage/client/data/`. A `find` or `grep` for
`lang.json` on disk returns nothing, and that has repeatedly been read as "the file does not exist yet".

## 1. Where each data file lives

Verified by scanning the archives:

| Archive | Data entries |
|---|---|
| `general.hba` | `data/lang.json` - all client UI strings; `data/emoji.json` - the shipped emoji set (§5); `data/critical_static.json` and `data/teleport_smoke.json` - effect tuning; `data/ui_frame_sizes.json` - per-sheet frame sizes for mixed-density UI art |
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

Binding habits, both learned the hard way:

- **Keep exactly one archive open.** Close others after saving.
- **Always pass `archive` explicitly to `save_archive`.** Its default is the *active* archive, which is
  not necessarily the one you just edited.
- **The Workbench stays open** (user rule, 2026-10-14): reuse the running instance, `close_archive` /
  `open_archive` between files, never `quit` after an edit. Never `taskkill` it - a kill during a save can tear
  the file (`hba-workbench-mcp/5.1-saving-and-one-archive.md`).

Note the backup-before-edit rule applies to archives too, and these are 23-96 MB each, so a change set
is not free. Purge it once the change is confirmed.

## 3. Sprite pivots

A multi-frame effect's per-frame pivots **are its animation path** - the client blits at
`dest = anchor + pivot` (`effect_player::draw_one`), so the pivots alone decide whether a sheet reads as
a column rising from the feet or a blob pulsing in place.

The bake stripped pivots to `0,0`, so an all-zero sheet is *unauthored*, not centred. The recovery source
is the original 1999 `.pak` (`working/reference/original/Helbreath/SPRITES/`), mapped to our ids by the retired
recipe at `working/reference/historical/projects/assetpack/recipes/effects.json`. The original uses the same
convention (`dX = sX + pvx`, `Client/Sprite.cpp:105`) and the baked rects match the pak rects 1:1, so
**apply those pivots verbatim** - no smoothing, no origin shift. Both were tried and both were wrong.

Two things that will waste a cycle if you do not know them:

- **Check the effect's `light` block before blaming pivots.** A light with `follow_brightest_pixel` chases
  whichever pixel is brightest each frame and wanders; a bright light pool can bloom over the sprite
  entirely, so pivot changes produce *no visible difference at all* and the effect looks unfixed.
- **If a re-authored sheet shakes**, a per-frame measurement is being tracked instead of the authored
  pivots. Pivot tracks must be smooth.

When a visual fix fails twice, stop deriving it: render the frames, look at them, measure the actual
feature, draw the measurement on to check it by eye, then author per-frame values and prove it with all
frames stacked at their pivots (concentric = the anchor holds). Ask the user for a screen recording
early - it shows what the *engine* draws, which is the only thing that settles whether the fault is the
asset, the light, or the code.

## 4. Resizing baked art - UNRESOLVED, ask the user

The binding rule is that art is resized **on the asset, never in code** - do not add render-time
`draw_scaled` to make something bigger or smaller.

The tool that rule was written for no longer exists. `assetc` and its successor `assetpack` are both
retired to `working/reference/historical/projects/`, there is no asset-baking project in `helbreath.slnx`, and
the Workbench has no resize tool - its `replace_frame` is explicitly size-locked and rejects an image
whose dimensions differ.

So there is currently **no supported way to re-bake art at a new size.** If a task needs one, ask the
user rather than inventing a path or falling back to code scaling.

## 5. The emoji set - `general.hba: data/emoji.json`

The emoji the client ships are **data, not code**. The file is one flat object mapping a shortcode to
a Unicode codepoint, and nothing else:

```json
{
  // faces and emotions
  "smile": "1F600",         // GRINNING FACE
  "skull": "1F480",         // SKULL
  "heart": "2764"           // HEAVY BLACK HEART
}
```

- **Codepoints are uppercase HEX STRINGS**, never literal emoji characters. That keeps the repo-wide
  ASCII-only rule intact all the way through: the file survives any editor, diff and terminal, and
  nothing in `src/` ever holds an emoji character. `//` comments are allowed (the loader parses with
  nlohmann's `ignore_comments`, same as `lang.json`), so entries are grouped under section headings
  and each carries its Unicode name.
- **A shortcode is lowercase ASCII letters, digits and underscores only.** That is the lexical rule,
  not a style preference: it is what lets the chat parser recognise `:name:` in a line without
  confusing it for an emoticon or a URL. Anything else is skipped at load with a warning.
- Malformed entries never fail the load - a bad codepoint, an illegal shortcode or a duplicate logs
  and is skipped, and the rest of the set still reaches the player.

`src/client/emoji_store.{h,cpp}` reads it at boot and is the single source of truth for both
consumers: the codepoint list the colour atlas bakes, and the shortcode lookup chat substitution
uses. Nothing else should hold a hardcoded emoji codepoint.

Two things worth knowing before adding entries:

- **The list IS the atlas.** The shipped face carries 1463 emoji and each is a full-colour picture
  rasterized at the display density, so the bake grows with the set. The store caps it at
  `emoji_store::max_baked_emoji` (256) and warns rather than baking a set that would cost tens of
  megabytes of texture.
- **Verify a codepoint is in the face before adding it.** Not every emoji is present, and a missing
  one is a silent gap on screen plus one warning line. Read the cmap of
  `external/fonts/Noto-COLRv1-noflags.ttf` with `python` + fontTools rather than trusting a
  codepoint chart - and check the glyph is actually painted by the font's `COLR` table, because a
  cmap entry with no colour layers rasterizes to nothing.

The dev probe on the settings screen's **Debug** category draws the whole set (a `DEF_CLAUDE_TESTING`
build only). It is the cheapest way to confirm an edit landed: a colour atlas can only be checked by
looking at it.

## 6. Item data and the Forge drift check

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

**Live update**: the shell polls `/_version` every 2 s. A data change on disk (or a new icon build from `items.hba`) updates the lists and icons in place; a page-code change soft-reloads the tab, restoring tab, selection and scroll, or shows "Update available" when edits are unsaved. If the open doc changes on disk while you edit, an inline note offers "Reload from disk".

**Recipe drift**: `python src/tools/item_editor/forge_drift.py --recipes working/forge/data/recipe/recipes` compares
the docs with `hb_world.recipes`, `recipe_inputs`, `recipe_outputs`; "not in game" is expected until 0118 is applied.

**After any item data change, run the drift check** (user-approved 2026-10-13: "Whatever is actually true"):
`python src/tools/item_editor/forge_drift.py working/forge/data/item/items` before closing an item ticket and before
each item PR; exit 1 lists every difference. The live game value is the truth unless the Forge edit is an open
proposal, which becomes a migration. Draft -> ready is the user's move; the PM sets an item completed once the game
matches it, and never moves a draft to ready.
