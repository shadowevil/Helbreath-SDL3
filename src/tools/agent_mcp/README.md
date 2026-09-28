# agent_mcp - client agent bridge (MCP server)

Lets an agent drive and inspect a **running debug client** natively (screenshots, synthetic
input, state queries) instead of relaunching it per check.

## How it fits together

```
agent (MCP host)  <--stdio JSON-RPC-->  agent_mcp.py  <--localhost TCP 8791-->  debug client "c1"
                                        (this dir)         |                    (agent_bridge.*)
                                                           +---- TCP 8792 -->   debug client "c2"  ...
```

- `agent_mcp.py` - a stdlib-only Python MCP server (no pip deps). Translates MCP tool calls into
  one-line JSON commands over a TCP socket.
- The client half is `src/client/agent_bridge.{h,cpp}`, compiled **only in debug builds**
  (`DEF_CLAUDE_TESTING`, auto-derived from `_DEBUG`). Release builds contain none of it.
- The bridge is **on by default** in a live debug run. Disable with `--no-agent-bridge`; move it
  off port 8791 with `--agent-bridge-port N` (also honored by the server via `HB_AGENT_PORT`).
- **The client LISTENS and this server dials out**, one connection per client (a client accepts one
  at a time). So several clients at once is several ports - see "Driving several clients" below.

This bridge is the ONLY client testing method (user rule, 2026-07-10). It replaced the earlier
batch/injection harnesses; any new testing capability hangs off the bridge rather than beside it.

## Use it

1. Build + run a **debug** client (from `bin/client`), in a **real window** - not
   `SDL_VIDEODRIVER=offscreen`, which silently drops it onto the software renderer while the bridge keeps
   answering (`.claude/docs/agent_bridge_playbook.md` section 2). It logs `agent bridge: listening on port 8791`.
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
| `hb_widgets` | list every clickable widget on screen - stable id, label, logical bounds, enabled - so a button is found by NAME instead of a remembered pixel |
| `hb_screenshot` `{name?}` | capture the current frame: returned inline as PNG **and** auto-saved to `build/screenshots` |
| `hb_mouse_move` `{x,y,space?}` | move the cursor |
| `hb_click` `{x,y,space?,right?,shift?,ctrl?}` | move + press/release (in-world: ground=walk, creature=attack) |
| `hb_click_widget` `{id,right?,shift?,ctrl?}` | click a widget BY NAME (id from `hb_widgets`); resolved and clicked in the same frame, so the coordinate can never be stale |
| `hb_mouse_down` `{x,y,space?,right?,shift?,ctrl?}` | move + press and HOLD (half a click - always pair it with a release) |
| `hb_mouse_up` `{x,y,space?,right?,shift?,ctrl?}` | move + release, ending a drag at this point |
| `hb_key` `{name,shift?,ctrl?}` | press a named key (e.g. `tab` toggles combat stance in-world) |
| `hb_modifiers` `{shift?,ctrl?,alt?}` | HOLD a modifier across later commands (Alt crit, Shift run/dash, held Ctrl); a latch ORed over the real keyboard - call bare to read it back |
| `hb_text` `{value}` | type text into the focused field (APPENDS) |
| `hb_set_text` `{value}` | replace the focused field's contents (clear, then type) |
| `hb_wheel` `{x,y,space?,notches}` | scroll the mouse wheel (minimap / camera zoom in-world) |
| `hb_wait` `{ms}` | let an animation/transition settle (server-side sleep) |
| `hb_batch` `{steps:[{tool,arguments}]}` | run a SEQUENCE in one call; stops at the first failure |
| `hb_wait_for` `{conditions,timeout_ms,since?}` | block until the game says it is ready, instead of guessing a sleep |
| `hb_journal_drain` `{since?,max?,channels?}` | read recorded events since a cursor |
| `hb_journal_config` `{channels?,capacity?}` | enable/disable event classes, resize the ring |
| `hb_subscribe` `{enabled,channels?,filter?,exclude?}` | choose what reaches you while streaming |
| `hb_stream` `{enabled}` | live event notifications on/off |
| `hb_kill_player` | ask the SERVER to kill the character being played (the only way to reach a death-gated behaviour) |
| `hb_clients` `{action?,client?,port?,host?,ports?}` | list / discover / register / forget clients, or set which one an omitted selector means |
| `hb_parallel` `{groups}` or `{clients,steps}` | release several clients from one barrier so they act at the same moment |

**Use `hb_batch` by default for anything longer than one action.** The bridge answers each command
within a frame (~16ms), so the cost of driving the client is the number of TOOL CALLS, not the number
of actions - ten clicks in one batch are effectively free next to ten separate calls.

## Driving several clients

