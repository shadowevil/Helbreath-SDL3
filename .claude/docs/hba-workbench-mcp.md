# HBA Workbench — MCP Agent Guide

How an AI agent drives the **Helbreath Archive Workbench** (the Avalonia app that edits `.hba`
archives) through its built-in MCP server. The server lets you inspect and edit archives — browse
entries, edit spritesheet frames/pivots, drive the animation preview, and take screenshots — with no
mouse or keyboard.

---

**Contents** (kept whole on purpose - section 5 is where the archive-corrupting mistakes are
documented, and it is the part most likely to be skipped):

1. **Connect** - endpoint, bearer token, launch, and loading into the agent. (When the MCP tools are
   absent, the workbench is reachable as JSON-RPC over HTTP at that endpoint with the bearer token; that
   is named in one sentence in this section and is not written up as a procedure anywhere.)
2. **Permission modes** - what the app will and will not allow unattended.
3. **Tools** - the full tool surface with arguments.
4. **How to work (the loop)** - open -> read -> write -> save -> re-read to verify.
5. **Notes & gotchas** - one archive at a time, the app stays open between archives, `save_archive` needs
   an explicit `archive`, and a success message is not proof the bytes changed.

The asset-side view - which archive holds which data file, and the edit loop in project terms - is
`.claude/docs/assets.md`.

## 1. Connect

The app hosts a **local-only MCP server** (loopback `127.0.0.1`, bearer-token gated — nothing leaves
the machine). The app must be **running** with integration **enabled**.

**Enable it** — in the app: `Tools ▸ Claude Code Integration ▸ Observe` (read-only) or `Full`
(read/write). The same menu has **Copy connect command**, **Copy .mcp.json config**, **Copy server
URL**, and **Copy bearer token**.

**Register with the agent** (once) — either:

```bash
claude mcp add --transport http hba-workbench http://127.0.0.1:4000/mcp \
  --header "Authorization: Bearer <TOKEN>"
```

or add to the project's `.mcp.json`:

```json
{
  "mcpServers": {
    "hba-workbench": {
      "type": "http",
      "url": "http://127.0.0.1:4000/mcp",
      "headers": { "Authorization": "Bearer <TOKEN>" }
    }
  }
}
```

The port is configurable and **this install uses 4000**, not the app's `8787` default. Leave it there:
`.mcp.json` registers the server at `http://127.0.0.1:4000/mcp`, so moving the app's port without
moving that URL leaves the tools quietly absent. Note the failure mode if the port is ever taken -
whoever binds it first wins, the Workbench then silently binds nothing at all, and its MCP server is
simply missing with no error to explain it. The token is per-install, stored next to the exe. Once
registered, the agent auto-connects whenever the app is up.

**Launch from the agent** — start the app with the server already on (and optionally open a file):

```bash
helbreath_archive_workbench.exe --mcp "path\to\file.hba"
```

The app is **single-instance**: if one is already running, a second launch **forwards the file to it**
and **prints the running instance's MCP URL + token** to stdout, so you can connect to the existing
window instead of spawning a duplicate.

**This install (Helbreath).** Already registered in Helbreath's repo-root `.mcp.json` as `hba-workbench`
(alongside the client bridge `helbreath-client`) with the real token, so nothing more to configure. On
this machine:
- Exe (its OWN repo, not Helbreath):
  `C:\Users\ShadowEvil\source\Helbreath-SDL\hba-workshop\src\Hba.Workbench\bin\publish\helbreath_archive_workbench.exe`
- Endpoint `http://127.0.0.1:4000/mcp`; port + token live in `bin/publish/settings.json`
  (`IntegrationPort` / `IntegrationToken`) and are re-printed on every `--mcp` launch.
