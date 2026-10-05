# Driving the game client via the MCP bridge (agent playbook)

How to drive and inspect the **running** client for testing - screenshots, synthetic input, live
state - without relaunching it per check. This captures the hard-won specifics (coordinate model,
combat quirks, screen layouts, test fixtures) so you do not rediscover them.

- **Tool reference** (schemas, install): `src/tools/agent_mcp/README.md`.
- **Architecture / why**: `.claude/design/decisions/agent-test-harness.md`.
- This file is the **operational playbook**: launch -> log in -> create a character -> play.

---

**Contents** (kept whole on purpose - this is an operational playbook, and sections 4 and 7 are the
ones that cost time when skipped):

1. **How it fits together** - the client, the bridge, the MCP server.
2. **Launch a client to drive** - the commands, the flags, and what to check first.
2a. **SEVERAL clients at once** - the multi-client recipe, and what "at the same moment" buys you.
3. **The tools (26)** - one line each, then the testing kill (3a) and the journal (3b).
4. **Coordinates (READ THIS)** - logical vs output pixels; the single most expensive mistake here.
5. **End-to-end** - log in -> world -> combat.
6. **Known-good coordinates** - logical 640x480 menu positions.
7. **Gotchas** - the expensive discoveries, including what the bridge CANNOT do.
8. **Test fixtures + direct-wire check** - the raw-socket fallback when the MCP tools are absent.

## 1. How it fits together

```
agent (MCP host)  <-- stdio JSON-RPC -->  agent_mcp.py  <-- localhost TCP 8791 -->  debug client "c1"
                                          (src/tools/agent_mcp)   |                 (src/client/agent_bridge.*)
                                                                  +-- TCP 8792 -->  debug client "c2"
                                                                  +-- TCP 8793 -->  debug client "c3"  ...
```

**The client is the LISTENER; the MCP server dials out.** Each client owns one port and accepts one
bridge connection at a time, so N clients is N ports and N connections from the one MCP server - see
section 2a. A single-client session never has to think about any of this.

- The client half (`src/client/agent_bridge.*`) is compiled ONLY in debug builds (`DEF_CLAUDE_TESTING`)
  and is **on by default** in a live debug run. Disable `--no-agent-bridge`; move port
  `--agent-bridge-port N` (default 8791, env `HB_AGENT_PORT` for the server side).
- Pumped once per frame after render / before present, so a screenshot grabs the just-drawn frame and
  injected input flows through the exact same path as real input (`src/client/events.h`).

## 2. Launch a client to drive

