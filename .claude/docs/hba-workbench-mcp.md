# HBA Workbench - MCP Agent Guide

*SPLIT 2026-10-20 (HB-0701 item 3): this file is the INDEX; the detail lives in `.claude/docs/hba-workbench-mcp/`, one sidecar per area. This reverses the earlier "stays whole" call in `documentation_standards.md` sect. 6: the gotchas are still the expensive part, but they now sit in sidecars named for the job (saving, pivots), and the binding Workbench rules are repeated here in full so no one can skip them by reading only a tool table. **Section numbers are unchanged** - "hba-workbench-mcp.md sect. N" resolves to the sidecar named below.*

How an AI agent drives the **Helbreath Archive Workbench** (the Avalonia app that edits `.hba`
archives) through its built-in MCP server. The server lets you inspect and edit archives - browse
entries, edit spritesheet frames/pivots, drive the animation preview, and take screenshots - with no
mouse or keyboard.

The asset-side view - which archive holds which data file, and the edit loop in project terms - is
`.claude/docs/assets.md`.

## Binding rules (read these even if you read nothing else)

- **The Workbench stays open** (user rule, 2026-10-14: "once the workshop is open, do not close the workshop.
  Leave it open, open the hba files in the same workshop."). Reuse the running instance; never call `quit`
  after an edit. If it is closed, launch it again (sect. 1).
- **Never `taskkill` the app.** If it must close (the user asks), use `quit`.
- **Keep ONE archive open** (binding working rule); `close_archive` the others as soon as you are done.
- **Always pass `archive` explicitly to `save_archive`.** With no argument it saves the ACTIVE archive,
  which may be the wrong file.
- **A success message is not proof the bytes changed.** Verify a save by the `sha256` re-read from disk
  in the `save_archive` reply, or re-read the value from disk (`reload_archive`).

Why, and the history: [`5.1`](hba-workbench-mcp/5.1-saving-and-one-archive.md).

## Contents

- **1 connect** - endpoint (`127.0.0.1:4000`, not the 8787 default), bearer token, `--mcp` launch and single-instance forwarding, relaunch when closed, tools load at session start only. Read when the tools are absent or unresponsive.
  -> [`hba-workbench-mcp/1-connect.md`](hba-workbench-mcp/1-connect.md)
- **2 permission modes** - this file, sect. 2 below, in full: Off / Observe / Full and which tools each exposes. Read when a tool is hidden or refused, or before relying on a mutation tool.
- **3 tools** - the full surface with arguments, in two sidecars. Read the one for the call you are about to make.
  - **3.1 Observe tools** (read, navigate, screenshot, animation preview, `reload_archive`, `quit`) -> [`3.1-observe-tools.md`](hba-workbench-mcp/3.1-observe-tools.md). Read before calling an inspection tool you have not used this session.
  - **3.2 Full tools** (frame edits, pivots, entries, `save_archive`, extract, settings) -> [`3.2-full-tools.md`](hba-workbench-mcp/3.2-full-tools.md). Read before any edit, save, delete or extract call.
- **4 the loop** - perceive -> navigate -> screenshot -> edit/save, plus the recipe for aligning a multi-frame effect animation from the 1999 pak. Read before your first edit session.
  -> [`hba-workbench-mcp/4-the-loop.md`](hba-workbench-mcp/4-the-loop.md)
- **5 notes and gotchas** (the archive-corrupting and animation-destroying mistakes live here). Read the one matching your edit before saving or changing pivots:
  - **5.1 saving, one archive, paths** - atomic self-proving saves, the wrong-file save of 2026-07-25, `quit` vs `taskkill`, memory vs disk reads, no "save as", JSON path escaping. Read before ANY save or before opening a second archive. -> [`5.1-saving-and-one-archive.md`](hba-workbench-mcp/5.1-saving-and-one-archive.md)
  - **5.2 pivots and alignment** - frame edits target the current sheet, pivots are the motion path, `center_all_pivots` and `distribute_pivots` overwrite everything, reading a sheet's pivot state, Guides vs numeric measurement. Read before any bulk pivot change. -> [`5.2-pivots-and-alignment.md`](hba-workbench-mcp/5.2-pivots-and-alignment.md)

## 2. Permission modes

| Mode | What's available |
|------|------------------|
| **Off** | Server stopped. |
| **Observe** | Read + navigate + screenshots (18 tools). No content changes, no disk writes. |
| **Full** | Everything, incl. edit/save/delete/extract (44 tools - the 18 above plus 26 more). |

Mutation tools are **hidden and refused** in Observe (`tools/list` shows only what the current mode
allows; calling a higher-mode tool returns a JSON-RPC error). Check the mode with `ping` or
`get_state`. **Modes gate destructive tools.** Delete/save/extract need **Full**. In Observe they're
hidden and refused.

## 3. Tools

Results are JSON: read tools return a JSON object/array; action tools return `{ "ok": bool, "message":
string }` (failures set the MCP `isError` flag); `screenshot` returns image blocks. The argument tables
are in 3.1 (Observe) and 3.2 (Full), linked above.