Every tool above takes an optional **`client`** handle. **Omit it and nothing changes**: the call goes
to the only registered client, or to the session default when several are registered. A one-client
session never needs any of this.

- **One client per port.** Launch extras with `--agent-bridge-port N` from `bin/client`. Handles are
  fixed by port - 8791 is `c1`, 8792 is `c2`, up to `c8` - so a handle written into a recipe keeps
  meaning the same client. `hb_clients {action:'register', client:'corwin', port:8793}` names one
  yourself, and a later discovery scan leaves a hand-named handle alone.
- **`hb_clients {action:'discover'}`** scans 8791-8798, registers what answers, drops auto-registered
  entries that no longer do, and reports each client's port, reachability and current SCREEN. There is
  no character name anywhere in `get_state`, so nothing here can tell you which character a client is
  playing - track that yourself.
- **`hb_batch` across clients is a sequence.** Steps run strictly in order whichever client each names,
  so a batch that spans clients is never simultaneous and never atomic.
- **`hb_parallel` is the same-moment tool** - `{groups:[{client, steps}]}`, or `{clients:[...], steps}`
  when the steps are identical (they must not be when a coordinate is involved: clients can come up at
  different window sizes). Sockets are connected and warmed first, then every group is released from
  one barrier onto its own thread. **Measured over 8 real clients, 2026-09-05: dispatch skew
  0.08-0.39 ms**, and a **first-reply spread of ~13 ms** - which is the per-client frame pump, since a
  bridge command is answered by the frame that handles it. That second number is dispatch-to-ACK, so a
  first step that starts a heavy transition inflates it (a screen change measured 1060 ms). **Server-
  side ordering is not controlled at all**: this narrows a race, it does not decide one.
- Replies gain a `[c2]` tag and screenshots a `_c2` filename suffix only once more than one client is
  registered, so the single-client transcript is unchanged.
- The journal is per client: its own pump, its own cursor, its own `hb://journal/<handle>/recent`
  resource (the bare `hb://journal/recent` follows the default client). `hb_stream` and `hb_subscribe`
  accept `client:'*'` to apply to every registered client at once.
- **Restart the MCP host** after this file's tool list changes - project MCP servers load their tools
  at session start.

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

## Killing the player on purpose (`hb_kill_player`)

Debug builds only, both sides. It exists because otherwise **nothing gated on player death is testable
at all**: the server sets `client_session::dead` only when a creature lands a lethal blow, and reaching
a creature from the town spawn is a multi-map walk with no return teleport - which leaves the dead chat
gate, the revive flow, corpse rendering for observers and the death UI unreachable.

The client sends `debug_kill_request` (message `0x00F1`, no payload) and **sets nothing locally**. The
server kills through its own existing `kill_player` path and pushes the ordinary
`attack_event{attacker_id=0, killed=1, damage=<hp removed>}` + `entity_hp{hp=0}` back, which is what
puts the client into the dead state. So the resulting state is a real death, not a simulated one, and
the two sides can never disagree about whether the player is dead. `attacker_id=0` is the "no entity"
sentinel: nothing struck the player, so no swing pose or swing sound plays for anyone.

Practical notes:
- The tool returns when the request is **sent**, not when the player is dead - allow a round-trip
  (`hb_wait {ms:500}`) before reading `hb_get_state` or taking a screenshot.
- Only an entered, LIVING session is honoured; the server ignores a corpse asking again, and the
  client refuses outright when it is not in the world (`kill_player needs an entered world with a
  live server connection`).
- Get back up with the **Revive** button on the death window, exactly as after a real death.

## Events and the journal

The client records what happens into a ring buffer; you either PULL it (`hb_journal_drain`) or have
it PUSHED (`hb_stream` + `hb_subscribe`). This is how you answer "did the game actually do it"
without screenshotting and guessing.

**Channels.** Observational: `state.player`, `state.map`, `state.entity`, `audio.sound`,
`visual.damage`, `visual.effect`, `net.packet`, `chat.message`, `ui.screen`, `ui.window`,
`ui.button`. Diagnostic: `client.warnings`, `client.errors`, `net.warnings`, `net.errors`. A selector
matches by **dotted-segment prefix**, so `net` takes `net.packet` and both `net` diagnostics, while
`stat` matches nothing (it is not a whole segment of `state.player`).
`['client.errors','net.errors']` is a standing watch on everything that goes wrong.
`chat.message` and `net.warnings` are declared but silent - there is no chat system yet - and packet
events cover the WORLD socket only, so login and character-select traffic never appears.

**The row shape.** `{seq, t_ms, frame, channel, type, data}`. A run of CONSECUTIVE events with
identical `channel`, `type` and `data` collapses into ONE row that adds `count`, `seq_last` and
`t_ms_last`; a run of one carries none of those and looks exactly as it always did. This exists
because a busy scene blew the tool's output cap - 155,616 characters at `max:2000` - and a filtered
drain of a repetitive scene measured 17,195 -> 296 characters once collapsed.

