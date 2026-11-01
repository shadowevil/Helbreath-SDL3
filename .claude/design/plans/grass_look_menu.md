# Grass look menu and the shared presets file (HB-0823)

Status: the client side is built (2026-11-01, in review). Two parts are open: the grass painter's side of the same
file, and the PM's merge script. Both wait until HB-0826 (the painter rewrite) is done.

## Contents

1. What it is
2. The file: `dev/grass_look.local.json`
3. Rules for every writer
4. Noticing changes made by the other side
5. The painter's side (open)
6. The PM merge path (open)
7. The client's side (built)

## 1. What it is

User, 2026-11-01: "lets build in a debug menu specifically to replace the grass painter slider settings - I want to be
able to adjust in real time". The Debug-tab row "Grass look menu" (Debug builds only, `DEF_CLAUDE_TESTING`) opens a
window with every grass painter control: the 38 sliders, the pass picker, the pass switches, the mask and the bald
mode. Edits apply to the running game at once. Keys the draw reads each frame show immediately; every other key
regrows the chunks on screen, while the old ones keep drawing until each new one arrives.

Saving follows the other debug tools, as one shared file. User: "Sliders only with a preset save dropdown. So we
would have a single json file both look at. Within that json, there would be a list of saved settings and a single
currently active or set value pointing at an index of the saved presets." Both the client and the painter read and
write it. The PM merges the active preset into the source. The client never writes an archive.

## 2. The file: `dev/grass_look.local.json`

The file sits in the client's dev folder, `<repo>/bin/client/dev/grass_look.local.json`. A deploy leaves `dev/`
alone. It is authored JSON: tab indents, LF line endings, no empty lines.

```json
{
	"format": 1,
	"revision": 7,
	"active": 0,
	"base": {"globals": {}, "passes": [], "high": {}, "variation": {}},
	"presets": [
		{"name": "Connected lawn", "look": {"globals": {}, "passes": [], "high": {}, "variation": {}}}
	]
}
```

| key | type | meaning |
| --- | --- | --- |
| `format` | integer | Always 1. A reader refuses any other value and leaves the file untouched. |
| `revision` | integer >= 0 | Every write adds 1 to it. This is the conflict check (sect. 3). |
| `active` | integer | Index into `presets`. If it is out of range, readers use 0 and do not rewrite the file. |
| `base` | look | The archive's look at the time the file was made. This is the drift check. |
| `presets` | array | `{"name", "look"}` entries, in the order they were saved. |
| `presets[].name` | string | 1-48 printable ASCII characters. Must be unique, ignoring case. |
| `presets[].look` | look | The whole look. |

**A look** has the same shape as `painted_grass.json`'s `look`, and `export_grass.py` copies that shape into
`data/grass_tiles.json` unchanged. It holds:

- `globals`: speed, gust, variance, base_dark, tip_light, edge_fade, bald_tint, mound_shade, object_reach,
  feet_cover.
  - `feet_cover` (HB-0827) is in world px, 0-16, default 7. Grass rooted in front of a body draws over it only up
    to this far above the body's feet line (its depth row: the tile centre it stands on, the same line for every
    column), plus whatever of the body hangs below that line; a lightly bent blade in front draws over the feet. A
    look without the key reads as 7.
- `passes`: every pass, including any switched off, each with its full key set: name, on, mask, noise, clumps,
  bald_mode, dense_overrides_bald, the 20 pass sliders.
  - Height min and Height max run 1-32 px (HB-0827; the GPU texel holds a 5-bit rise).
  - Every blade's rolled height (tuft centre lift, jitter, variation, mound dome; these can exceed Height max) is
    rounded, then clamped to clamp(Height max, 12, 32). With Height max under 12 it is a typical height: blades may
    stand past it, up to 12, exactly as before HB-0827. From 12 up it is a hard cap: taller rolls, tuft centres
    included, are clipped to Height max.
- `high`: blade_width, taper, midrib.
- `variation`: meadow_size, meadow_height, meadow_fullness, height_skew, tuft_variance, blade_spread.

`grass_data.clean_look` must accept every look in the file. A look without a `globals` object or a `passes` array
makes the whole file unreadable.

**No file, or an empty `presets` list**, means the archive's look is in use.

**Drift.** `base` differs from the archive look loaded now. That means the archive was re-exported since the file was
made. Both sides say so (the client puts it on the status line) and keep using the file's look.

## 3. Rules for every writer (client and painter)

1. Read the file again from disk, just before writing.
2. If its `revision` is not the one this side last read, refuse the write. Take the disk state and keep the edits as
   unsaved, then ask the user to save again. The client shows "The file changed outside the game and was reloaded.
   Save again to keep your changes."