- **The server only listens while the app is running, launched PROPERLY.** If `settings.json` persists
  `IntegrationMode: Off`, a `--mcp` launch (which forces integration on for that run) is required each
  time - unless you flip the mode to `Full` in the app's menu, which saves it (this install's
  `settings.json` reads `Full`, 2026-10-06). Close the app -> server
  gone -> the `hba-workbench` tools stop responding.
- Bring it up + capture the token non-interactively: launch once to open the window, then a 2nd `--mcp`
  launch with stdout redirected prints the `URL` + `Token` (single-instance forwarding).
- **If the Workbench is closed, launch it again** (user rule, 2026-09-03: "If the workbench is closed
  the rule is to open it again."). A connection refused on port 4000 means relaunch, not improvise:
  run the `--mcp` command above in the background (single-instance, so a second launch just forwards
  the file to the running window), then, if the tools were not loaded at session start, call it as
  JSON-RPC over HTTP with the endpoint and bearer token above. Do not answer an archive question from `working/reference/analysis/map_data/*.json`
  or by grepping `.hba` bytes - those are pipeline data that can drift from the archive, so the answer is
  weaker evidence than the app's, and it hides which artefact the answer came from.

**Loading into the agent.** Like all project `.mcp.json` servers, the `hba-workbench` (and
`helbreath-client`) tools load into the Claude Code toolset only at SESSION START - restart Claude Code
after registering, with the app(s) running. They do NOT appear in the desktop app's "Connectors"
settings pane (that pane is for remote/OAuth connectors); project MCP servers surface as tools instead.

---

## 2. Permission modes

| Mode | What's available |
|------|------------------|
| **Off** | Server stopped. |
| **Observe** | Read + navigate + screenshots (18 tools). No content changes, no disk writes. |
| **Full** | Everything, incl. edit/save/delete/extract (44 tools — the 18 above plus 26 more). |

Mutation tools are **hidden and refused** in Observe (`tools/list` shows only what the current mode
allows; calling a higher-mode tool returns a JSON-RPC error). Check the mode with `ping` or
`get_state`.

---

## 3. Tools

Results are JSON: read tools return a JSON object/array; action tools return `{ "ok": bool, "message":
string }` (failures set the MCP `isError` flag); `screenshot` returns image blocks.

### Observe — perceive & navigate
| Tool | Args | Purpose |
|------|------|---------|
| `ping` | — | Health + version + current mode. |
| `get_state` | — | **Primary "eyes":** open archives (path, dirty, count), active archive, current entry, selected frame, open windows, settings. |
| `list_entries` | `archive?`, `includeFrames?` | All entries: path, type, sizes, flags, dimensions (no decode); `includeFrames` adds every sheet's full frame table (audit a whole archive's pivots in one call). |
| `get_entry` | `path`, `includeText?` | One entry's details; text for data/json; frame table for sheets. |
| `get_frames` | `path?` | Frame table `[{index,x,y,w,h,pivotX,pivotY}]` (defaults to current sheet). |
| `screenshot` | `target?`, `destFile?` | PNG of `main` (default) / `animation` / `all` / a window-title substring; `destFile` writes the PNG(s) to disk instead of returning image blocks. |
| `open_archive` | `path`, `keyPath?` | Open a `.hba` from disk (this is how you open files). |
| `close_archive` | `path` | Close by full path or base name (refuses if unsaved). |
| `select_entry` | `path` | Show an entry in the viewer (like clicking it). |
| `select_frame` | `index` | Select a frame of the current spritesheet. |
| `set_theme` | `mode` | `System` / `Light` / `Dark`. |
| `set_backdrop` | `mode` | Viewer backdrop `Dark` / `Light` / `Grey`. |
| `get_selection` | — | Frame indices currently multi-selected on the canvas. |
| `export_frames_json` | `destFile`, `path?` | Write a sheet's whole frame table to a JSON file (bulk-edit externally, then re-import). |
| `view_animation` | `backdrop?`, `speedMs?`, `play?`, `guides?`, `onion?`, `trail?`, `referenceHeight?` | Open the animation preview for the current sheet. `guides` = pixel grid + anchor crosshair; `onion` = the previous frame faint underneath (shows motion + pivot drift); `trail` = every frame composited at its pivot (the whole motion path at once); `referenceHeight` = a character-scale ground line and head line that many sprite pixels above the anchor (0 = off). |
| `animation_control` | `action`, `frame?`, `speedMs?` | `play`/`pause`/`close`/`next`/`prev`/`first`/`last`/`goto`(+`frame`)/`guides_on`/`guides_off`/`onion_on`/`onion_off`/`trail_on`/`trail_off`. Stepping pauses playback and reports the current frame. |
| `reload_archive` | `archive?`, `force?` | Re-open from disk, replacing the in-memory copy (validates trailer + content hashes). Refuses if dirty unless `force`, which needs Full. |
| `quit` | `force?` | Graceful exit — **the only sanctioned way for automation to close the app**. Refuses mid-save, and on unsaved changes unless `force` (which needs Full). |