1. Build debug: `& "C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe" helbreath.slnx /p:Configuration=Debug /p:Platform=x64 /m /v:minimal /nologo`
2. Run it **from `bin/client`**, in a **real window** - there is no headless mode any more:
   ```powershell
   Start-Process -FilePath '.\client.exe' -ArgumentList '--start-screen','login' `
     -WorkingDirectory (Resolve-Path '.\bin\client') -PassThru
   ```
   **Do not set `SDL_VIDEODRIVER=offscreen`.** The renderer asks for SDL's `gpu` backend on `vulkan`
   (`sdl_renderer.cpp:70,118-121`) and the offscreen video driver offers only the SOFTWARE renderer
   (`sdl_renderer.cpp:287`), so renderer creation falls back (`sdl_renderer.cpp:166-173`) and every
   shader path switches itself off (`... exposes no GPU device`, `sdl_renderer.cpp:1340-1347`). It does
   not crash - **that is the trap**: the client starts, the bridge answers, screenshots come back, all
   off a backend no player runs. Minimize the window once it is up, or park it behind another; nothing hides it. Do not rely on
   `-WindowStyle Minimized`: a window that starts minimized is forced back to shown before the renderer
   exists (a 0x0 start used to crash the NVIDIA driver), so minimize it as a separate step after launch.
   **Restore it before any screenshot you mean to look at, and before any click or probe you mean to
   trust:** a minimized client skips render and present (`.claude/docs/environment.md` sect. 3), so
   `hb_screenshot` returns the last frame from BEFORE it was minimized, with no error (measured
   2026-09-15 - a capture of weather that had not been drawn yet). The same stall can also break the COORDINATE
   transform, which reads the presentation rect: in one run `hb_probe` reported `ui_width` 640 on a
   1920x1080 16:9 window while minimized and returned `world_tile`s that matched no real arrival, so
   click-to-move wandered, and restoring put `ui_width` back to 853 and made `world_tile` exact again; a
   second run the same day found `hb_probe` STAYING correct while minimized. So the probe is unreliable,
   not reliably broken - do not trust a coordinate taken while minimized either way. **A plain
   `Start-Process` launch can come up minimized on its own** (`IsIconic` true with no minimize step), and
   the first screenshots then come back byte-identical and stale with no error, so check the window state
   right after launch and restore before you read anything (both measured 2026-09-15).

   Launch from `bin/client` so the asset root + HUD scale are correct. `--start-screen <name>` boots
   straight to a screen. The set is CLOSED - `menu, loading, account, settings, exit, login, charselect,
   charcreate` - and there is no value that boots into the world; reaching it always means login ->
   char-select -> Start with the servers up. An unknown name silently falls back to the splash.
   The bridge is compiled ONLY into DEBUG builds, so the DEBUG client must be what's deployed.
   **Fallback when `bin/client/client.exe` is the Release build** (found 2026-09-29): it has no bridge and
   answers `--agent-bridge-port` with `unknown argument`. Run the Debug exe where it was built and point it
   at the deployed assets, keeping the working directory at `bin/client`:
   ```powershell
   $root = Resolve-Path '.\bin\client'
   Start-Process -FilePath (Resolve-Path '.\build\bin\x64\debug\client.exe') `
     -ArgumentList '--asset-root',"$root",'--start-screen','login' `
     -WorkingDirectory $root -PassThru
   ```
   This leaves `bin/client/client.exe` alone. The same launch works per port in sect. 2a.
3. **Rebuilding while a client runs fails** the deploy copy (the exe is locked). Stop the client first.
   Also: BOTH Debug and Release deploy to `bin/client` (last build wins), and Release has NO bridge - so
   if you build Release, build Debug again afterward or `bin/client` will hold a bridgeless exe (or use the
   fallback above).
4. Login / gameplay needs the **dev servers up** (`src/tools/scripts/dev_servers.ps1`), and those need
   **MySQL** running (2026-09-29, MySQL switch: the supervisor refuses to start without it and without the
   three MySQL DLLs in `bin/server` - `environment.md` sect. 3). It is a blocking
   supervisor, not a launcher: it loops forever (background it, or a foreground call hangs to timeout),
   prints nothing to stdout (see `bin/server/supervisor.log`), and on startup force-kills any rival
   supervisor AND any running `worldserver`/`loginserver` - including the session the user is testing on.
   Check whether they are already running before starting your own. It also copies the server exes out of
   `build/` at each restart, so a rebuilt server only takes effect after a supervisor restart.

**MCP registration (both connectors).** Repo-root `.mcp.json` registers two project MCP servers:
`helbreath-client` (this bridge; stdio `py -3 src/tools/agent_mcp/agent_mcp.py`) and `hba-workbench`
(edit `.hba` archives live - http, bearer token; see `.claude/docs/hba-workbench-mcp.md`). Their tools
appear as `mcp__helbreath-client__hb_*` and the workbench tools. Key facts:
- Tools load into the agent toolset **only at Claude Code session start** - after editing `.mcp.json`,
  **restart** (and approve on first use). They do NOT show in the desktop app's "Connectors" settings pane
  (that pane is for remote/OAuth connectors); project MCP servers surface as tools instead.
- Each server only answers while its backing process runs: `helbreath-client` needs a **debug client** on
  8791; `hba-workbench` needs the **Workbench app running, launched with `--mcp`**.
- To exercise the client bridge WITHOUT the MCP host loaded, open a socket to `127.0.0.1:8791` and send
  one JSON object per line (see section 8). (Direct-wire is a fallback, not the normal path - drive via
  the `mcp__helbreath-client__*` tools once they are loaded.)

## 2a. SEVERAL clients at once

For anything that needs two or more characters in the world together - player-state sync, say bubbles
seen by an observer, two players contesting a tile. Verified 2026-09-05 with **eight** real debug
clients driven from one MCP server.

**No client change is needed.** The client already parses `--agent-bridge-port N`
(`application.cpp:112`) and listens on whatever it is given. All the addressing lives in
`agent_mcp.py`.

1. **Launch one client per port**, each from `bin/client`:
   ```powershell
   $root = Resolve-Path '.\bin\client'
   foreach ($port in 8791..8796) {
     Start-Process -FilePath "$root\client.exe" `
       -ArgumentList '--start-screen','login','--agent-bridge-port',"$port" `
       -WorkingDirectory $root -PassThru
   }
   ```
   **Record the PIDs.** Stopping only your own is a binding rule - a `client.exe` you did not launch
   may be the user testing.
2. **`hb_clients {action:"discover"}`** - scans 8791-8798, registers whatever answers, and drops
   auto-registered entries that no longer do. It reports each client's port, whether it answers, and
   the **screen it is on**. Since 2026-09-05 `get_state` also reports `character` and `object_id`
   once a client is in the world (both omitted on a menu screen), so a run with several clients can
   attribute each one to the character it is playing without tracking that by hand.
3. **Handles are `c1`..`c8`, fixed by port** (8791 -> `c1`), so `c3` means the same client whether or
   not `c1` is running. `hb_clients {action:'register', client:'corwin', port:8793}` gives one a name
   of your own; a later discovery scan leaves a hand-named handle alone.
4. **Every tool takes an optional `client`.** Omit it and the call goes to the only registered client,
   or to the session default (`hb_clients {action:'default', client:'c2'}`) when there are several.
   **With one client registered, everything behaves exactly as it always has** - same arguments, same
   reply text. Once a second exists, replies gain a `[c2]` tag and screenshots gain a `_c2` filename
   suffix.

**Discovery attaches to ANY client on 8791-8798 - including the user's.** A Debug client the user is
playing listens on 8791, so `discover` registers it as `c1` and makes it the default; on 2026-09-10 a
sound-verification run connected to the user's running client exactly this way. **Never register, drive
or rediscover a client you did not launch**: start your own on a distinct `--agent-bridge-port`, register
it BY NAME, and pass that `client` on every call. Two clients also share `bin/client/client.log` - starting
a second truncates it under the first - so do not run a test client while the user's is open.

**`hb_batch` across clients is a SEQUENCE, not a simultaneous action.** The batch's own `client` is
the default for its steps and a step may name a different one, but steps still run strictly in order,
one at a time. A batch spanning clients cannot be atomic and does not try to be.

**`hb_parallel` is the same-moment tool.** Give it groups (`[{client, steps}]`, or the shorthand
`clients: [...]` + shared `steps`). It connects and warms every socket first, then releases all
groups from one barrier onto their own threads. What it can and cannot promise, measured 2026-09-05
over 8 clients:
- **Dispatch skew 0.08-0.39 ms** - the spread between the first commands leaving the MCP process.
  Reported per run, so you get a number rather than a promise.
- **First-reply spread ~13 ms** for a plain action - each client only acts when its own next frame
  pumps the bridge, so this is the real per-client jitter, about one frame at 60 fps. It is measured
  dispatch-to-ACK, so a first step that starts a heavy transition inflates it hugely (a screen change
  measured 1060 ms). Put the cheap action first if you want the number to mean jitter.
- **Server-side ordering is NOT controlled.** Nothing here decides which packet the world server
  processes first. `hb_parallel` narrows the window; it does not decide the race. If a test needs a
  guaranteed order, it needs a server-side hook, not this.
- Not atomic: a group that fails stops its own steps while the others carry on, and every group's
  outcome is reported. Two groups may not name the same client.

**Restart the MCP host to get `hb_clients` / `hb_parallel`** - project MCP servers load their tool
list at Claude Code session start.

## 2b. Reusable flows (`hb_driver`, `hb_flow.py`)

Do not write a scratch driver. Import `src/tools/agent_mcp/hb_driver` or run the CLI `python
src/tools/agent_mcp/hb_flow.py <flow> --port N` (`--help` lists the flows; the README section "Reusable
flows" lists the API). With the MCP host, the `hb_flow` tool runs the same flows on a registered client.
- `running.launch_client(port)` launches the debug exe from its existing path with stdout and stderr to
  null (otherwise the Bash tool hangs), mutes through `client.json`, and on any exit stops only that PID and
  restores `client.json` and `remembered_account.txt` byte-identical.
- Identities (account + password) live in a JSON file under `working/` and are never printed.
- Enter-world readiness is `screen_changed {to: in_game_screen}` plus `get_state.object_id`, never
  `window_closed entering` (it fires up to 83 ms before the in-game screen is active).
- Traps the flows already handle: Enter on character select enters the world, so never press it to dismiss
  a message; editing the login account field deletes `bin/client/remembered_account.txt`.

**Test accounts (HB-0205).** Do not make an account per run: ask the PM (SendMessage to `main`: purpose, how
long) for one of the pool's `pool01`..`pool10` (one kitted character each, `Pool01`..`Pool10`). The PM
replies with the names; log in with `python src/tools/test_accounts/test_accounts.py password --account
<name> --identity-file <working/... path>` then `hb_flow.py login --identity <that file>`, or from Python
`test_accounts.identity_for("<name>")` - the password is never printed. Log out and tell the PM when done.
The store `working/test_accounts/accounts.json` is gitignored and the PM's alone. PM side, for reference:
`provision --pm` / `checkout --pm --by "<who: why>"` (kits it; the character must be logged out) /
`release --pm --account <name>` / `kit --pm --account <name>`; `list` shows the leases.

## 3. The tools (26)

`hb_ping`, `hb_get_state`, `hb_probe`, `hb_widgets`, `hb_screenshot {name?}`,
`hb_mouse_move {x,y,space?}`, `hb_click {x,y,space?,right?,shift?,ctrl?}`,
`hb_click_widget {id,right?,shift?,ctrl?}`, `hb_mouse_down` / `hb_mouse_up` (same arguments as
`hb_click`), `hb_key {name,shift?,ctrl?,repeat?}`, `hb_modifiers {shift?,ctrl?,alt?}`,
`hb_text {value}`, `hb_set_text {value}`, `hb_wheel {x,y,space?,notches}`, `hb_wait {ms}`,
`hb_kill_player`. Full schemas in the README.

**Every one of them takes an optional `client` handle** (section 2a); omit it for the single-client
case. Two tools address clients instead of being addressed at one: **`hb_clients`** (list / discover /
register / forget / default) and **`hb_parallel`** (release several clients from one barrier).

Highlights:
- **`hb_screenshot`** auto-saves to `build/screenshots/` AND returns the PNG inline. Optional `name` stem.
- **`hb_set_text`** clears then types - use it, not `hb_text`, for a field that may be prefilled.
- **`hb_probe`** is your friend in-world (see next section).
- **`hb_widgets` + `hb_click_widget` are how you drive MENUS now** - ask what is on screen, click it
  by name. Section 6's coordinates are kept only as a cross-check and a fallback.
  **If those three tools are ABSENT from your tool list, your MCP host predates them** - project MCP
  servers load their tool list at Claude Code session start, so a session open when they were added
  still shows the old 23. Restart the host, or fall back to section 6's coordinates plus `hb_probe`,
  which is what they replace. This has already cost one session time, precisely because the playbook
  said to use a tool the session could not see.
- **`hb_kill_player`** is the only route to a death-gated behaviour - it ASKS the server to kill you
  (section 3a), it does not fake death locally.
- `hb_key` names: `up down left right enter escape backspace delete home end tab` and letters
  `a c g h m o p r s u v w x z` and `plus minus`. `tab` toggles combat stance in-world.
- **The arrow keys do NOT move the player.** They are accepted and do nothing in-world - measured
  2026-09-03, 8 presses produced zero journal events of any kind, not even a rejection. **Movement
  is click-only**, so anything needing sustained directional input (walking into a wall to provoke
  a server `move_reject`) has no reachable input path: click-to-move pre-filters against the
  client's own collision copy and never sends a step onto a blocked tile.

## 3a. Dying on purpose (`hb_kill_player`)

**Why it exists:** without it, nothing gated on player death is testable at all. The server sets
`client_session::dead` only when a creature lands a lethal blow, there is no HP-set and no god-mode
anywhere, and reaching a monster from the town spawn is a multi-map walk with no return teleport - so
the server's dead chat gate, the revive flow, corpse rendering for observers and the death UI were all
unreachable from a test. This is the one way in.

**It is a REQUEST, not a local state change.** `hb_kill_player` makes the client send
`debug_kill_request` (`0x00F1`, no payload) and set nothing at all. The server kills through its own
existing `kill_player` path and pushes back the ordinary `attack_event{attacker_id = 0, target_id =
<self>, hit = 1, killed = 1, damage = <hp removed>}` followed by `entity_hp{hp = 0}` - the same two
messages a creature's killing blow sends - and THOSE are what put the client into the dead state. So
the dead state you get is a real one; the two sides cannot disagree about whether the player is dead,
which a client-side "pretend I died" would have guaranteed they did. `attacker_id = 0` is the "no
entity" sentinel (the same one `chat_message` uses): nothing struck the player, the client resolves the
attacker to `nullptr`, and so no swing pose and no swing sound play for the victim or any observer.

Both halves are `DEF_CLAUDE_TESTING` - a release build contains neither the send nor the handling.

Using it:
- **It returns when the request is SENT, not when the player is dead.** Allow a round-trip - a
  `hb_wait {ms:500}` - before `hb_get_state` or a screenshot, or you will capture a living character.
- **Only from the entered world, and only while alive.** The client refuses otherwise
  (`kill_player needs an entered world with a live server connection`) and the server ignores a
  corpse asking to die again.
- What lands: the dying pose (held on its final frame), the "You have died" window, the chat
  overlay's muted `DEAD` chip with Enter refused, and `client_session::dead` server-side. Get back up
  with the window's **Revive** button, exactly as after a real death.
- It is batchable, so `kill -> wait -> screenshot` is one `hb_batch` call.

## 3b. The journal (`hb_journal_drain`, `hb_subscribe`, `hb_stream`, `hb_journal_config`)

The event ring. The design record is `.claude/design/plans/completed/agent_bridge_streaming.md`; what follows is only
what has actually bitten someone. All of it was measured 2026-09-03.

- **Reading is live-first and consumes nothing** (since 2026-09-28; user design: "we want to always
  see the newest event, specifying a time frame would scope us to the history, removing the
  specified timeframe would return us back to the live"). `hb_journal_drain` with no window returns
  the NEWEST events, newest at the top, headed `live (newest first), now t=...`; `from_ms`/`to_ms` or
  `after_seq`/`before_seq` scope it to history; omit them to return to live. Nothing is consumed, so
  filtered reads, reads after `hb_wait_for` and reads inside `hb_batch` can no longer skip anything.
  That removed five pitfalls this section used to carry, one of which produced a false "input lands
  2-7 minutes late" on 2026-09-28 (the real click-to-`packet_out` time was 0.01-0.28 s).
- **To judge an action:** note the header's `newest_seq`, act, then read `after_seq` = that seq
  (measured: a ground click's `move_request` 31 ms after the noted `now_ms`), or
  `hb_wait_for {channel:"net.packet", type:"packet_out", match:{message:"<name>"}}`.
- **Latency (2026-09-29, client network thread):** `hb_get_state` carries `server_ping_ms` in-world (the wire
  round trip, stamped on the network thread), and each probe journals `net.packet` / `latency_probe` with
  `round_trip_us`, `queue_to_write_us` and `read_to_drain_us` (the frame wait the ping no longer includes).
  Only the world socket is journalled; login/char-select traffic is not.
- **Hunting one packet:** read `channels:["net.packet"]` over the window (`from_ms`/`to_ms`) and filter
  on the nested `message` yourself - `types` matches `packet_in`/`packet_out`, never a message name.
  World heartbeats (`server_time_*`, `world_clock`) arrive about once a second, so page older with
  `before_seq` rather than raising `max` past the output cap.
- **The streaming pump** (`hb_stream` / `hb_subscribe`) still drains with its own private cursor; it
  starts only once a host subscribes, and manual reads no longer touch it.

- **Sound journal events** (`audio.sound`): `sound_play` (`id`, `source`, `looping`, `positional`,
  `pitch`), `sound_refused` (with a reason), `sound_stop` (`source`, and `reason: restarted` when the cap
  restarted an older copy), `impact_folded` (`id`, `cast` - a simultaneous identical impact that played
  once) and `field_loop`. They prove a voice STARTED, never how it sounds.
- **Movement journal events** are on `state.player`, NOT `state.entity`: `player_moved` with `from_x`,
  `from_y`, `to_x`, `to_y`, `direction`, `running` and `predicted` (true for a step the client took).
  A server reject records the same type with `predicted: false`, `reason: "move_reject"`,
  `reject_reason` and `repathed` (`in_game_screen.cpp`). So wait for arrival on a tile with
  `{"channel": "state.player", "type": "player_moved", "match": {"to_x": 131, "to_y": 39}}` - a
  `state.entity` condition with `tile_x` / `tile_y` never fires (measured 2026-09-15).
- **A widget value is not proof of what is DRAWN.** `hb_widgets` and the journal report what the client
  BELIEVES - a row's computed state, a window's id and rect - not the pixels. A run on 2026-09-15 called
  the magic shop's rows verified off `spell_book.study_*` values while the rows on screen drew no price,
  no requirement and no "Known" at all, and called the layout verified while the title plaque clipped the
  teacher's name. Anything about what a player SEES - a column's presence, a colour, text that fits its
  chrome - is settled by reading a screenshot (restore the window first), never by a widget value alone.
- **Ground notices are not journalled.** `in_game_screen::show_notice_text` - the line over the world
  that says "You have learned X." or why a learn was refused - records no event on any channel, and it
  is not a `chat.message`. Prove the outcome from the packet instead (`net.packet` `spell_learned` and
  its `result`) plus the server log's `shop audit` line; only a screenshot shows the text itself
  (measured 2026-09-15).
- **A large `max` blows the tool's output cap.** `max:2000` in a busy scene returned 155,616
  characters and hard-failed on the token limit, spilling to a file that then needs `grep`. A slime
  swarm generates 15-20 events/sec. Repeated identical events now collapse into one row carrying
  `count` / `seq_last` / `t_ms_last` (a single event still serializes exactly as before), which is
  what makes the 1000-event default affordable.
- **`drain` filters on TWO axes** (since 2026-09-06): `channels` by dotted-segment prefix, plus
  `types` / `exclude_types` by EXACT event-type match, with `types` applied first. It has no regex
  filter - unlike `hb_subscribe`, which takes
  `filter`/`exclude`. Narrowing to a couple of packet types means pulling a whole channel and
  filtering client-side. **`types` matches the event's `type`, never a wire message name:** a
  `net.packet` event's type is `packet_in` / `packet_out` and the message (`map_weather`,
  `world_enter_response`, ...) is its nested `message` field, so `types: ["map_weather"]` returns 0 events
  with no error (measured 2026-09-15). Drain `net.packet` and filter on `message` yourself.
- **`hb_journal_config` with no arguments is a READ-BACK** of the resolved concrete channel map -
  the way to list the channels from the bridge. It used to error ("needs 'channels' and/or
  'capacity'"), which is why this entry used to send you to `src/client/agent_journal.h` instead;
  the guard was in the MCP server, not the client, and was removed 2026-09-05.
- **`hb_wait_for`'s EVENT condition is `{channel, type?, match?}`** - and always was. This entry
  previously said the shape was unknown and that `channel` had been rejected; that was wrong, and it
  sent a session polling `hb_journal_drain` for no reason. The tool's own DESCRIPTION was the fault:
  it said `{class, type, match?}`, and `class` is a key the client has never parsed
  (`agent_bridge.cpp:942` reads `channel`, then an optional string `type`, then an optional object
  `match`). Corrected in the schema 2026-09-05. `match` must be an OBJECT - `{"id": "x"}`, never
  `"x"` - and every key in it has to agree for the condition to fire. A channel with no `type`
  matches any type on that channel:
  ```json
  {"channel": "client.errors"}
  {"channel": "client.warnings", "type": "sound_refused", "match": {"id": "char_footstep_run"}}
  {"state": "screen", "equals": "in_game_screen"}
  ```

## 4. Coordinates (READ THIS)

Three spaces:
- **window / output pixels** - what a screenshot shows (1920x1080 by default here).
- **logical UI** - 480 tall; **640** wide for menus, **`ui_width` (~853 at 16:9)** in-world (it widens
  to fill the window). Every `event.x/y` the game handles is in this space.
- **world tile** - the map grid, e.g. `(141,35)`.

The mouse tools take `space`:
- **`space:"window"`** = the x,y are output pixels read off a screenshot; the bridge runs them through
  the renderer's `window_to_logical` (identical to real input). **Use this in-world** - you click what
  you see, and the logical width is not 640 there.
- **default (logical)** = pass logical coords directly. Fine for menus (their logical space is a clean
  640x480 - the known coordinates in section 6 are logical).

Under `space:"window"` the coords are the pixel you measured off a **screenshot**, which is captured at
the render OUTPUT resolution. The bridge maps them with `output_to_logical` (output size + logical
presentation rect), so it is correct even under **high-DPI**: the window is created HIGH_PIXEL_DENSITY,
so on a scaled display the screenshot is LARGER than the window's point size - always measure and click
in screenshot pixels and it just works. (Real human mouse input uses a separate window-point path.)
Since 2026-10-05 (HB-0352) `hb_screenshot` captures the WHOLE output on every screen, menus included; before, a
pillarboxed menu captured only its 4:3 view, so window-corner UI (the version stamp) never appeared.

**`hb_probe {x,y,space}` verifies + aims.** It returns the resolved `logical` coord, the `output_size`
vs `window_size` (the DPI factor - equal on a 1:1 display, output larger when scaled), `ui_width`, and
in-world the `world_tile`, the picked `entity_id` (always) with `creature_id` alongside it ONLY when
the pick is not a player, the `player_tile`, `combat_stance`, and whether
the point hits the HUD / stance button. Probe before clicking to confirm you are aimed at the right
tile/creature (or the right button). Screen centre always maps to the player's own tile.

**Camera is player-locked:** a fixed screen pixel maps to a DIFFERENT tile once the player moves. Do
NOT reuse a screen coordinate across moves - re-`hb_probe` or re-screenshot each time. (Spamming a
fixed pixel chases a scrolling target and walks past things.)

**The tile pitch is not 32 logical px square:** measured 34 x 25.5 at `ui_width` 853 (2026-09-30). Aim
with `hb_driver`'s `world.aim_tile`, which probes.

## 5. End-to-end: log in -> world -> combat

The verified sequence (menu-screen coords are logical; in-world uses `space:"window"`).

> **Wire argument names differ from the MCP tool names.** Driving the socket directly (section 8), the
> arguments are what `agent_bridge.cpp` parses, NOT what the tool schemas show: `set_text`/`text` take
> **`value`** (not `text`), `key` takes **`name`** (not `key`), and `screenshot` takes an absolute
> **`path`** (the MCP layer is what maps a friendly name to a path and creates the directory - the
> client will not). `set_text` also accepts `clear`, the backspace count. There is no `wait` command at
> the wire level at all; `hb_wait` is a sleep in the MCP server.

1. **Login** (`--start-screen login`): the account field is prefilled with a remembered username, so
   use `hb_set_text` to replace it. Click account field (320,234) -> `hb_set_text "<acct>"`; click
   password (320,276) -> `hb_set_text "<pass>"`; `hb_key enter` (submits). Wait ~3 s; `hb_get_state`
   should read `character_select_screen`. A bad credential shows "account name or password is
   incorrect" - a real server round-trip.
2. **(If no account)** create one via `--start-screen account`: fields at x-centre 460, y 156/204/252/290
   (account / password / confirm / email); password must equal confirm; **Create** at (374,382). Then
   log in with those creds.
3. **Character create**: on char-select click **New Character** (196,447) -> `character_create_screen`.
   Click the name field (245,117), `hb_text "<name>"` (3-10 letters/numbers). You MUST spend all stat
   points - click an **archetype preset** (bottom band) to auto-fill them. The pixel positions drift
   (2026-09-29: `char_create.preset4` was at (168,430), not the old ~(85,417)), so find the preset by
   its `hb_widgets` id and `hb_click_widget` it - the wrong preset yields a silently wrong-statted
   character (the
   hint turns green "Everything is set"). Click **Create** (434,438). A "character created" dialog
   appears - `hb_click_widget overlay.ok` to return to char-select (HB-0316 gave every overlay a button).
4. **Enter world**: click the character slot (slot 0 = 136,142) then **Start** (72,447). Wait ~5 s for
   the login->world handoff + map load; `hb_get_state` -> `in_game_screen`. Back to char-select from the
   world: `hb_click_widget hud.settings`, then `settings.switch_character` (Escape does nothing in-world).
5. **Move**: left-click ground with `space:"window"`. Read position from the HUD ("Traveler Zone (x,y)")
   or `hb_probe` `player_tile`. The camera scrolls; the player stays centred.
6. **Combat**: press **Tab** to enter combat stance (the HUD stance button turns RED). Probe to find the
   creature's on-screen hit-point (`creature_id` + `attackable:true`), then left-click it - the player
   auto-paths into reach and swings, and green damage numbers pop over the target.

## 6. Widgets by name, and the old coordinates as a fallback

**Ask the client what is on screen instead of remembering pixels.** `hb_widgets` reports every
interactive control of the active screen and any open dialog - a stable id, the visible label,
LOGICAL bounds, enabled, and a value where it has one - front to back in hit-test order.
`hb_click_widget {id}` resolves that id and clicks its centre IN THE SAME FRAME, so the coordinate
cannot be stale. Both are batchable, so "enumerate, then click Start" is one call.

```
hb_widgets ->
  ui 640x480 - 5 widget(s), front to back (a click resolves the first match)
    screen:login
      login.account   text_field  (231,225 177x18)  "Account"   = botprobe
      login.password  text_field  (231,267 177x18)  "Password"  = ********
      login.remember  checkbox    (231,293 18x17)   "Remember username"  = off
      login.login     button      (238,334 73x19)   "Login"
      login.return    button      (327,334 73x19)   "Return"
