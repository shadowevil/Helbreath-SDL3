# agent_mcp - client agent bridge (MCP server)

Lets an agent drive and inspect a **running debug client** natively (screenshots, synthetic
input, state queries) instead of relaunching it per check.

## How it fits together

```
agent (MCP host)  <--stdio JSON-RPC-->  agent_mcp.py  <--localhost TCP-->  debug client
                                        (this dir)                         (agent_bridge.*)
```

- `agent_mcp.py` - a stdlib-only Python MCP server (no pip deps). Translates MCP tool calls into
  one-line JSON commands over a TCP socket.
- The client half is `src/client/agent_bridge.{h,cpp}`, compiled **only in debug builds**
  (`DEF_CLAUDE_TESTING`, auto-derived from `_DEBUG`). Release builds contain none of it.
- The bridge is **on by default** in a live debug run. Disable with `--no-agent-bridge`; move it
  off port 8791 with `--agent-bridge-port N` (also honored by the server via `HB_AGENT_PORT`).

This bridge is the ONLY client testing method (user rule, 2026-07-10). It replaced the earlier
batch/injection harnesses; any new testing capability hangs off the bridge rather than beside it.

## Use it

1. Build + run a **debug** client (from `bin/client`), in a **real window** - not
   `SDL_VIDEODRIVER=offscreen`, which silently drops it onto the software renderer while the bridge keeps
   answering (`claude_docs/agent_bridge_playbook.md` section 2). It logs `agent bridge: listening on port 8791`.
2. The server is registered in the repo-root `.mcp.json` (as `helbreath-client`); approve/enable it in
   the agent host, then **restart the host** so it launches `py -3 src/tools/agent_mcp/agent_mcp.py`.
   The tools then appear as `mcp__helbreath-client__hb_*`. (Project `.mcp.json` servers load as tools at
   session start - they do NOT show in the desktop app's "Connectors" pane, which is for remote connectors.)
3. Call the tools:

| tool | what it does |
|---|---|
| `hb_ping` | confirm the client is reachable (returns the build string) |
| `hb_get_state` | active screen id, transition flag, cursor, mouse position |
| `hb_probe` `{x,y,space?}` | diagnostic: resolve a point -> logical coord + (in-world) world tile, attackable creature, player tile/stance, HUD/stance hit-test |
| `hb_screenshot` `{name?}` | capture the current frame: returned inline as PNG **and** auto-saved to `build/screenshots` |
| `hb_mouse_move` `{x,y,space?}` | move the cursor |
| `hb_click` `{x,y,space?,right?,shift?,ctrl?}` | move + press/release (in-world: ground=walk, creature=attack) |
| `hb_key` `{name,shift?,ctrl?}` | press a named key (e.g. `tab` toggles combat stance in-world) |
| `hb_text` `{value}` | type text into the focused field (APPENDS) |
| `hb_set_text` `{value}` | replace the focused field's contents (clear, then type) |
| `hb_wheel` `{x,y,space?,notches}` | scroll the mouse wheel (minimap / camera zoom in-world) |
| `hb_wait` `{ms}` | let an animation/transition settle (server-side sleep) |

## Coordinates

Two spaces, selected per mouse call by `space`:
- **`logical`** (default) - the game's logical UI space (640x480 for menus; `ui_width`x480 in-world,
  where `ui_width` widens to fill the window).
- **`window`** (aliases `output`, `screenshot`) - **the pixel you measured off a screenshot.** A
  screenshot is captured at the render OUTPUT resolution, so its pixels are output pixels; the bridge
  maps them with `output_to_logical` (output size + logical presentation rect), which is correct even
  under **high-DPI** where output pixels != window points (the window is created HIGH_PIXEL_DENSITY, so
  on a scaled display the screenshot is LARGER than the window's point size). Use this in-world and for
  any "click what I see" action. (Real human mouse input, by contrast, arrives in window points and uses
  `window_to_logical` - a separate path, unchanged.)

Injected input runs through the same event path as real input (see `src/client/events.h`). Use
`hb_probe` to verify a pixel resolves where you expect (and, in-world, which tile/creature it hits)
before clicking - it also reports `output_size` vs `window_size` so you can see the DPI factor. Note the
camera is player-locked, so a fixed screen pixel maps to a *different* tile after the player moves -
re-`hb_probe` (or re-screenshot) between moves rather than reusing a stale coordinate.

## Known limitations (and how to work around them)

- **No "click creature by id".** `hb_probe` reports the attackable creature under a *point*, so you
  still find a creature by probing/screenshotting its on-screen position, then click that pixel. A
  future "attack creature `<id>`" command (bypassing pixel-picking) would remove the last bit of
  screen-space search for a moving target.
- **Screenshots are full-window PNGs (~3.7 MB each).** Prune `build/screenshots` periodically.

Resolved by later additions: field replacement -> `hb_set_text`; clicking what you see + verifying
translation -> `space:"window"` + `hb_probe`.

## Screenshots

`hb_screenshot` saves each capture to `build/screenshots/` (resolved from this script's own
location, so the launch directory does not matter) and also returns it inline. Pass `name` to
label the file (`hb_screenshot {"name": "login_filled"}` -> `build/screenshots/login_filled.png`);
without it the stem is a timestamp (`shot_YYYYMMDD_HHMMSS.png`). Existing files are never
clobbered - a numeric suffix is appended. Override the directory with the `HB_SCREENSHOT_DIR`
env var. Captures are full-window PNGs (a few MB each), so prune `build/screenshots` when it grows.