### Full — mutate content (marks the archive dirty; save is explicit)
| Tool | Args | Purpose |
|------|------|---------|
| `add_frame` | `x`,`y`,`w`,`h`,`pivotX?`,`pivotY?` | Add a frame to the current sheet. |
| `update_frame` | `index`,`x?`,`y?`,`w?`,`h?`,`pivotX?`,`pivotY?` | Change fields of a frame (omitted = unchanged). |
| `remove_frame` | `index` | Remove a frame. |
| `move_frame` | `index`, `to`, `path?` | Reorder a frame within the sheet. |
| `combine_frames` | `indices?`, `path?` | Merge frames into their bounding-box union (pivot resets to 0,0); no `indices` = the current multi-selection. |
| `select_frames` | `indices` | Set the canvas multi-selection (pairs with `combine_frames`). |
| `delete_all_frames` | `path?` | Drop every frame rect (pixels kept). |
| `center_pivot` | `index?` | Snap a frame's pivot to its centre. |
| `center_all_pivots` | `path?` | Snap EVERY frame's pivot to its centre. **Destroys authored animation alignment** — see §5. |
| `distribute_pivots` | `anchor`, `fromY`, `toY`, `path?`, `horizontal?`, `constantX?`, `fromX?`, `toX?`, `easing?` | Author a whole animation's motion path in one call: spread the pivots along a line, walking a chosen reference point (`centre`/`bottom`/`top`) on each frame — **not** the raw pivot. **Overwrites every pivot on the sheet** — see §5. |
| `auto_rectangle` | `path?` | Detect frame rects from pixels (8-connected blobs, overlaps merged, reading order). Additive on an existing sheet; promotes a plain image to a sheet. |
| `arrange_frames` | `tight?`,`columns?`,`spacing?`,`margin?`,`maxWidth?`,`maxHeight?`,`path?` | Repack a sheet's pixels + frame table (shelf-pack or grid). |
| `import_frames_json` | `sourceFilePath?` or inline `frames?`, `path?` | Replace a whole frame table from a JSON file or an inline `frames` array (give one of the two) — **the bulk-edit path** (pair with `export_frames_json`). |
| `replace_frame` | `index`, `sourceFilePath`, `path?` | Replace one frame's pixels (image must match the frame's exact w/h). |
| `extract_frame` | `index`, `destFile`, `format?`, `path?` | Export a single frame's pixels. |
| `undo` / `redo` | — | Undo/redo the last edit to the entry on screen (per-entry history). |
| `set_entry_text` | `path`, `text` | Replace a data/json entry's text. |
| `add_file` | `entryPath`, `sourceFilePath`, `archive?` | Add a file from disk (overwrites existing path). |
| `replace_entry` | `path`, `sourceFilePath` | Replace content in place (images decode to RGBA + update dims). |
| `rename_entry` | `oldPath`, `newPath` | Rename/move an entry or a folder prefix. |
| `delete_entry` | `path` | Delete an entry or a whole folder prefix. |
| `save_archive` | `archive?` | **Durable** write: returns only after the bytes are flushed and atomically swapped, and reports the number of `entries` written plus each file's path, size, and a **sha256 re-read from disk** as proof. Dirty clears only on success. |
| `extract_entry` | `path`, `destFile`, `format?` | Export one entry (images re-encoded png/webp; else raw). |
| `extract_all` | `destDir`, `archive?` | Export the whole archive to a folder. |
| `set_setting` | `key`, `value` | `autoSave`(bool), `compressionLevel`(1-22), `extractImageFormat`(png/webp), `backdrop`. |