```

Notes that save a session:

- **A masked field reports asterisks of the right length**, never the plaintext - enough to prove a
  `set_text` landed, without a live password in a tool result.
- **A disabled widget is REPORTED, and `hb_click_widget` REFUSES it** (`widget is disabled: <id>`).
  "The button is there and dead" and "the button is missing" are different findings. An unknown id
  errors too - a click that silently does nothing is the failure this removes.
- **`char_create.preset0..N` carry the archetype NAME**, which kills the old "(205,438) is
  BATTLEMAGE" trap - the measured order is Archer / Battlemage / Mage / Support / Warrior, and it
  comes from server data, so read it rather than assume it.
- `char_create.create` reports `enabled:false` while the name is empty or stat points remain, which
  is exactly the state that used to produce a silently-ignored click.
- **Item grids are NOT enumerated** (`inventory`, `character_sheet`): their cells are
  addressed by item GUID, not a stable id. Nor are `big_map` / `minimap` (no discrete controls).
  Those still need coordinates.
- Widgets cover UI only. In-world targeting is `space:"window"` + `hb_probe`; a creature is not a
  widget.

### The old coordinates (LOGICAL 640x480) - fallback only

Kept because `hb_widgets` needs a running client and these do not, and because they cross-check a
widget report. Verified 2026-09-05 to agree with it: `login.account` centre resolves to (319,234)
and `char_select.slot0` to (136,142), matching the figures below exactly.

- **login_screen**: account field ~(320,234), password ~(320,276), Login button ~(274,343) or `Enter`;
  Return ~(377,343) or `Escape`.
- **character_select_screen**: character slot 0 ~(136,142) (grid is 3 cols x 2 rows); nav buttons row at
  y=447: Start 72, New Character 196, Delete 320, Change Password 444, Log Out 568.
- **character_create_screen**: name field ~(245,117); archetype presets in the form-panel bottom band
  (order comes from server data - VERIFY visually, do not assume); Create ~(434,438), Cancel ~(524,438).
- **account_create_screen**: fields x-centre 460, tops y 146/194/242/290 (account/password/confirm/email);
  Create ~(374,382), Clear ~(460,382), Cancel ~(546,382).

In-world, do NOT use hardcoded logical coords - use `space:"window"` + `hb_probe`.

## 7. Gotchas (the expensive discoveries)

- **Peace vs combat stance.** Peace stance plays a BOW motion and deals ZERO damage; only combat stance
  lands hits. Toggle with **Tab** (or the HUD stance button). Confirm via `hb_probe` `combat_stance`.
- **Camera-locked coordinates.** See section 4 - re-probe between moves; do not reuse a screen pixel.
- **Town vs monster maps.** The starting spawn (map 1, "Traveler Zone") is a safe town with NPCs and a
  practice `dummy` at tile **(141,35)** (attackable, great for combat tests). Real monsters
  (slime/orc/skeleton/...) spawn on OTHER maps (see `hb_world.creature_spawns`).
- **Prefilled login field** -> `hb_set_text` (not `hb_text`, which appends and a full field ignores).
- **`hb_get_state` is shallow** (screen id, cursor, mouse). For world position / creatures / tiles use
  `hb_probe`. Note `hb_probe` only returns anything IN THE WORLD - the in-game screen is the only one
  that implements it, so probing a menu returns `{}`. Its fields are nested under `detail`, and are
  conditional: `on_stance_button` appears only when `on_hud`, `world_tile`/`entity_id` only when not,
  and `creature_id` only when the pick is a creature rather than a player.
- **`safe_attack` in a probe is the ARMED value**, not the sticky toggle (corrected 2026-09-06 - it
  used to report the latch alone, so a held-Ctrl modifier read wrong while blows were landing and
  contradicted `attackable` in the same reply). The probe also breaks out `safe_attack_toggle` and
  `ctrl_down`, so "why is it armed" needs no second call.
  **RENAMED AND INVERTED 2026-09-07** (`spells.md` 4.58): the keys were `force_attack` /
  `force_attack_toggle`, and the sense has flipped. **`safe_attack` true means allies and the caster
  are PROTECTED** - the safe default - where `force_attack` true meant forcing THROUGH the protection.
  **SPLIT 2026-09-07, later the same day**: Ctrl is a MELEE-only override, so there are now two armed
  values and the probe reports both. `safe_attack` is the MELEE value, `m_safe_attack && !ctrl_down`;
  `safe_attack_spell` is the CAST value, the latch alone. Held Ctrl makes them diverge, which is the
  point - `attackable` follows the melee one and reads TRUE when it is false.
- **Held modifiers go through `hb_modifiers`** - and ONLY through it. `screen_context::shift_down` /
  `ctrl_down` / `alt_down` are refreshed every frame from `SDL_GetModState()`
  (`src/client/window.cpp:203-211`), so a bridge event's `shift`/`ctrl` flags decorate that one event
  and are erased everywhere else; there is no `key_up` in the client's vocabulary either. The latch
  is ORed over the hardware state in `set_input_modifiers`, which is what makes Alt criticals, Shift
  run/dash and held-Ctrl force attack reachable at all. Built 2026-09-05 - this entry previously said
  no held modifier could be injected, which was true until then.
  - Only the keys you name change, so `{"alt":true}` does not release a held shift; `false` RELEASES
    the latch rather than forcing the key off, so a person typing at the real keyboard still works.
  - **Release what you latch, in the same batch.** A forgotten alt makes every later attack critical
    and the next test inherits a client that is lying to it. Bare `hb_modifiers` reads the latch back,
    and `hb_get_state` carries it as `latch_shift` / `latch_ctrl` / `latch_alt` - FLAT keys, so
    the condition `{"state":"latch_alt","equals":true}` resolves (a nested object would not). Every
    `hb_wait_for` takes `{"conditions": [ ...conditions ], "timeout_ms": N}`; a bare condition is refused.
  - A key chord still works and is still preferable where it fits: `hb_key {name:"a", ctrl:true}` is
    delivered, which is why force attack is a latched Ctrl+A.
- **A spell cast is TWO clicks, and the wind-up sits between them.** Rewritten 2026-09-06; every
  earlier version of this entry is wrong, including the "arm, then wait for the wind-up, then click"
  advice, which is now backwards.
  1. **Click the spell row.** That alone sends `spell_arm_request` - no local pose, circle or voice.
     The server answers `spell_cast_begin` ~30 ms later carrying the authoritative `cast_ms`, and the
     wind-up starts. `spell_charge_seconds` is no longer the source of truth for its length.
  2. **Click the target.** The aim is EXPECTED during the wind-up and is no longer swallowed; a
     release landing mid-wind-up does not fire early, the server waits its own `cast_ms` out and then
     sends `spell_cast_resolved`. That resolve is what consumes the arm.
  A measured clean run, aiming out of range first (client-uptime ms):
  ```
  370242  packet_out spell_arm_request      <- the SPELL ROW click, no world click
  370288  packet_in  spell_cast_begin cast_ms=1280
  370591  packet_out spell_release_request  <- aim 303 ms INTO the wind-up, not swallowed
  370622  packet_in  action_notice          <- "That is out of range." - STILL ARMED
  370975  packet_out spell_release_request  <- second aim, no second arm
  371571  packet_in  spell_cast_resolved    <- exactly cast_ms after begin; one arm, one mana
  ```
  **A refused aim leaves the spell armed**, so `out_of_range` / `no_valid_target` / `magic_forbidden`
  cost you a click, not the cast. `cast_interrupted` / `cast_failed` disarm.
- **`cast_click_ignored` now has a THREE-value `reason`**, not two: `"charging"` (a local dev-page
  cast still predicting its own wind-up), `"cancel_too_early"` (a right click after the aim is on the
  wire - that cast is committed), and `"aim_sent"` (a further world click while a release is already
  in flight; the server drops a second release as an anti-cheat signal, so the client will not send
  one). Same channel, same type, same fields.
- **The wind-up no longer has to live inside one `hb_batch`.** It did when the aim click was
  swallowed during it; now the aim is expected during the wind-up, so a model round trip between the
  row click and the target click is harmless. What still must be batched is anything measuring the
  wind-up's own timing.
- **Passwords are hashed** in `hb_player` - you cannot recover an existing account's password. Make a
  fresh account via the New Account page when you need known credentials.
- **A drag is `hb_mouse_down` -> `hb_mouse_move` -> `hb_mouse_up`, in ONE `hb_batch`.** `click` still
  injects move + button-down + button-up atomically, so it can never express a drag; the two halves
  are their own commands (`mouse_down` / `mouse_up` on the wire, same `x,y,space,right,shift,ctrl`).
  Batch the whole gesture: between two tool calls the client sits holding the button, and a release
  that never arrives leaves the next test driving a client mid-drag. Nothing tracks the button on the
  bridge side - the screens hold that state, exactly as they do for a real mouse - so an unmatched
  `mouse_down` is YOUR unmatched press to release. This is what makes the drag-only surfaces
  reachable: the chat resize grip (drag the corner, watch the clamps), and the BAG window's item
  tooltip, which `inventory_dialog.cpp::render_cursor_overlay` draws only while `m_drag_guid != 0`
  (plain hover just lights a highlight). Example, dragging the chat grip 60 logical px right and down:
  ```json
  [{"tool":"hb_mouse_down","arguments":{"x":381,"y":110}},
   {"tool":"hb_mouse_move","arguments":{"x":411,"y":140}},
   {"tool":"hb_mouse_move","arguments":{"x":441,"y":170}},
   {"tool":"hb_mouse_up","arguments":{"x":441,"y":170}}]
  ```
  Move in SEVERAL steps, not one: a grip that tracks the pointer per motion event gets one sample from
  a single jump, and a drag that must cross a threshold may never register it.
- **Screenshots are ~3.7 MB** full-window PNGs, so five of them exhaust a quarter of the budget.
  **The 20 MB cap on `build/screenshots` is HARD and has no shot-heavy exemption** - a binding user
  rule, restated 2026-09-03 in `CLAUDE.md`. This line previously claimed the rule was suspended during
  a shot-heavy session; it was stale and wrong. Crop to the region you are asserting on rather than
  keeping full frames, and prune as you go rather than at the end - passes have peaked at 190 MB and
  300 MB by deferring it.
- **A `hb_wait_for` placed AFTER its own trigger in one `hb_batch` can miss the event.** Measured
  2026-09-05: an `hb_click` step that fired a cast, followed immediately by
  `hb_wait_for {channel: "visual.effect", type: "spell_start"}`, reported TIMED OUT - while the
  reply's own `since` trail contained that exact `spell_start`. This is the documented contract (a
  wait matches from `next_seq()` at REGISTRATION, so anything that already happened is behind it),
  but it reads as a broken tool and has now cost one session. Put the wait BEFORE the action, or
  read the returned trail instead of trusting the verdict.
- **HUD clicks are consumed** before world commands; a click just outside a button falls through to the
  world (probe reports `on_hud` / `on_stance_button` so you can tell). **The hit region is far wider
  than the visible panel** - measured 2026-09-06 at `ui_width` 853, window (672,900) and (300,990)
  both probe `on_hud:true` and silently swallow a world click, while (200,1000) - lower AND further
  left - does not. The chat overlay counts as HUD. Practically: **probe before every world click
  below roughly y=780 output px**, or a move batch does nothing and says nothing.
- **Two back-to-back `hb_click` steps in ONE `hb_batch` register as a double-click.** There is no
  double-click action and none is needed - that is how a potion gets used. Undocumented until
  2026-09-06; it works, and it is the only way to express one.
- **`hb_widgets` can report STALE BOUNDS for a dialog that re-centres.** Measured 2026-09-06: the
  Spell Book was reported at logical (315,91) while it was actually drawn at ~(707,131). The hit area
  follows the DRAWING, not the report, so `hb_click_widget` on a row silently no-ops - it returns
  `ok`, nothing happens, and a `hb_wait_for` on the effect it should have produced then times out and
  reads as "the arm never landed". It cost a large share of one agent's verification budget. If a
  widget click does nothing, screenshot and compare the drawn position against the reported one
  before believing the report.
- **`hb_batch` has a 180 s sequence budget.** A batch of 20 x `hb_wait 10000` aborted at step 18 with
  `sequence exceeded its 180s budget`, leaving the client partway through the sequence. Batching long
  waits to sit out a regen window does not work; break it into several batches.
- **A world click that resolves to NOTHING is silent.** `hb_click` reports `ok` whether it attacked,
  walked, started a pickup or did nothing. Worst case, measured 2026-09-06: a click directly on the
  player's own sprite starts a pickup and returns before entity targeting, and the sprite covers the
  tile NORTH of the foot tile - so **a target standing directly north is unattackable by click**
  while `hb_probe` at that same pixel reports `attackable: true`. Attack from a diagonal or from the
  north instead. Twenty clicks produced zero `attack_event`s before this was spotted.
- **The practice dummy is a RANGED spawn, not a fixed tile.** This playbook, `CLAUDE.md` and
  `.claude/agents/test.md` all say (141,35); the live instance was at (141,35) and its successors
  respawned at (141,35) then (136,38). Read it as "near (141,35)" and re-probe each time.
- **An aim click that lands on an open dialog leaves NO trace.** The dialog consumes it before the cast
  code sees it, so there is no `packet_out` and not even the `client.warnings` / `cast_click_ignored` a
  genuinely ignored world click records. Measured 2026-09-15: a self-cast aimed at screen centre (427,240)
  fell inside the still-open spell book (~(315,76)-(537,394)) and produced zero journal events. Close any
  dialog covering the tile you aim at before the click.
- **Turning in place (`facing_change_request`) is a right-button HOLD, not a click.** `hb_mouse_down`
  with `right:true` on a tile other than your own, wait at least 0.1 s (`facing_throttle_seconds` in
  `in_game_screen.cpp`, which fires `face_cursor`), then `hb_mouse_up`. The journal shows
  `state.player/facing_requested`. Measured 2026-09-28. A click target north of the player is also
  swallowed by `self_hides_pick` at 2 tiles, not just 1.
- **Picking up is a click on your OWN sprite, standing still ON the item's tile.** For example,
  `hb_click {960,500, space:"window"}` at 1920x1080. `begin_pickup` silently does nothing while you
  are moving or busy (`in_game_screen.cpp:7892-7896`), or when your tile holds no item (`:7919`).
  Walk onto the tile, wait for `move_confirm`, then click. Measured 2026-09-28: `pickup_request`
  17 ms after the click.

## 8. Test fixtures + direct-wire check

- **Test logins come from the PM's pool** (HB-0205, 2026-09-30). `hb_player` was built empty on 2026-09-29, so
  the old accounts (`wave2test`, `syncacc01`..`08`, `botprobe`) are gone; `pool01`..`pool10` (characters
  `Pool01`..`Pool10`) replace them. **Request one from the PM** (SendMessage to `main`): it checks one out,
  which resets that character to the standard kit, and replies with the names; read the password through
  `test_accounts.py password` (`.claude/agents/test.md`, Fixtures). Make your own account through the client's
  **New Account page** (or over the wire: `account_create_request` / `character_create_request`) only when the
  PM says the pool is exhausted, and say so in your report. Passwords are hashed, so an existing account's
  cannot be recovered. Never touch `ShadowEvil` if it exists - it is the user's.
- **The kit fixture is parameterized, and the pool runs it for you** (HB-0190, 2026-09-30). Nothing in
  `stage/server/db/dev/player_test_kit_fixture.sql` names an account: it takes `@kit_account` and
  `@kit_character`, set in the same session, and refuses with
  `kit_account_and_character_not_set_nothing_was_changed` or `kit_character_missing_nothing_was_changed`.
  The PM's `checkout` / `kit` runs exactly this (never a substituted copy), with the character out of the world:
  `. src/tools/scripts/db_schemas.ps1; Invoke-HbMysql -AllowWrite -Schema hb_player -Query "SET @kit_account = '<account>', @kit_character = '<Character>'" -InputFile stage\server\db\dev\player_test_kit_fixture.sql`.
  You only read the result (SELECT). The other hand-run fixtures in `stage/server/db/dev/`
  (`player_chat_faction_fixture.sql`, `player_multi_client_sync_fixture.sql`, `..._gear_fixture.sql`) are MySQL
  since P6, run with `Invoke-HbMysql -AllowWrite -Schema hb_player -InputFile <file>`; the sync one still copies a
  password from a `wave2test` account and refuses by name without it. A new character has no faction (faction
  selection is unbuilt and `characters.faction` has no writer), so a faction test uses the faction fixture.
- **Shops are a walk away.** Every interactable NPC (`tom`, `gandalf`, `shopkeeper_weapon`, `marta`)
  lives on an interior; the town map's spawns are all `interactable=0`. Route from the spawn:
  `default` -> `arefarm` via tiles (80-82,75-76), then `arefarm` -> `bsmith_1f` via (73-75,86-87)
  (`hb_world.map_teleports`, which references maps by id - see the Server DBs bullet).
- **Faction tests:** faction was a hand-placed fixture (`player_chat_faction_fixture.sql`: two Elvine and
  one Aresden character on one account, two of a side on purpose - a lone member only ever sees its own
  echo). It is MySQL since P6 and runs like the others.
- **Attack target:** the `training_dummy` near the town spawn - measured at (141,35) on 2026-09-03 and
  near (138,37) on 2026-09-28. It is the wooden post, not the pale figure beside it (that is you).
- **A first-character-sensitive behaviour needs that character in its OWN `hb_text` call.** A
  multi-character `hb_text` arrives as ONE text-input event, so per-keystroke logic never runs on the
  head of the string: `hb_text "!hello"` leaves a literal bang in the chat field on the SAY channel,
  while `hb_text "!"` then `hb_text "hello"` consumes it and flips to FACTION. This has produced a
  false "invoker consumption is broken" finding twice now. The same trap applies to anything keyed on
  position zero, and to paste.
- **There is no way to inject a raw WIRE packet into a connected GUI client.** The bridge injects
  synthetic input only, so a server message the client cannot be provoked into causing - a
  `chat_rejected` whose reason the client gates locally - can be seen on a raw socket but never seen
  RENDERING. A standalone game-wire client is the workaround:
  `working/.claude-working/raw_wire_client.py` is one, built by reverse-engineering the login ->
  enter_game -> world_enter handshake and the `fixed_string` vs length-prefixed `string` framing out
  of `protocol.cpp`.
- **Character-select slot order is NOT the order anyone lists the characters in.** Read it from
  `character_select_screen.cpp::entry_rect()` - slot0 (136,142), slot1 (319,142), slot2 (502,142),
  slot3 (136,222) - and confirm the name on screen before entering: on the old four-character
  account the third and fourth were the other way round from every prose list, and a wrong pick
  silently changes the faction, which invalidates a whole routing test.
- **An extra client is addressed through the MCP tools now, not a hand-rolled socket.** Launch it on
  its own `--agent-bridge-port`, `hb_clients {action:'discover'}`, then pass `client:'c2'` (section
  2a). The MCP server holds one long-lived connection per client. This supersedes the old advice to
  drive extras from a private script - which stood only because the tooling could address one client;
  the underlying point still holds, that a `python -c` per command costs real seconds and once ate
  into a say bubble's 6-second life, producing false "the bubble is already gone" readings.
- **Multi-instance testing: never share a screenshot between clients.** Two clients launched with
  identical arguments came up at DIFFERENT window sizes (1440x1080 and 1920x1080; cause unidentified,
  possibly `bin/client/client.json` being absent). A `space:"window"` pixel measured off one client's
  screenshot therefore aims at the wrong logical point in another, silently - it does not error, it
  just clicks the wrong thing. That is what produced a wrong character selection and, from there,
  bug 0004. Take a screenshot PER CLIENT (with several registered, `hb_screenshot` puts the handle in
  the filename - `trio_c2.png` - so a capture can always be attributed), or use bare LOGICAL
  coordinates for menu screens: `character_select_screen.cpp::entry_rect()` gives the slot centres as
  slot0 (136,142), slot1 (319,142), slot2 (502,142), slot3 (136,222). The same trap makes
  `hb_parallel`'s `clients` + shared `steps` shorthand wrong for anything with a coordinate in it -
  use the `groups` form and give each client its own measured point.
- **Server DBs:** MySQL schemas `hb_world`, `hb_player`, `hb_gamedata` (2026-09-29; the old SQLite
  files are archived under `working/reference/historical/databases/`). Read them with `Invoke-HbMysql` from
  `src/tools/scripts/db_schemas.ps1`, SELECT only - `environment.md` sect. 5. There is no WAL trap any
  more. Every map and spell reference is an INTEGER id (`gamedata` `spawned_creatures` stores no map;
  `map_teleports` uses `source_map_id` / `dest_map_id`), so `where map = 'default'` finds no such column -
  join `hb_world.maps` for the name.

Drive the bridge directly (no MCP host), e.g. to smoke-test after a change. **Each client accepts ONE
connection at a time** - if the `helbreath-client` MCP server has that client registered it holds that
client's socket for its whole process lifetime, so this snippet will just wait. Use one or the other
for a given client (a client the MCP server has never touched is free; a scan is what makes it touch
one). Remember the wire argument names (`value`, `name`, `path`) differ from the tool schemas - see
section 5.
```python
import json, socket
s = socket.create_connection(("127.0.0.1", 8791), timeout=5); buf = b""
def call(cmd, args=None, _id=[0]):
    global buf; _id[0] += 1
    s.sendall((json.dumps({"id": _id[0], "cmd": cmd, "args": args or {}}) + "\n").encode())
    while b"\n" not in buf: buf += s.recv(65536)
    line, _, buf = buf.partition(b"\n"); return json.loads(line)
print(call("ping"))
print(call("get_state"))
print(call("probe_point", {"x": 960, "y": 540, "space": "window"}))
```
Client-side command names map to the tools (`probe_point` = `hb_probe`, `set_text` = `hb_set_text`,
`kill_player` = `hb_kill_player` (no arguments; replies `{"sent": true}`),
`mouse_move`/`click`/`wheel`/`key`/`text`/`screenshot`/`get_state`/`ping`).
