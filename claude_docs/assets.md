# Assets and game data (read before touching art or data)

**There are no loose JSON data files in this project.** Every string, item, spell, effect and tile
definition lives *inside* a `.hba` archive under `stage/client/data/`. A `find` or `grep` for
`lang.json` on disk returns nothing, and that has repeatedly been read as "the file does not exist yet".

## 1. Where each data file lives

Verified by scanning the archives:

| Archive | Data entries |
|---|---|
| `general.hba` | `data/lang.json` - all client UI strings |
| `items.hba` | `data/items.json` |
| `entities.hba` | `data/entity_registry.json` |
| `effects.hba` | `data/effects.json`, `data/spells.json` |
| `sounds.hba` | `data/sounds.json`, `data/music.json` |
| `tiles.hba` | `data/light_emitters.json`, `data/map_environments.json`, `data/tiles_{carnival,christmas,day_of_dead,easter,halloween}.json` |
| `minimaps.hba` | (sprites only) |

Sprites live in the same archives under `sprites/<category>/<name>`.

The schema for `effects.json` / `spells.json` - effect blocks, spell layers, staged effects, tile
patterns, pivot authoring - is `design/effects.md`. Read it before editing either; it is the only spec
and it is easy to miss because little else links to it.

## 2. Editing an archive

Through the HBA Workbench MCP server (`hba-workbench-mcp.md` for the tool surface). The loop:

1. `open_archive` on the **`stage/client/data/`** copy - never `bin/client`, which is build output.
2. `get_entry {includeText: true}` or `extract_entry` to read.
3. `set_entry_text` (data) / `import_frames_json` (sprite frame tables) to write.
4. `save_archive` **with the archive name passed explicitly**.
5. Re-`open_archive` or `reload_archive` and read the value back. A save that reports success is not
   proof the bytes changed; only a re-read from disk is.
6. Deploy to `bin/client` (see `environment.md` section 2) and restart the client - archives mount once at
   startup.

Binding habits, both learned the hard way:

- **Keep exactly one archive open.** Close others after saving.
- **Always pass `archive` explicitly to `save_archive`.** Its default is the *active* archive, which is
  not necessarily the one you just edited.
- Close the app with the `quit` tool, never `taskkill` - a kill during a save can tear the file.

Note the backup-before-edit rule applies to archives too, and these are 23-96 MB each, so a change set
is not free. Purge it once the change is confirmed.

## 3. Sprite pivots

A multi-frame effect's per-frame pivots **are its animation path** - the client blits at
`dest = anchor + pivot` (`effect_player::draw_one`), so the pivots alone decide whether a sheet reads as
a column rising from the feet or a blob pulsing in place.

The bake stripped pivots to `0,0`, so an all-zero sheet is *unauthored*, not centred. The recovery source
is the original 1999 `.pak` (`reference/original/Helbreath/SPRITES/`), mapped to our ids by the retired
recipe at `reference/historical/projects/assetpack/recipes/effects.json`. The original uses the same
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
retired to `reference/historical/projects/`, there is no asset-baking project in `helbreath.slnx`, and
the Workbench has no resize tool - its `replace_frame` is explicitly size-locked and rejects an image
whose dimensions differ.

So there is currently **no supported way to re-bake art at a new size.** If a task needs one, ask the
user rather than inventing a path or falling back to code scaling.