---

## 4. How to work (the loop)

1. **Perceive first.** Call `get_state` (and `get_frames` / `get_entry`) before acting — it gives exact
   numbers, so you rarely need a screenshot to know the state.
2. **Navigate, then act.** `open_archive` → `select_entry` → operate on the current entry. Frame tools
   act on the spritesheet currently on screen, so `select_entry` it first.
3. **Screenshot to confirm.** Use `screenshot` (including spawned windows like `animation`) to verify a
   visual result. Step frames one at a time with `animation_control goto`/`next` for precise inspection.
4. **Edit → save.** Mutations only change memory + mark the archive dirty; call `save_archive` to
   persist. `get_state` shows `dirty` per archive, and the save reply proves the disk (§5).

### Aligning a multi-frame effect animation

A frame's pivot is its **motion path**, not decoration: the client blits at `anchor + pivot`, so the
pivots alone decide whether a sheet reads as a rising column or a blob pulsing in place. The recipe
that worked (energy_ball_3, 2026-07-25):

1. **Read the intent from the 1999 pak.** Find the source sprite in
   `working/reference/historical/projects/assetpack/recipes/effects.json` (`{"src": "effect5_002", "id":
   "energy_ball_3"}` = `effect5.pak` sprite 2), then read its frame table: per-frame
   `sx, sy, szx, szy, pvx, pvy` at `start + 104 + i*12`, where `start` is the int at `24 + N*8` and
   the frame count is the int at `start + 100` (`working/reference/analysis/refined/asset-formats.md` §B).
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

---

## 5. Notes & gotchas

- **Saves are atomic and self-proving (fixed 2026-07-25).** `save_archive` returns only once the bytes
  are flushed and atomically swapped over the old file, and its reply carries each file's size and a
  **sha256 re-read from disk** - compare that to your own hash of the file and the save is verified in
  one call. A crash mid-save leaves the complete old or complete new file, never a torn one. (History:
  before this fix a save could be silently lost by killing the app right after it returned ok; the old
  workaround of `close_archive` + `open_archive` to prove the disk is no longer needed, though
  `reload_archive` still does it in one step.)
- **Keep ONE archive open; close the others as soon as you are done with them** (binding working
  rule). `save_archive` with no `archive` argument saves the ACTIVE archive, which is not necessarily
  the one you just edited: with two archives open, a save landed on the wrong file (2026-07-25 - the
  edits stayed unsaved in memory while an untouched 96 MB archive was rewritten). Two habits prevent
  it: `close_archive` the moment an archive is no longer needed, and always pass `archive` explicitly
  to `save_archive`. `get_state` lists what is open and which are dirty - check it before saving.