**`count` is authoritative and cannot be derived.** A filtered drain coalesces the FILTERED
sequence, so a run's seqs are not contiguous: a 104-event footstep run spanned seq 751..1263.
`seq_last - seq + 1` would say 513. Always read `count`.

Three things that have cost real time:

- **`max` counts RAW events, not rows**, so paging and the cursor mean exactly what they did before
  coalescing existed. A `max:5` page returns 5 raw events however few rows that is.
- **A FILTERED drain consumes the cursor for the channels it excluded** - deliberately, since "it
  asked not to see them". So you cannot come back for a different channel over the same window.
  Decide the channel set before you drain, or drain unfiltered and filter your side. Note `dropped`
  will not flag this: `dropped` counts EVICTIONS from the ring. Truncation has its own `truncated`
  field.
- **Once streaming is on, this server drains in the background on the SAME cursor.** The pump polls
  every `JOURNAL_POLL_SECONDS` (0.25s) and folds manual drains in via `note_external_drain`; without
  that fold the two "fight over the same cursor and each sees half the events". **The pump only
  starts once a host subscribes** (`hb_subscribe` / `hb_stream`, or setting a log level) - a session
  that never enables streaming has no pump at all and its manual drains are a private stream. Know
  which case you are in before attributing missing events to the pump.

**`hb_journal_config` cannot be used as a pure read** - called with no arguments it errors rather
than returning the current config, so there is no way to list channels from the bridge. The channel
list lives in `src/client/agent_journal.h`.

## Known limitations (and how to work around them)

- **No "click creature by id".** `hb_probe` reports the attackable creature under a *point*, so you
  still find a creature by probing/screenshotting its on-screen position, then click that pixel. A
  future "attack creature `<id>`" command (bypassing pixel-picking) would remove the last bit of
  screen-space search for a moving target.
- **Screenshots are full-window PNGs (~3.7 MB each).** `build/screenshots/` has a hard 20MB cap
  (user rule); prune back under it before finishing, and only your own captures.
- **A drag is `hb_mouse_down` -> `hb_mouse_move` (as many as it needs) -> `hb_mouse_up`.** `hb_click`
  still presses and releases at ONE point in one frame and can never express a drag; the two halves
  are separate commands for that. Put the whole gesture in ONE `hb_batch` - between two tool calls the
  client is left holding the button, and anything that fires on a release (or on losing focus) can go
  off in the gap. The pair is what makes the drag-only surfaces reachable: the chat resize grip, the
  bag window's item tooltip (drawn mid-drag only), and cross-window item drags.
- **The arrow keys do not move the player.** They are accepted and do nothing in-world; movement is
  click-only. A consequence: walking into a wall to provoke a server `move_reject` has no reachable
  input path, because click-to-move pre-filters blocked tiles client-side.
- **No sky/light state and no sub-tile position anywhere** (probe, get_state or journal).
  `state.player`'s movement event is a tile-boundary DELTA by design, not a per-frame position, so
  render-smoothness questions are not answerable from here at any sampling rate.

- **`hb_widgets` covers UI, not the world.** It reports what a screen and its dialogs declare as
  interactive; it has no notion of a tile, a creature or a ground position. In-world targeting is
  still `space:"window"` + `hb_probe`, and always will be - a creature is not a widget.
- **A latched modifier outlives your test.** `hb_modifiers` holds a key down until something releases
  it, so a forgotten `{"alt": true}` makes every later attack critical and the next test inherits a
  client that is lying to it. Release in the same batch that latches, and `hb_modifiers` with no
  arguments reads back what is held.

Resolved by later additions: field replacement -> `hb_set_text`; clicking what you see + verifying
translation -> `space:"window"` + `hb_probe`; hardcoded menu coordinates -> `hb_widgets` +
`hb_click_widget`; held modifiers (Alt criticals, Shift run) -> `hb_modifiers`. `hb_wait_for`'s event
condition works and always did - the key is `channel`, and an earlier revision of this file said
`class`, which is a key the client has never accepted.

## Screenshots

`hb_screenshot` saves each capture to `build/screenshots/` (resolved from this script's own
location, so the launch directory does not matter) and also returns it inline. Pass `name` to
label the file (`hb_screenshot {"name": "login_filled"}` -> `build/screenshots/login_filled.png`);
without it the stem is a timestamp (`shot_YYYYMMDD_HHMMSS.png`). Existing files are never
clobbered - a numeric suffix is appended. Override the directory with the `HB_SCREENSHOT_DIR`
env var. Captures are full-window PNGs (a few MB each), so prune `build/screenshots` when it grows.
