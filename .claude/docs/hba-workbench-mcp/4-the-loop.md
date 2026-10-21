# hba-workbench-mcp sect. 4 - how to work (the loop)

*Part of [`hba-workbench-mcp.md`](../hba-workbench-mcp.md) (the index). Read before your first edit session, or when aligning an effect animation.*

1. **Perceive first.** Call `get_state` (and `get_frames` / `get_entry`) before acting - it gives exact
   numbers, so you rarely need a screenshot to know the state.
2. **Navigate, then act.** `open_archive` -> `select_entry` -> operate on the current entry. Frame tools
   act on the spritesheet currently on screen, so `select_entry` it first.
3. **Screenshot to confirm.** Use `screenshot` (including spawned windows like `animation`) to verify a
   visual result. Step frames one at a time with `animation_control goto`/`next` for precise inspection.
4. **Edit -> save.** Mutations only change memory + mark the archive dirty; call `save_archive` to
   persist. `get_state` shows `dirty` per archive, and the save reply proves the disk
   ([5.1](5.1-saving-and-one-archive.md)).

## Aligning a multi-frame effect animation

A frame's pivot is its **motion path**, not decoration: the client blits at `anchor + pivot`, so the
pivots alone decide whether a sheet reads as a rising column or a blob pulsing in place (the rules for the
pivot tools are [5.2](5.2-pivots-and-alignment.md)). The recipe
that worked (energy_ball_3, 2026-07-25):

1. **Read the intent from the 1999 pak.** Find the source sprite in
   `working/reference/historical/projects/assetpack/recipes/effects.json` (`{"src": "effect5_002", "id":
   "energy_ball_3"}` = `effect5.pak` sprite 2), then read its frame table: per-frame
   `sx, sy, szx, szy, pvx, pvy` at `start + 104 + i*12`, where `start` is the int at `24 + N*8` and
   the frame count is the int at `start + 100` (`working/reference/analysis/refined/asset-formats.md` sect. B).
   Same pivot convention as ours, so those pivots are directly usable as the reference motion.
2. **Solve it numerically, not by eye.** `export_frames_json`, then compute the pivots in a script -
   e.g. ride each frame's CENTRE up a straight line between the original's first and last centre
   heights, so the rise has no stutter (`pivotY = centre - h/2`, `pivotX = -w/2` to hold the column).
   Simulate the result against a `caster_body_height` (80px) reference before committing; the client
   math is just `dest = anchor + pivot`, so a simple compositing script predicts it exactly.
3. **Apply in bulk** with `import_frames_json` (one call for the whole table), never frame-by-frame.
4. **Confirm in the tool**: `view_animation` with `guides:true` (anchor crosshair) and `onion:true`,
   then `animation_control goto` the first and last frames - frame 0 should sit at the crosshair and
   the last frame well above it.