3. Apply exactly one change to the state just read: overwrite preset `i`'s look, add a preset (it becomes active), or
   set `active`.
4. Add 1 to `revision`.
5. Write a scratch file beside the original, named `<file>.<writer>.tmp`, then rename it over the original. Each
   writer has its own scratch name so the two never write the same scratch file: the client uses
   `grass_look.local.json.client.tmp` (`write_authored_json_atomic` with `grass_look_presets::scratch_suffix`), and the
   painter uses `grass_look.local.json.painter.tmp` with `os.replace`.
6. If the file is missing when written (never made, or deleted outside), make a new one: `revision` starts at 1 and
   `base` is the archive's look.
7. A file that does not parse is never overwritten. Saving stays off until it is fixed by hand.

## 4. Noticing changes made by the other side

- **The client** checks the file's write time and size once a second through `hb::shared::config::file_watch`. A change
  counts once it has held still for one check, so a save in progress is never read half written. Then it reads the
  file again:
  - With no unsaved edits, it applies the active preset at once. It regrows the grass only when the active look
    actually differs. The status line reads "Reloaded from the file".
  - With unsaved edits, it overwrites nothing. The status line reads "The file changed outside the game" and a Reload
    button appears. Reload drops the unsaved edits.
- **The painter** follows the same rule: its server watches the same write time and pushes the change to the page.
  A clean page applies it. A page with unsaved edits shows a notice and a Reload button.
- Each side updates its stored write time and size after its own writes, so it never reacts to its own save.

## 5. The painter's side (open: tools owner, after HB-0826)

- The painter's look sliders edit the active preset. It has no look-preset list of its own beyond this file: the
  user ruled that the painter's look presets give way to this one list.
- It needs a preset dropdown, Save (overwrites the active preset) and Save as new (adds a preset), as the client
  has.
- Mask painting and placements stay in `painted_grass.json`. The painter keeps its own `look` there as well, since
  the export reads it. The merge (sect. 6) copies the active preset into that look.

## 6. The PM merge path (open)

The plan is a script, e.g. `src/tools/grass_painter/merge_local_look.py`, written after HB-0826. It would:

1. Read `bin/client/dev/grass_look.local.json` and check every look with `grass_data.clean_look`.
2. Refuse when `base` differs from `painted_grass.json`'s `look`, unless `--force`. The archive would have moved on
   under the edit.
3. Write the active preset's look into `painted_grass.json` through grass_data's store, keeping its format and
   revision. Run it with the painter closed, or reload the painter afterwards.
4. Run `export_grass.py`, then put `build/grass_painter/grass_tiles.json` into `stage/client/data/general.hba` as
   `data/grass_tiles.json`. Use the Workbench `replace_entry`, then re-read it from disk.
5. Set the file's `base` to the new archive look and keep the presets. Clearing the file is the user's call.

## 7. The client's side (built)

**For test and perf runs:** a Debug client applies the active preset in `bin/client/dev/grass_look.local.json` from
its first frame, in place of the archive's look. Grass captures and grass timings follow that file whenever it
exists, so a brief that needs the shipped look should check the file is absent first, or say which preset is active.

- `src/client/grass_look_presets.{h,cpp}`: the file (sect. 2-4) and the look being edited.
- `src/client/grass_look_dialog.{h,cpp}`: the window. Its four tabs (Global, Pass, High, Variation) draw their rows
  through the kit's `settings_row_painter`. The header band holds the preset row. The footer band holds the status
  line, Revert, Reset to archive and Reload. Closing the window keeps the edits live for the session; only saved
  presets survive a restart.
- `src/client/in_game_screen_grass_look.cpp`: opening and closing the window from the Debug row, the once-a-second
  file check, and handing the edited look to the grass.
- `src/client/grass_field.{h,cpp}`: `apply_look(look_set, rebake)`:
  - The look holds across map changes.
  - Each new look a bake takes gets a look version, on top of HB-0822's stale-request check (`still_wanted`).
  - Baked chunks keep drawing until their rebake lands.
  - While a slider drags, at most one new look reaches the bakes every 0.15 s.
  - A chunk baked after the first edit gets a fresh GPU key, because the GPU never replaces a chunk it already
    holds.
- `src/client/grass_tiles.{h,cpp}`: `parse_look`, the one parser for the table's look and the menu's.
- Instant keys in the client (read by the draw each frame): speed, gust, base_dark, tip_light, blade_width, taper,
  midrib, object_reach, feet_cover. The painter also treats density, height_min, height_max, bald_tint and mound_shade as
  instant, but the client bakes those, so changing them regrows the grass.
