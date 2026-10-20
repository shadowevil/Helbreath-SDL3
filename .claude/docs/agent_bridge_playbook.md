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
2b. **Reusable flows** - `hb_flow`, the one-connection rule, the pool accounts.
3. **The tools (36)** - one line each, then the testing kill (3a), the journal (3b) and finding / reaching things / casting (3c).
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
   Start-Process -FilePath '.\client_d.exe' -ArgumentList '--start-screen','login' `
     -WorkingDirectory (Resolve-Path '.\bin\client') -PassThru
   ```
   **Do not set `SDL_VIDEODRIVER=offscreen`.** The renderer asks for SDL's `gpu` backend on `vulkan`
   (`sdl_renderer.h:191-192`, `sdl_renderer.cpp:88-92`) and the offscreen video driver offers only the SOFTWARE renderer
   (`sdl_renderer.cpp:187-188`), so renderer creation falls back (`sdl_renderer.cpp:125-134`) and every
   shader path switches itself off (`... exposes no GPU device`, `sdl_renderer.cpp:1131`). It does
   not crash - **that is the trap**: the client starts, the bridge answers, screenshots come back, all
   off a backend no player runs. Minimize the window once it is up, or park it behind another; nothing hides it. Do not rely on
   `-WindowStyle Minimized`: a window that starts minimized is forced back to shown before the renderer
   exists (a 0x0 start used to crash the NVIDIA driver), so minimize it as a separate step after launch.
   **Restore it before any screenshot you mean to look at, and before any click or probe you mean to
   trust:** a minimized client skips render and present (`.claude/docs/environment.md` sect. 3.1), so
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
   **The loading screen IS reachable** (HB-0361 - the ticket's premise, "the bridge starts only after
   `assets_ready`", was wrong). The bridge starts right after `game.initialize()`, before any loading stage, so
   `--start-screen loading` has a live bridge for the whole ~3 s load (measured: `loading_screen` at t~0.5 s,
   `main_menu` at t~3.5 s). Any OTHER start screen runs the stages inside `initialize()`, before the bridge is up.
   The loading screen has no widgets (`hb_widgets` reports nothing); read it with a screenshot.
   The bridge is compiled ONLY into DEBUG builds, so the DEBUG client must be what's deployed.
   **Fallback when `bin/client/client_d.exe` is missing** (only `client.exe`, the Release build, is
   there; it has no bridge and answers `--agent-bridge-port` with `unknown argument`). Run the Debug exe
   where it was built and point it at the deployed assets, keeping the working directory at `bin/client`:
   ```powershell
   $root = Resolve-Path '.\bin\client'
   Start-Process -FilePath (Resolve-Path '.\build\bin\x64\debug\client_d.exe') `
     -ArgumentList '--asset-root',"$root",'--start-screen','login' `
     -WorkingDirectory $root -PassThru
   ```
   This leaves the deployed `bin/client` exes alone. The same launch works per port in sect. 2a.
3. **Rebuilding while a client runs fails** the deploy copy (the exe is locked). Stop the client first.
   Also: BOTH Debug and Release deploy to `bin/client` (last build wins), and Release has NO bridge - so
   if you build Release, build Debug again afterward or `bin/client` will hold a bridgeless exe (or use the
   fallback above).
4. Login / gameplay needs the **dev servers up** (`src/tools/scripts/dev_servers.ps1`), and those need
   **MySQL** running (2026-09-29, MySQL switch: the supervisor refuses to start without it and without the
   three MySQL DLLs in `bin/server` - `environment.md` sect. 3.2). It is a blocking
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
(`application.cpp:93`) and listens on whatever it is given. All the addressing lives in
`agent_mcp.py`.

1. **Launch one client per port**, each from `bin/client`:
   ```powershell
   $root = Resolve-Path '.\bin\client'
   foreach ($port in 8791..8796) {
     Start-Process -FilePath "$root\client_d.exe" `
       -ArgumentList '--start-screen','login','--agent-bridge-port',"$port" `
       -WorkingDirectory $root -PassThru
   }
   ```
   **Record the PIDs.** Stopping only your own is a binding rule - a `client_d.exe` or `client.exe` you did not launch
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
5. **Stale handles.** Forgetting or discovering the last client leaves nothing registered. `register` on a port that does not answer names
   who holds it (`netstat` listeners and peers): a stale handle here, or another process already connected,
   since a client takes ONE bridge connection (sect. 2b). **A dead client drops itself** (HB-0625): when a call
   to a client fails, or `hb_clients list` finds it unreachable, and `netstat` shows NOTHING listening on its port
   (the process is gone), the registration is forgotten and the reply says so (`GONE - forgotten`, or "its
   registration was dropped"). A port still listening but not answering (busy, or held by another connection) is
   kept and reported, never dropped. Re-register a client you launch later.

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
- **One connection per client** (user decision, 2026-10-05: this stays - `agent_bridge.h` keeps one `m_client`).
  The CLI and the MCP server therefore cannot share a client: once the MCP has registered a port, the CLI
  fails with `bridge did not answer 'ping' within 5s` (HB-0182, HB-0236). **Once a client is registered, use
  the MCP `hb_flow` tool**; use the CLI only for a client the MCP never touched, or `hb_clients forget` it first.
- **MCP `hb_flow` arguments** are top-level (`identity_file`, `x`, `y`, `direction`), never an `args:{}` wrapper;
  a key the flow does not take is REFUSED with the list it does take. Flow
  names take `_` or `-` (`click_tile` / `click-tile`). It is batchable (`step -> journal -> screenshot` is one
  `hb_batch`). Aiming a click starts from the client's `tile_to_screen` (three calls, exact) and falls back to a
  probe-measured calibration - cached per client connection, `recalibrate:true` re-measures it after a camera
  zoom - for an off-screen tile or a client without the command. A CLI path argument (`--backup-dir`, `--pid-file`, `--proof-file`, `--identity`) may be
  relative: it resolves against the repo root. So may the MCP `identity_file` (HB-0625): relative = from the repo
  root, e.g. `hb_flow {flow:"login", identity_file:"working/.claude-working/<role>/pool02.json"}`.
- **`logout` ends on the main menu by default; `to:"login"`** (CLI `--to login`) goes on to the login screen
  (HB-0625).
- `click_tile` / `step` judge a walk by its progress and report `ended` (`arrived` / `stopped` / `timeout`),
  `moves` and `tiles_short`, so a walk that ends one tile short reads as such; they REFUSE a target a window,
  modal or the minimap covers (the probe's `covered_by`, named in the error) or that has no clickable point
  (HUD, under the player's click-on-self box), instead of returning `no_answer`. **`step` is a real click**, and a
  single step is judged by the walk events like any walk (`judged_by: event`, `walk_end`, a stop's `reason`;
  without them the journal and the probe decide, and 2 s with no progress is a stop with reason `no_progress`).
  Only ONE case falls back to the `walk_to` command on its own: the tile directly north, which lies under the
  click-on-self box (a click there is a pickup). The result then says `via: walk_to`, `click_blocked` and
  `click_blocked_reason: self_box` - a fallen-back step is NOT evidence about a click. A tile covered by a window
  or the HUD, off screen or blocked FAILS with its reason, so a click test is never silently turned into a walk.
  `walk_fallback:true` forces the walk for every such failure, `false` never walks. To go to a tile on purpose use
  `hb_walk_to` (sect. 3c), not `click_tile` chains; there is no `walk_to` flow over MCP any more (the CLI keeps
  `hb_flow.py walk-to`).
- **The logout-save proof works over MCP** (HB-0361). `hb_flow {flow:"logout"|"switch", proof_file:"working/...", name?, save_timeout?}`
  marks the world log, runs the flow, waits for the character's logout save and writes the proof there; it comes back
  as `logout_proof` / `logout_proof_file`. `name` defaults to the character being played. `proof_file` must be a path
  under `working/` (relative = from the repo root) and is checked BEFORE the logout, so a path outside `working/` is
  refused and costs no logout. Only `logout` and `switch` take it.
- `running.launch_client(port)` launches the debug exe from its existing path with stdout and stderr to
  null (otherwise the Bash tool hangs), mutes through `client.json`, and on any exit stops only that PID and
  restores `client.json` and `remembered_account.txt` byte-identical.
- Identities (account + password) live in a JSON file under `working/` and are never printed.
- Enter-world readiness is `screen_changed {to: in_game_screen}` plus `get_state.object_id`, never
  `window_closed entering` (it fires up to 83 ms before the in-game screen is active). The client also journals
  the `ui.screen` markers `screen_active` (the fade-in ended), `first_frame_presented` (first present after a screen
  change) and `world_ready {map, tile_x, tile_y}` (the end of the first drawn world frame, once per world entry);
  `hb_flow time_entry` reports all three as milestones with their spans and uses `world_ready` as its ready marker.
- **Mute.** `hb_flow mute` / `unmute` on a logged-in client uses the bridge's `set_audio` with no logout (the result
  says `via: set_audio`); on the main menu it clicks the Settings tick (`via: settings`); `leave_session:true`
  forces the Settings route by logging out first. The launch mute proof reads the Settings tick on the main menu; on
  a logged-in start screen (`charselect`, `charcreate`) a config mute is proven from `client.json`'s
  `audio.master_muted` and a bridge mute is made with `set_audio`.
- Traps the flows already handle: Enter on character select enters the world, so never press it to dismiss
  a message (an overlay message is dismissed by clicking `overlay.ok`); editing the login account field
  deletes `bin/client/remembered_account.txt`.

**Test accounts (HB-0205).** Do not make an account per run: ask the PM (SendMessage to `main`: purpose, how
long) for one of the pool's `pool01`..`pool10` (one kitted character each, `Pool01`..`Pool10`). The PM
replies with the names; log in with `python src/tools/test_accounts/test_accounts.py password --account
<name> --identity-file <absolute working/... path>` then `hb_flow.py login --identity <that file>` (relative = from the
repo root) or MCP `hb_flow {flow:"login", identity_file:"working/..."}`, or from Python
`test_accounts.identity_for("<name>")` - the password is never printed. Log out and tell the PM when done.
The store `working/test_accounts/accounts.json` is gitignored and the PM's alone. PM side, for reference:
`provision --pm` / `checkout --pm --by "<who: why>"` (kits it; the character must be logged out) /
`release --pm --account <name>` / `kit --pm --account <name>`; `list` shows the leases.

## 3. The tools (36)

`hb_ping`, `hb_get_state {verbose?,raw?}`, `hb_probe {x,y,space?,full?,frame_times?}`, `hb_widgets`,
`hb_screenshot {name?,path?,region?,scale?,format?,quality?,inline?}`, `hb_mouse_move {x,y,space?}`,
`hb_click {x,y,space?,button?,right?,shift?,ctrl?}`, `hb_click_widget {id,button?,right?,shift?,ctrl?}`,
`hb_mouse_down` / `hb_mouse_up` (same arguments as `hb_click`; `button` is `left` (default), `right` or `middle`,
`right:true` still means right, and the two disagreeing is refused - HB-0625, so a middle-hold such as the level-up
window's repeat is testable), `hb_key {name,shift?,ctrl?,repeat?}`, `hb_modifiers {shift?,ctrl?,alt?}`,
`hb_text {value}`, `hb_set_text {value}`, `hb_wheel {x,y,space?,notches}`, `hb_wait {ms}`,
`hb_kill_player`, plus `hb_wait_for`, `hb_batch`, `hb_flow` (sect. 2b), the journal tools (sect. 3b), the world
tools `hb_entities`, `hb_click_entity`, `hb_tile_to_screen`, `hb_walk_to`, `hb_set_time_of_day` and `hb_cast_at` (sect. 3c),
`hb_set_audio` (below), `hb_reload_pivots` (re-reads sprite pivots from the watched `.hba` tree; Debug only),
`hb_path_bench {fixture?,repeats?,raw?}` and `hb_inject {type,...}` (both below). Full schemas in the README.
`hb_wait` is capped at 10 s by design (the sleep runs in the MCP server; use `hb_wait_for` to wait on the
game, or several waits across batches).

**Every one of them takes an optional `client` handle** (section 2a); omit it for the single-client
case. Two tools address clients instead of being addressed at one: **`hb_clients`** (list / discover /
register / forget / default) and **`hb_parallel`** (release several clients from one barrier).

Highlights:
- **`hb_screenshot`** auto-saves to `build/screenshots/` AND returns the image inline. Optional `name` stem,
  or `path` for an exact file (relative = under `build/screenshots`, absolute must be inside the repo).
  `region {x,y,w,h}` (output pixels), `scale` (0.05-1, Lanczos, applied after the crop), `format` png|jpg,
  `quality` and `inline:false` keep the 4-6 MB full frame off the 20 MB cap. They run in the MCP server and
  need **Pillow**, which is OPTIONAL: without it they return an error and a plain capture still works. The
  game cursor is drawn at the INJECTED mouse position (until the real mouse moves), so a hover cursor can be
  captured. Inside `hb_batch` / `hb_parallel` a screenshot step's image comes back too, up to 4 per call; a
  later step is still saved and says it was not attached.
- **`hb_screenshot {burst:N, interval_ms}`** (HB-0361; N 2..30) takes N captures in a row with every option above
  applied, for anything that moves (a fade, a glow, a bar draining). Each frame is saved as `<name>_01`, `_02`, ...
  and the reply lists each with its offset in ms; at most 4 images come back (first, last and evenly spaced), and
  `inline:false` returns none. The 20 MB cap is checked BEFORE the first frame (no room for one raw capture: refused)
  and AFTER it (N frames of that size would not fit: refused and the frame removed), so make long bursts small
  (`format:"jpg"` + `scale` or `region`). **`interval_ms` is a start-to-start MINIMUM, not a rate**: in Debug one
  full-window frame takes about 2 s (PNG write), so frames land ~2 s apart however small it is - read the offsets
  in the reply, never assume the interval.
- **`hb_set_audio {master_muted?, master?, music?, effects?, persist?}`** is the in-world mute: it sets the mixer
  live on ANY screen (`master_muted` a bool, the three volumes whole numbers 0..100) through the same callbacks the
  Settings sliders run, and with no arguments reads back. Without `persist:true` the change lasts until the client
  exits and `client.json` is untouched. The reply (and `hb_get_state`'s `audio:` line) says master PLAYING or
  MUTED plus the three volumes. It is batchable. The Settings window's own Sound rows are widgets for testing the
  UI itself (sect. 6).
- **`hb_get_state` is a compact summary by default** (HB-0625): scalar fields a few per line, each nested value on
  one short line (`windows` as names, long values cut with `...`), `audio:` as one line and `memory` left out.
  `verbose:true` gives the indented JSON with `audio:` / `memory:` folded to a line each; `raw:true` the whole JSON.
- **`hb_widgets` lists kit buttons nobody listed by hand** (HB-0625): every `kit_button` a window draws records itself,
  and a drawn one whose rect no listed widget has is reported as `<window>.auto.<label slug>` (`auto.ok`, `auto.ok2`).
  An `auto.` id follows the localized label, so it is a finding to name properly, not a contract - give the control
  a real id in its window's `agent_page_widgets`.
- **`hb_get_state`'s `audio:` and `memory:` lines** (on every screen in `verbose`; `raw:true` gives the JSON objects).
  `memory` is the process's working set, commit and peak working set, the sound clip cache against its 32 MiB
  budget (bytes, entries), and the tile-sheet and minimap caches; use it to see a leak or a cache bound without
  an external tool.
- **`hb_path_bench {fixture?, repeats?, raw?}`** (HB-0398) times the click-to-move pathfinder candidates on the LIVE
  map from the player's tile: a short and a long walk, an unreachable click and a click on a creature, each under
  A* (shipped), A* flat and Jump Point Search, pre-check off then on. The reply is a table (first ms = cold scratch,
  warm median ms, nodes, tiles scanned, steps, cost, verdict) plus the rows whose path cost or end differs from the
  shipped A* (the correctness check). `fixture` (inside the repo; scratch goes in `working/.claude-working/<role>/`)
  also saves the timed map for `path_bench.exe --fixture` to replay in Release. The client's frame is held while it
  runs (seconds in Debug). Each real click also journals `state.player path_planned`, and `hb_get_state`'s `path`
  object holds the Debug tab's picks and the last 16 requests. A session whose MCP host predates the tool runs the
  same command as `python src/tools/agent_mcp/hb_flow.py path-bench --port N [--fixture working/...] [--repeats N]`.
- **`hb_inject {type, ...}`** (HB-0395) dispatches server messages built by the client's own serializers as if the
  world socket had read them, for content nothing in play sends yet: `script_strings {rows:[{id,text}]}` (the whole
  table), `entity_subtitle_changed {object_id, slot, subtitle_id, colour?:[r,g,b]}`, `script_text {string_id,
  audience:"notify"|"announce"}`, and `raw {id, payload?}` - a u16 message id (`protocol.h` `message_id`; 512 is
  `entity_motion_bundle`) then the body as hex, two digits a byte, fed through the same pump unchecked, so a malformed
  message (a count of 0, a trailing byte) can be tested. Replies `{type, queued}`; the messages run on the next pump.
  Batchable.
- **`hb_set_text`** clears then types - use it, not `hb_text`, for a field that may be prefilled.
- **`hb_probe`** is your friend in-world (see next section). Its reply is COMPACT by default; `full:true`
  brings back the verbose blocks and `frame_times:true` the frame-time report (sect. 4).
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
  **`c`, `h`, `g`, `v` and `p` are NOT ordinary keys in a Debug world** (`in_game_screen_input.cpp`, the
  `DEF_CLAUDE_TESTING` block): `c` toggles the debug FREE CAMERA (the camera detaches from the player and the
  arrows pan it, so `world_tile` probes and click-to-move resolve against the detached view until `c` again
  - HB-0319; the character sheet is `hud.character`, not `c`), `h` toggles the tile tints (teleport / object / non-walkable), `g` the grid, `v`
  the overview, `p` the path overlay (and `z` steps the dev camera zoom). Press one only to drive that overlay, and press it again to put it back.
- **The arrow keys do NOT move the player.** They are accepted and do nothing in-world (bar panning the
  debug free camera, above) - measured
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
  filtered reads, reads after `hb_wait_for` and reads inside `hb_batch` cannot skip anything (real
  click-to-`packet_out` time is 0.01-0.28 s).
- **To judge an action:** note the header's `newest_seq`, act, then read `after_seq` = that seq
  (measured: a ground click's `move_request` 31 ms after the noted `now_ms`), or
  `hb_wait_for {channel:"net.packet", type:"packet_out", match:{message:"<name>"}}`.
- **Latency (2026-09-29, client network thread):** `hb_get_state` carries `server_ping_ms` in-world (the wire
  round trip, stamped on the network thread), and each probe journals `net.packet` / `latency_probe` with
  `round_trip_us`, `queue_to_write_us` and `read_to_drain_us` (the frame wait the ping no longer includes).
  A world `packet_in` also carries `read_us` (the journal clock, in microseconds, when the network thread read
  it) and `read_to_drain_us`. The LOGIN socket is journalled too (login, account and character-select requests):
  its `packet_in` / `packet_out` carry `socket:"login"`, and `net.errors` has `connect_failed {host, port}` (also
  for the login socket, with `socket`) and `request_failed {reason: timeout|dropped, elapsed_ms, socket}`.
- **Hunting one packet:** read `channels:["net.packet"]` over the window (`from_ms`/`to_ms`) and filter
  on the nested `message` yourself - `types` matches `packet_in`/`packet_out`, never a message name.
  World heartbeats (`server_time_*`, `world_clock`) arrive about once a second, so page older with
  `before_seq` rather than raising `max` past the output cap.
- **The streaming pump** (`hb_stream` / `hb_subscribe`) still drains with its own private cursor; it
  starts only once a host subscribes, and manual reads no longer touch it.

- **Sound journal events** (`audio.sound`): `sound_play` (`id`, `source`, `looping`, `positional`,
  `pitch`), `sound_refused` (with a reason), `sound_stop` (`source`, and `reason: restarted` when the cap
  restarted an older copy), `impact_folded` (`id`, `cast` - a simultaneous identical impact that played
  once), `field_loop`, and `music_start` / `music_stop {id, reason}` (start: `requested` | `audible`; stop:
  `replaced` | `stopped` | `muted` | `cut`). They prove a voice STARTED, never how it sounds.
  **`sound_refused out_of_range` is folded** (HB-0361; a 40-slime field refused 5-10 a second): per sound id per
  1 s, the FIRST refusal is journalled at once and the rest of that window become ONE later `sound_refused` carrying
  `count` and `window_ms` (measured on elvfarm: id 435 count 3, window 1015 ms). So a row with `count` is a summary
  that stands for `count` refusals, and a lone row without it is the first of a window; the other reasons are not
  folded.
- **Status effects are journalled** (HB-0361) on `state.player`: `status_started`, `status_refreshed` (the server
  re-stated a longer duration) and `status_ended`, each `{status_effect_id, name, positive, timed, remaining_ms,
  duration_s}` (`remaining_ms` is the countdown at that moment, 0 for an untimed status; `duration_s` the pie's
  ceiling). Read the timer from these (measured: defense_shield start `remaining_ms` 60000, end 60.0 s later), never
  off a screenshot or the tooltip. The icon rows are still the widgets `hud.status<i>`.
- **A walk-to-use of a world object is journalled** (HB-0361; it was a probe field only): `state.player`
  `object_use_pending {object, gameobject, x, y, detail}` when the client starts walking to an object it will use, and
  `object_use_pending_cleared` when it stops, `detail` = why. Set reasons: `walk_in`. Cleared reasons: `consumed` (it
  arrived and sent the request), `used_in_range`, `out_of_reach`, `object_gone`, `object_vanished`, `map_left`,
  `attack`, `talk`, `dead`, `ground_click`, `walk_to`. Beside the existing `object_use_requested` /
  `object_dialog_opened` (measured: mailbox `walk_in`, `consumed`, then the dialog opened).
- **Movement journal events** are on `state.player`, NOT `state.entity`: `player_moved` with `from_x`,
  `from_y`, `to_x`, `to_y`, `direction`, `running` and `predicted` (true for a step the client took).
  A server reject records the same type with `predicted: false`, `reason: "move_reject"`,
  `reject_reason` and `repathed` (`in_game_screen_movement.cpp`). So wait for arrival on a tile with
  `{"channel": "state.player", "type": "player_moved", "match": {"to_x": 131, "to_y": 39}}` - a
  `state.entity` condition with `tile_x` / `tile_y` never fires (measured 2026-09-15).
- **Walk events** (batch 2) are on `state.player` too, for EVERY walk (a ground click, a click on a creature, an
  `hb_walk_to`): `walk_started {from_x, from_y, goal_x, goal_y, path_len, reachable, source}` (`source` is
  `walk_to` for the tool, `order` for anything else), then exactly one of `walk_arrived {tile_x, tile_y, goal_x,
  goal_y, arrived:true}` or `walk_stopped {..., arrived:false, reason}`. Reasons: `new_order` (another order took
  over), `refused` (only a teleport leads there - `move_refused` is journalled beside it), `blocked` (no path, or the
  path ended short of the goal), `interrupted` (an action cleared the path), `map_changed`, `dead`, and `in_range`
  (the target - an NPC or an object - came within use range, so the walk ended there). Match on `goal_x` / `goal_y`
  so the previous walk's own end is not mistaken for this one's.
- **Other entities' motion is `state.entity.motion`** (`entity_moved` / `entity_stopped`), its own channel
  because a monster field floods it; `state.entity` still selects both it and `entity_appeared` / `entity_left`.
  Switch the flood off alone with `hb_journal_config {channels:{"state.entity.motion":false}}`.
- **UI and map events.** `ui.window`: `window_opened`, `window_closed` with `via` = `close` (programmatic),
  `dismissed` (the Close X) or `esc`, and `click_consumed {x,y,button,kind,owner}` when an `hb_click` /
  `hb_mouse_down` was taken by a window, modal, bar, minimap, big map or lock instead of the world, and for every
  `hb_click_widget` (`kind:"widget"`, plus the widget `id`); a click that reached the world or a menu journals
  nothing. The reply's `consumed_by` is in sect. 4.
  `ui.screen`: `screen_changed`, and the one-off markers `screen_active {screen}`, `first_frame_presented {screen}`
  and `world_ready {map, tile_x, tile_y}` (sect. 2b).
  `state.map`: `map_changed`, and `weather_changed {map, clouds, weather, clouds01, weather01, applied}` - the
  levels a push carried and whether they took effect here.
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
  the way to list the channels from the bridge.
- **`hb_wait_for`'s EVENT condition is `{channel, type?, match?}`** (`agent_bridge.cpp` reads `channel`, then an
  optional string `type`, then an optional object `match`). `match` must be an OBJECT - `{"id": "x"}`, never
  `"x"` - and every key in it has to agree for the condition to fire. A channel with no `type`
  matches any type on that channel:
  ```json
  {"channel": "client.errors"}
  {"channel": "client.warnings", "type": "sound_refused", "match": {"id": "char_footstep_run"}}
  {"state": "screen", "equals": "in_game_screen"}
  ```
- **Several conditions mean ANY, not ALL** (HB-0160, decided: there is NO all-of mode). The first condition to
  match ends the wait and is named in the reply (`index`); up to 16, `timeout_ms` up to 60000. To require two
  things, chain waits in one `hb_batch` (`hb_wait_for` is a batch step), each with its own condition, and mind the
  registration rule in sect. 7. The reply lists the last 10 trail events by default; `trail` = `true` (all),
  `false` (none) or N (the last N). The event that fired is always shown.
- **`hb_wait_for {conditions, timeout_ms, max_events:N}` COUNTS** (HB-0361; N 1..500, 1 or omitted = the first).
  It keeps waiting for N matching events and returns all of them, oldest first, each with the index of the condition
  that matched it; a timeout reports `k of N` (a result, not an error). It takes EVENT conditions only - a state
  condition is refused. The first match returns from the client's wait at once and the rest are read from the
  journal after it, so none is lost between calls. Use it instead of re-issuing a first-hit wait N times.
- **Journal reads and `hb_wait_for` event conditions filter on an entity or a message.** `object_id` admits an
  event naming that id under any of `object_id`, `attacker_id`, `target_id`, `caster` or `anchor`;
  `message_contains` is a substring test on the event's `message` string (a `net.packet`'s message name, a
  `log_line`'s text) or its `text` string (a `chat_line`'s text), so chat lines match.
  The client applies both inside the read, so `max` counts only matches. In a wait they sit beside `channel` /
  `type` / `match`: `{"channel":"chat.message","message_contains":"hello"}`. A wait fires only on events AFTER it
  registers, so register it BEFORE its trigger (`hb_walk_to wait:true` and `hb_flow` already do).
- **`hb_journal_drain` refuses an unknown key** and names the ones it takes (a misspelt `channel`, say), instead of
  silently running a different query. `hb_journal_config` is batchable, so a quiet-the-flood step can open a batch.

## 3c. Finding and reaching things (`hb_entities`, `hb_click_entity`, `hb_walk_to`, `hb_tile_to_screen`, `hb_set_time_of_day`, `hb_cast_at`)

Bridge batch 2 (2026-10-05; `hb_cast_at` since HB-0361). They replace guessing a pixel: the client itself says where
a creature is, what a click on it would do and how to walk to a tile. All six need the entered world, are batchable
and take a closed key set (an unknown key is refused, naming the valid ones).

- **Find, then click: `hb_entities {kinds?, radius?, max?, on_screen?, raw?}` -> `hb_click_entity {object_id,
  right?, shift?, ctrl?}`.** `hb_entities` lists what is around NEAREST FIRST (Chebyshev tiles, ties by id): `kinds`
  = `player` / `npc` / `creature` / `item`, `max` defaults to 25 (a `TRUNCATED` flag says when to raise it). One line
  each: `#id kind name (x,y) dN hp a/b [attackable,interactable] -> <click_action> at window (x,y)`, or `NOT CLICKABLE:
  <blocked_by>`. Names are RAW (a creature's template internal name). `blocked_by` is `off_screen`, `no_art`,
  `missed`, `self` (your own sprite is in front), `entity:<id>` (another entity is in front), a window owner or a
  front kind. An item is never clickable by entity (its row carries the tile): `hb_walk_to` onto the tile, then click
  yourself. `hb_click_entity` re-resolves the point, REFUSES a blocked one naming `blocked_by`, and clicks it with
  `space:"window"`; it is two bridge commands, so a fast mover can step off its point in between - re-run it.
  **`click_action` (`attack` / `talk` / `use_object` / `pickup` / `move`) is what the client EXPECTS the click to do,
  replayed from its own click order - not proof it did.** Read the reply's `consumed_by`, then the journal
  (`net.packet` `packet_out`, `attack_event`) for what happened. Use `object_id` to filter that journal (above).
- **Go to a tile: `hb_walk_to {x, y, wait?, timeout_ms?}`**, for any tile on the current map - off screen, or the
  one directly north that no click can reach. It gives the same order a ground click does, with no pixel to aim.
  Without `wait` it returns when the walk STARTS (`walking`, `path_len`, `reachable`; `arrived` at once if you are
  there). With `wait:true` it blocks (`timeout_ms` default 15000, max 60000) until the client journals
  `walk_arrived` or `walk_stopped` FOR THIS GOAL and reports **ARRIVED**, **STOPPED (reason ...)** or **TIMED OUT**
  as RESULTS, not errors - a stop is a finding (`reason` is in 3b). It is REFUSED, as an error naming the reason,
  when the player is dead, teleporting, in a shop or conversation, casting, the tile is outside the map, no step
  leads nearer, or **the only way through is a teleport** (stepping on one always warps, so a route crosses none
  but the goal's own cluster; a teleport goal itself is allowed and counts as reached on any tile of its cluster).
  A tile the walk cannot reach reports `reachable:false` and walks as near as it can. `hb_walk_to` is NOT a click:
  to test what a real click does, use `hb_click` / `hb_flow click_tile` / `step`.
- **`hb_flow step` is a real click.** It falls back to `walk_to` only for the click-on-self box (the tile north of
  you; the result carries `via: walk_to`, `click_blocked`, `click_blocked_reason: self_box`); any other failure
  keeps its reason. `walk_fallback:true` forces the walk, `false` never walks (sect. 2b). The `walk_to` FLOW is
  retired in favour of `hb_walk_to`.
- **`hb_tile_to_screen {x, y, raw?}`** is the exact inverse of `hb_probe`: the tile's window and logical pixel,
  `in_bounds`, `on_screen`, and - when on screen - `resolves_to` (the tile a click there reaches, `round_trip` true
  when it is this one), the `front` surface, `on_self` (the player's sprite or click box is there: a click picks up,
  never moves) and any `entity_id` there. Use it to aim a `hb_click` or to see what covers a tile; it replaces
  measuring a tile pitch.
- **`hb_set_time_of_day {t01 | "off"}`** freezes the CLIENT's sky clock for light and night checks: `t01` in [0, 1]
  (0 and 1 are midnight, 0.5 noon), `"off"` returns to the server's clock (the next `world_clock` push snaps to it).
  Client-only: no packet, the server's clock is untouched, and the server's pushes are ignored while it is set. The
  reply gives the override, the `sky_time01` now drawn and the map's `map_light`; **it only shows on a
  `map_light: "cycle"` map** (`indoor` and `night` maps hold their own light). `hb_get_state` reports
  `sky_time_override` (null while following the server). Put it back with `"off"` when you are done.
- **Cast at an entity: `hb_cast_at {object_id, spell?, timeout_ms?}`** (HB-0361; replaces aiming a spell at a tile,
  where 3 of 22 casts landed). It does the two clicks of a cast (sect. 7) with no pixel: arms `spell` through the
  spell book (opens it, finds the circle page, clicks the row, closes it again so it does not cover the aim), resolves
  the entity's CURRENT point through `entities`, clicks it and waits for the cast (`timeout_ms` default 6000, max
  60000). `spell` is the internal name (`heal`), `spell_heal` or the label. **Pass `spell` only when none is armed**:
  a second click on an armed row may disarm it; omit it to use the armed one (`hb_get_state` `armed_spell`). The reply
  gives whether the arm was confirmed (`spell_cast_begin`, `cast_ms`), `consumed_by` and the cast's events
  (`spell_release_sent`, `spell_cast_resolved`, `spell_hit` = LANDED, `spell_cast_cancelled`, `cast_click_ignored`, the
  server's notice). A refusal or timeout is a result, and a blocked target is refused BEFORE arming. A refused aim
  (out of range, no valid target) leaves the spell armed. **A LANDED cast has not been shown live**: the test kit has
  no attack spell (HB-0356; Pool01 knows heal, stamina_recovery, defense_shield, recall, and a heal on an NPC comes
  back `spell_cast_cancelled`), so `spell_hit` is covered only by the fake-bridge smoke test. Ran live on Pool01: the
  arm, the aim and the cancelled outcome; call a LANDED cast `unverified` until a kit has an attack spell.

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

**What a click here would reach (batch 1, 2026-10-05).** The in-world probe always reports `front {kind,
owner}` - the surface a click at that point hits first - and, when that is not the world, `covered_by` (the
owner, e.g. `dialog:inventory`; the in-world screen's own is `screen:in_game`); the MCP reply then adds a
`COVERED` line. Kinds: `world`, `screen`, `window`, `modal`, `minimap`, `big_map`, `action_bar`, `npc_bar`,
`shop_lock`, `dead` (and `widget`, in a `hb_click_widget` reply). It also always reports
`on_self_sprite` (a pixel-perfect hit on the player's own art: a click there is on the player) and
`self_hides_pick`. **Do not aim by `self_hides_pick`: it is true on ANY ground nothing else contests**, and means
something only beside a picked entity; `on_self_sprite` is the field that says the player's art is under the
point. It is the pixel-accurate hit only: a click's own-sprite box is wider, so the probe also reports
**`on_self_box`** (true where a ground click would pick up instead of moving: the generous box, one tile wide and 52
px up, or the foot tile) and **`self_box`** (that box as `logical` / `window` `{x,y,w,h}` plus `foot_tile`; also in
`hb_get_state` in the world). Trust `on_self_box`, not `on_self_sprite`, to ask "would this click be a pickup".
The `hb_click`, `hb_mouse_down` and `hb_click_widget` replies end `-> consumed by <kind> <owner>`
(`hb_mouse_up` does not report), read BEFORE the click lands, so a window the click closes still names itself.
The reply is compact by default; `full:true` brings back `bubble`, `teleport_smoke`, `minimap_view`, `walk_behind`
and `ground_fields`.

**`frame_times` (HB-0349) - where a frame's time went.** `hb_probe {frame_times:true}` adds the client's
frame-time report, on any screen (the MCP drops it otherwise). It covers a measurement WINDOW: frames since the
`perf.frame` channel was last turned on, so `hb_journal_config {channels:{"perf.frame":false}}` then `true`
starts a fresh one (`window.open`, `first_frame`, `frames`, `truncated` if the 32768-frame ring dropped its
start). It reports `mean_fps`, `over_budget` (frames past the 16.7 ms budget), `missed_period` (past 25 ms),
`work_over_budget`, `sections_ms` (p50 / p99 / max for `total`, `work` and each section: `events`, `update`,
`network`, `render` and its `render_*` parts, `present`, `pacing`, ...), `marks_total` (first-use work:
`art_rect_measures`, `row_derivations`, `gpu_state_creates`, `textures_created`, `sharp_resamples`, ...) and
`worst[]`, the 12 worst frames with their section and mark breakdown. A frame over 20 ms also journals
`perf.frame/frame_spike`. The probe's own GPU readback is excluded (`bridge_heavy_frames_excluded`). Read it after
a fixed route, and measure Debug AND Release before naming a cause (`performance_measurement.md`).

**Camera is player-locked:** a fixed screen pixel maps to a DIFFERENT tile once the player moves. Do
NOT reuse a screen coordinate across moves - re-`hb_probe` or re-screenshot each time. (Spamming a
fixed pixel chases a scrolling target and walks past things.) To reach a tile or an entity you do not need a pixel
at all: `hb_walk_to` and `hb_click_entity` (sect. 3c) resolve it in the client, and `hb_tile_to_screen` gives the
exact pixel of a tile when a test needs to click one.

**The tile pitch is not 32 logical px square:** measured 34 x 25.5 at `ui_width` 853 (2026-09-30). Do not measure
or calibrate it to aim: `hb_tile_to_screen` reports a tile's pixel and whether a click there round-trips to it
(`hb_driver`'s `world.aim_tile` still probes, for the flows that click).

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
   On char-select, **Log Out (`char_select.log_out`) and Escape go to the MAIN MENU, not the login screen**
   (`character_select_screen.cpp`, `button_back`; HB-0182), so a re-login starts from `main_menu`.
5. **Move**: to reach a tile, `hb_walk_to {x, y, wait:true}` (any tile on the map, no pixel; ARRIVED / STOPPED /
   TIMED OUT, sect. 3c). To test what a real click does, left-click ground with `space:"window"`. Read position
   from the HUD ("Traveler Zone (x,y)") or `hb_probe` `player_tile`. The camera scrolls; the player stays centred.
6. **Combat**: press **Tab** to enter combat stance (the HUD stance button turns RED). `hb_entities {kinds:
   ["creature"]}` lists what is near with its `object_id`; `hb_click_entity {object_id}` clicks a point on it that
   the client says reaches it - the player auto-paths into reach and swings, and green damage numbers pop over the
   target. (Probing a pixel, `creature_id` + `attackable:true`, still works for a hand-aimed click.)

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
  errors too - a click that silently does nothing is the failure this removes. A widget another surface sits
  over is listed `[COVERED by <owner>]` and `hb_click_widget` refuses it (`widget is covered by ...`) rather than
  clicking whatever is in front; close the cover first.
- **`char_create.preset0..N` carry the archetype NAME**, which kills the old "(205,438) is
  BATTLEMAGE" trap - the measured order is Archer / Battlemage / Mage / Support / Warrior, and it
  comes from server data, so read it rather than assume it.
- `char_create.create` reports `enabled:false` while the name is empty or stat points remain, which
  is exactly the state that used to produce a silently-ignored click.
- **Item slots are widgets now.** `inventory.slot0..N` is one row per carried item (the bag has no fixed grid:
  items float at their own positions, so the index is the order the owner fed them, and the bounds are the item's
  opaque art), labelled with the item's display name. `character_sheet.slot0..10` are the 11 equip slots in layout
  order: `value` names the slot (Head, Body, ...), `label` the worn item, and an empty slot is REPORTED but disabled
  (a drop target, not a source). Both carry `slot` (the index), `item_id` (absent = empty) and `quantity`; the
  `hb_widgets` row ends `slot N item #id xQty` or `slot N empty`. `big_map` / `minimap` have no discrete controls and
  still need coordinates.
- **Settings controls are widgets, in the world and on the front-end Settings screen.** A row is
  `settings.<name>` (`settings.vsync`, `settings.show_stat_values`: its label key minus `settings.row_`); the front-end
  screen adds `settings.cat_<name>` for its sidebar, `settings.back` and, for the scale rows, `_preview`. The Sound
  rows are `settings.sound_<master|ambiance|effect|music|ui>_volume` (a slider) and `..._enabled` (a checkbox: on =
  plays). In the in-world window the footer adds `settings.switch_character`, `settings.logout` and, while a display
  change is staged, `settings.apply`.
- **Optional fields on a widget row.** `visible:false` (only ever reported false): the row is laid out but scrolled out
  of its window's viewport - `hb_widgets` tags it `[HIDDEN]` and `hb_click_widget` REFUSES it (`widget is scrolled out
  of view: <id>`) with a hint to scroll first (`hb_wheel` over the window, then re-list). A slider reports `track` and
  `thumb` rects (a click on the rail jumps to that step) and its `value`. A dropdown reports `options`, `selected`
  and `value` (the selected text), and while its list is OPEN `option_rects` with `option_first` (the index of
  `option_rects[0]`: only the rows the open list shows). Aim at an option's rect to pick it.
- **`npc_dialogue.*` ids** (HB-0361): `offering<N>`, `choice<N>`, `back` and `leave`. A way back is always `back`
  - the talk root's local Back and an answer node's authored "(back)" choice alike - and `choice<N>` is never the back
  button, so `npc_dialogue.back` is the same id on every node that has one (a second way back would be `back1`). Before
  this, `choice0` BECAME the back button on an answer node and `back` did not exist there; a test written to that
  shifting id is stale.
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
- **Camera-locked coordinates.** See section 4 - do not reuse a screen pixel between moves; resolve the tile or
  entity again (`hb_tile_to_screen`, `hb_entities`) or skip the pixel (`hb_walk_to`, `hb_click_entity`).
- **Town vs monster maps.** The starting spawn (map 1, "Traveler Zone") is a safe town with NPCs and a
  practice `dummy` at tile **(141,35)** (attackable, great for combat tests). Real monsters
  (slime/orc/skeleton/...) spawn on OTHER maps (see `hb_world.creature_spawns`).
- **Prefilled login field** -> `hb_set_text` (not `hb_text`, which appends and a full field ignores).
- **`hb_get_state` carries the world's own keys, but no positions or creatures.** Everywhere: `screen`,
  `transitioning`, `cursor_visible`, `mouse_x/y`, `latch_*`, `server_ping_ms` (in-world), `frame_rendered`. In
  the world also `character`, `object_id`, `spawned` (the first world frame has run - wait for it before a
  probe), `sky_time01`, `sky_time_override` (null unless `hb_set_time_of_day` froze it), `self_box`, `map {id,
  name, light, weather}` plus the flat `map_id` (a `wait_for` state condition reads
  only top-level keys), `hp` / `hp_max` / `mp` / `mp_max` and `armed_spell` (HB-0361, in the entered world only; flat, so
  `{"state":"hp","equals":..}` works; `armed_spell` is `{id, name, display_id, state: armed|released}` or null once the
  cast resolves - measured defense_shield armed, null after the resolve, mp 82 -> 63), `modal_open` and `windows[]` (`{name, modal, x, y, w, h}`, back to front); a menu has
  `spawned:false` and none of those. `audio` and `memory` are on every screen (above). The font-cache fields are gone. Creatures and ground items are
  `hb_entities`, a tile's pixel `hb_tile_to_screen`, and what is under one point `hb_probe`. `hb_probe` only returns world detail IN THE WORLD - the in-game
  screen is the only one that implements it, so probing a menu returns an empty `detail` (only `frame_times`
  comes back). Its fields are nested under `detail`, and are conditional: `on_stance_button` appears only when
  `on_hud`, `world_tile`/`entity_id` only when not, and `creature_id` only when the pick is a creature.
- **Attack modes in the probe and journal are `safe_mode` and `force_held`** (HB-0378, 2026-10-06). They replace
  `safe_attack`, `safe_attack_spell`, `safe_attack_toggle` and `ctrl_down`.
  - `safe_mode` is the Ctrl+A latch, raw.
  - `force_held` is Ctrl held at that moment.
  - The same two bits travel on the wire as `attack_modes` (bit0 safe, bit1 force) on `attack_request` and
    `spell_release_request`, and on the `attack_request_sent` / `spell_release_sent` journal rows.
  - `attackable` follows the shared `game::may_strike(permission, safe_mode, force_held)`:
    - a hostile target (permission `allowed`: an enemy faction, an enemy-nation player or a criminal) is always
      attackable;
    - a non-hostile target (`needs_force`) needs Ctrl with safe mode OFF, and is never attackable with safe mode ON;
    - `forbidden` never is.
  - Safe mode defaults to OFF. Cast targeting still reads the latch alone; Ctrl changes melee and shots only.
  - History: the 2026-09-06 armed-value fix and the 2026-09-07 rename and split (`spells.md` 4.58) are superseded by
    this entry.
- **Held modifiers go through `hb_modifiers`** - and ONLY through it. `screen_context::shift_down` /
  `ctrl_down` / `alt_down` are refreshed every frame from `SDL_GetModState()`
  (`window::current_modifiers`, `src/client/window.cpp:124-131`), so a bridge event's `shift`/`ctrl` flags decorate that one event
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
  cost you a click, not the cast. `cast_interrupted` / `cast_failed` disarm. To cast at a creature, NPC or player,
  use `hb_cast_at` (sect. 3c) - it does both clicks and reports the outcome; `hb_get_state` `armed_spell` says what is
  armed, so no probe or screenshot is needed to find out. Aiming at a TILE by hand is still possible but unreliable.
- **No spell fizzles yet** (user ruling, 2026-10-06, HB-0261). Magic failure is not built: `spell_success_chance` is 100
  at every INT (the lowest spell requirement is INT 12). When it lands, the roll is made once at the RELEASE (the target
  click), never during the wind-up, against INT and later a skill value; release timing will not change the odds. A
  `cast_failed` ("Your casting failed.") today therefore means the spell was unimplemented when armed, not a roll.
- **`cast_click_ignored` now has a THREE-value `reason`**, not two: `"charging"` (a local dev-page
  cast still predicting its own wind-up), `"cancel_too_early"` (a right click after the aim is on the
  wire - that cast is committed), and `"aim_sent"` (a further world click while a release is already
  in flight; the server drops a second release as an anti-cheat signal, so the client will not send
  one). Same channel, same type, same fields.
- **The wind-up need not live inside one `hb_batch`**: the aim is expected during the wind-up, so a model round
  trip between the row click and the target click is harmless. What still must be batched is anything measuring the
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
- **Screenshots are 4-6 MB** full-window PNGs (measured 3.7 MB in 2026-09, 4.4-5.7 MB since), so four of them
  exhaust a quarter of the budget. `hb_screenshot` takes `region`, `scale` and `format:"jpg"` now (sect. 3): use them.
  **The 20 MB cap on `build/screenshots` is HARD** (CLAUDE.md). Crop to the region you are asserting on rather than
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
  walked, started a pickup or did nothing (`consumed by world` says only that nothing in front took it). Worst case, measured 2026-09-06: a click on the
  player's own click box starts a pickup and returns before entity targeting, and the box covers the tile NORTH
  of the foot tile (and reaches 2 tiles up) - so a ground click there is a pickup, and `hb_probe` at that pixel
  reported `attackable: true`. Twenty clicks produced zero `attack_event`s before this was spotted. **Retired by
  batch 2 as a trap, not as a fact:** the probe's `on_self_box` says it in advance, `hb_entities` finds a point on
  the target's own art that a click really reaches (or says `blocked_by: self`), `hb_click_entity` refuses a blocked
  one, and `hb_walk_to` / a `step` fallback walk to the tile north without a click. The tile itself is still not
  clickable.
- **The practice dummy is a RANGED spawn, not a fixed tile.** This playbook, `CLAUDE.md` and
  `.claude/agents/test.md` all say (141,35); the live instance was at (141,35) and its successors
  respawned at (141,35) then (136,38). Read it as "near (141,35)" and ask `hb_entities` each time.
- **An aim click that lands on an open dialog leaves NO trace.** The dialog consumes it before the cast
  code sees it, so there is no `packet_out` and not even the `client.warnings` / `cast_click_ignored` a
  genuinely ignored world click records. Measured 2026-09-15: a self-cast aimed at screen centre (427,240)
  fell inside the still-open spell book (~(315,76)-(537,394)) and produced zero journal events. Since batch 1
  (2026-10-05) the click itself is no longer silent: its reply says `consumed by window dialog:spell_book` and
  `ui.window/click_consumed` is journalled, and the probe's `covered_by` names the dialog before you click. The cast
  code still sees nothing, so close any dialog covering the tile you aim at.
- **Turning in place (`facing_change_request`) is a right-button HOLD, not a click.** `hb_mouse_down`
  with `right:true` on a tile other than your own, wait at least 0.1 s (`facing_throttle_seconds` in
  `in_game_screen.cpp`, which fires `face_cursor`), then `hb_mouse_up`. The journal shows
  `state.player/facing_requested`. Measured 2026-09-28. A click target north of the player is also
  swallowed by the player's own click box at 2 tiles, not just 1 (`on_self_box` in the probe says so;
  `self_hides_pick` cannot: it is true on any uncontested ground). To face a tile, hold the right button on a point
  `hb_tile_to_screen` reports as not `on_self`.
- **Picking up is a click on your OWN sprite, standing still ON the item's tile.** For example,
  `hb_click {960,500, space:"window"}` at 1920x1080. `begin_pickup` silently does nothing while you
  are moving or busy (`in_game_screen_interaction.cpp:423-427`), and sends no request when your tile holds no item (`:451`).
  Walk onto the tile (`hb_walk_to {x, y, wait:true}`; an item row in `hb_entities` gives the tile), then click.
  Measured 2026-09-28: `pickup_request` 17 ms after the click.

## 8. Test fixtures + direct-wire check

- **Test logins come from the PM's pool** (HB-0205, 2026-09-30). `hb_player` was built empty on 2026-09-29, so
  the old accounts (`wave2test`, `syncacc01`..`08`, `botprobe`) are gone; `pool01`..`pool10` (characters
  `Pool01`..`Pool10`) replace them. **Request one from the PM** (SendMessage to `main`): it checks one out,
  which resets that character to the standard kit, and replies with the names; read the password through
  `src/tools/test_accounts/test_accounts.py password` (`.claude/agents/test.md`, Fixtures). Make your own account through the client's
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
one). The `hb_flow.py` CLI is one such connection too (sect. 2b). Remember the wire argument names (`value`, `name`, `path`) differ from the tool schemas - see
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