- **The Workbench stays open** (user rule, 2026-10-14: "once the workshop is open, do not close the workshop.
  Leave it open, open the hba files in the same workshop."). Check `get_state` / `ping` first and reuse the
  running instance: `close_archive` the finished archive, `open_archive` the next. Launch it only when it is not
  running, and never call `quit` after an edit.
- **Never `taskkill` the app.** If it ever must close (the user asks), use the `quit` tool: it refuses mid-save
  and on unsaved changes (unless `force`), which is exactly the protection a hard kill bypasses.
- **`extract_entry` / `get_frames` read the app's MEMORY, not the disk.** That is what you want while
  editing, but it means they confirm an edit was *applied*, not that it was *saved*; the save proof is
  the sha256 above.
- **Pivots ARE a multi-frame effect's motion path** (the client blits at `anchor + pivot`), so any
  bulk pivot operation replaces the animation, not just an offset. `center_all_pivots` on an already
  authored sheet flattens its motion to a blob pulsing in place - reach for it only on a sheet whose
  pivots were never authored. Nothing is lost by an accident here: edits are in-memory, `undo` has
  per-entry history, and only `save_archive` touches the file.
- **`distribute_pivots` is the tool that AUTHORS that motion path** - the constructive counterpart to
  `center_all_pivots`. It rewrites **every** pivot on the sheet in one undoable step, so on an already
  authored sheet it replaces the existing motion just as thoroughly; read the sheet with `get_frames`
  first if the current pivots matter. What makes it the right tool rather than a loop of
  `update_frame` is *what* it interpolates: a reference point you choose on each frame - its `centre`,
  `bottom` or `top` edge - and **not** the raw pivot. The pivot is the frame's top-left offset, and
  these sheets are tight crops of varying size, so lerping the pivot directly makes a taller frame sit
  higher at the same intended position, which is exactly the per-frame jitter you are trying to remove.
  `anchor: "bottom", fromY: 0, toY: 0` pins every frame's bottom edge to the ground line regardless of
  its height (art that grows upward without drifting); `anchor: "centre"` with `fromY`/`toY` walks the
  centre from one to the other (an effect that travels). Rounding is half-to-**even**, identical to
  `center_pivot`, so the two agree on every frame. The call returns the frame table it produced, so
  there is no need to follow it with `get_frames`.
- **Reading a sheet's pivot state** (as of 2026-07-25: 117 unauthored / 30 authored / 1 fixed here):
  the assetpack bake **strips every pivot to 0,0** and leaves them to be hand-authored per effect
  afterwards (`working/reference/historical/projects/assetpack/main.cpp:223-224` and the recipe's own
  description), so **all-zero = never authored yet** - that is the backlog, not a bug, and in practice
  an effect gets its pivots authored when it is first brought into a spell. All-`(-w/2, -h/2)` instead
  means someone centred it (a reasonable first pass, but it encodes no motion); `energy_ball_3` was
  the only sheet in that state.
  The 1999 pak's own per-frame pivots are the reference for authoring: same `anchor + pivot` convention
  (`dX = sX + pvx`, `working/reference/original/Client/Sprite.cpp:105`), so they can be read straight out of
  `working/reference/original/Helbreath/SPRITES/<pak>.pak` and used as the reference motion path.
- **Local only.** The server binds `127.0.0.1` and requires the bearer token on every request. Nothing
  is sent off-machine.
- **JSON path escaping.** Tool args are JSON — pass paths with **forward slashes** (`C:/dir/x.hba`) or
  escaped backslashes. Archive-targeting tools also accept the **base name** (e.g. `"x.hba"`), which
  sidesteps path escaping entirely.
- **No "save as".** `save_archive` writes back to the open file's path. To save under a new name, copy
  the file on disk first, then `open_archive` the copy and save.
- **Modes gate destructive tools.** Delete/save/extract need **Full**. In Observe they're hidden and
  refused.
- **Frame edits target the current sheet.** They go through the live editor, so select the spritesheet
  first; the correct archive is marked dirty automatically.
- **Pixel-perfect alignment.** The animation preview's **Guides** overlay (pixel grid + a crosshair
  through the pivot anchor) is the fast **visual** check — toggle it with `view_animation guides:true`
  or `animation_control guides_on`. For the **numeric ground truth**, measure the raw sprite pixels
  yourself (extract the sheet and analyse it): the preview auto-fits and integer-zooms, so screenshots
  are for spotting issues, not sub-pixel measurement.
