# agent test harness

_Split out of `.claude/design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._


Claude drives the running CLIENT for testing EXCLUSIVELY through the MCP "agent bridge" (user rule,
2026-07-10). It replaced the earlier batch/injection paths, which are gone and are NOT to be
reintroduced: any new client testing capability hangs off the bridge. The bridge is the single client
testing surface, so tests run against a real window the way a person would. As built:
- **Invisible to release builds**: the bridge is wrapped in `DEF_CLAUDE_TESTING`
  (`shared/util/claude_testing.h`, auto-derived from `_DEBUG`). Debug builds carry it; Release builds
  compile none of it. No separate build configuration - the binding rule in `coding_standards.md` / `CLAUDE.md`.
- **The agent bridge** (`src/client/agent_bridge.*`): a localhost TCP command channel (newline-delimited
  JSON) pumped once per frame from the app loop (after render, before present), letting an out-of-process
  MCP server (`src/tools/agent_mcp/`, stdlib Python, registered in the repo-root `.mcp.json`) drive and
  inspect ONE running client - screenshot, inject input, read live state - without relaunching. On by
  default in a debug run; disable with `--no-agent-bridge`, move it with `--agent-bridge-port N` (default
  8791). Injected input uses the same `hb::client::event` vocabulary as real input, so it is
  indistinguishable. `--start-screen <name>` still boots straight to a screen (login/menu/charselect/...)
  so the bridge can drive from there.
- **Capabilities**: framebuffer screenshots (`hb_screenshot`, auto-saved under `build/screenshots`; `region` / `scale` /
  `format` are applied in the MCP server, not the client - see "bridge batch 1" below);
  live input injection (mouse move/click/wheel, keys, type/replace text) in either logical OR output-pixel
  (screenshot) coordinates - the latter mapped by `output_to_logical`, correct under high-DPI where output
  pixels != window points; live screen/state queries (`hb_get_state`) plus a coordinate probe (`hb_probe`:
  resolve a point to its logical coord, world tile, any creature/HUD it hits, and the output-vs-window
  sizes). The bridge drives the full game loop end to end - login, account / character creation, entering
  the world, movement, and combat. Full guide: `.claude/docs/agent_bridge_playbook.md`.
- The **server** keeps its own in-process test entry points (`--run-seconds`, `--self-test` in
  `server/app.cpp`) - a separate domain from the client bridge, deliberately left as it is; the
  DB-warmup `--self-test` is a documented workflow (see the verify scripts under
  `src/tools/scripts/`), and richer test commands (spawn / teleport / give-item) would extend the
  same flag/self-test mechanism.

## screen-level bridge hooks and why they exist (2026-09-29 pass)

_Moved from `screen.h` comments. All Debug/testing builds only (`DEF_CLAUDE_TESTING`)._

- **Character identity.** `get_state` could name the active SCREEN but never the player, so a multi-client run could
  not attribute a journal trail, a screenshot or a failure to a character - and eight identically-bodied characters
  standing on one tile are indistinguishable without it. Empty name / 0 id means the screen is not playing a character
  (menus, character select).
- **Widget discovery reports rects the screen ALREADY computes for its own hit-testing** (`login_screen::button_rect` /
  `checkbox_rect` is the shape), in LOGICAL coordinates - the space a click takes - so a test names a button instead of
  remembering where it was drawn. There is no registry to keep in step, which is the point. A screen that also owns
  dialogs (the in-world screen) lists THEIR widgets first, front to back, so the list reads as "what a click would reach
  first". Splash, loading and the exit screen (any key or click quits it, no widget at all) report nothing.
- **`preview_status` is a RENDER PREVIEW ONLY**: it paints the body treatment `data/statuses.json` authors for a name
  onto the local player and holds it until an empty name releases it. It applies no status, sends nothing, and is
  invisible to every other client; it returns false when the screen has no local body or nothing is authored under that
  name.
- **`kill_player` ASKS THE SERVER to kill the character** (`net::debug_kill_request`) so anything gated on player death
  is reachable from a test at all. The screen sets NOTHING locally: death comes back over the wire by the same route a
  creature's lethal blow takes, so the test exercises the real path.
- **The coordinate probe is per screen**: the in-world screen reports the world tile, any attackable creature and HUD
  hit-tests so the harness can verify coordinate translation and aim clicks without guessing.


## modifier latch, disabled widgets, state fields (2026-09-29 pass)

- **The held-modifier latch is OR-ed over the hardware state, never a replacement.** `set_input_modifiers` overwrites all
  three flags from `SDL_GetModState` every frame, which is precisely why no held modifier was injectable before: an event's
  shift/ctrl reached only the few key CHORDS that read it and was erased everywhere else. OR-ing keeps a REAL held key
  working while a bridge session is latched - the person watching the window is a second input source, not a competitor. A
  key GIVEN in the latch command is set; a key OMITTED keeps the latch it had, so latching Alt cannot silently release a Shift
  the caller already holds. Nothing is pushed into `screen_context` at latch time (the next frame's poll would overwrite it).
  All false = the client behaves exactly as ever, the state every run starts in.
- **`get_state` reports the latch as three FLAT keys**, not a nested object, because a `wait_for` state condition reads a
  TOP-LEVEL key (`agent_bridge::settle_waits`) and could not reach into one; so "why is every attack critical" is one
  `get_state` from its answer. They are the latch, not the effective state. State also carries the active screen, whether a
  fade is in flight, cursor shown, the tracked mouse position and the character identity (present only when a screen is
  playing one, so a menu client is visibly a menu client rather than one with an empty name). The font-cache dump it used to
  carry was removed in batch 1 (2026-10-05); the world's own keys replaced it (see "bridge batch 1" below).
- **Screens report widgets they cannot currently use as DISABLED, not omitted.** A modal overlay or a full-screen modal panel
  (the connection overlay on login; the delete/change-password panels on character select) draws the page but kills it, so
  the page's widgets report disabled: "the button is there and cannot be clicked" is a different finding from "the button is
  gone". A modal panel's own widgets list first (the order the handler resolves them in). An empty character slot is drawn
  but inert, so it is reported disabled - "the roster is short" and "the slot is dead" are different findings - and its label
  is the character's own server-authored name, shown raw on purpose. On character creation a stat stud at its bound is
  reported disabled because "the pool is empty" is precisely what a stuck test needs told, and Create reports its real
  enabled state: it is a SILENT no-op with an empty name or unspent points (`on_create` returns early), the exact failure
  widget discovery exists to remove. Each report uses the same rects `handle_event` hit-tests against and the same
  `lang.json` strings `render` draws, so it cannot disagree with the screen - which is why it is built in the screen rather
  than transcribed into the playbook.
- **The screen id the bridge reports changes at the fade-out MIDPOINT**, not when the transition was requested, so the event
  lines up with what `get_state` answers from then on. The screen name is derived from the concrete type (no per-screen
  bookkeeping); "none" when no screen is current.
- **Live pivot reload polling** (`pivot_reload.h`) is a convenience trigger on its own half-second timer inside `update()`,
  not per-frame work and not a second mechanism: it rate-limits itself (`pivot_watch_interval`), polls mtimes, then runs the
  SAME reload as the bridge's `reload_pivots`. Only sprite groups the game object owns for the whole process are listed as
  reloadable (raw pointers valid exactly as long as the call they are handed to); per-model art (player, creature,
  equipment paks) is deliberately absent because those collections come and go with what is on screen. A reload takes the
  pivots only (4 bytes per frame) - the atlas rects, design sizes, pixels and texture are untouched; a sheet whose count or
  rects moved is a texture re-upload, not this.


## live pivot reload, why it is built the way it is (2026-09-29 pass, `pivot_reload.*`)

- **It collapses edit -> save -> deploy -> restart -> walk back to the object into edit -> save.** Pivots are the whole of what
  moves: the renderer blits at `dest = anchor + pivot` (`sprite::draw_tinted`), so those two int16s per frame ARE where the art
  sits; pixels, atlas rects and the uploaded texture are never touched. Derived art keyed by the same (sheet, frame) - the
  projected-shadow bakes, measured in anchor space - is re-pointed and dropped together with the pivots they were built around.
- **Two things it deliberately does NOT do.** (1) It never RE-MOUNTS the client's archive set: `asset_archives` builds its mount list
  once in its constructor and every `sprite_sheet_slot` holds a NON-OWNING pointer into it, so re-mounting would dangle every loaded
  sheet. Each reload instead opens the file INDEPENDENTLY, with its own short-lived mount that reads the directory only (where the
  frame table lives, so no pixel read) and is dropped before returning. That is safe beside the client's mount because `hb::hba` keeps
  NO persistent file handle (`mount()` and `materialize()` each open a local ifstream and let it close on return), so nothing holds a
  handle across a frame and a Workbench save can always replace the file. (2) It never applies a sheet whose GEOMETRY moved: a changed
  frame count or atlas rect means the pixels were repacked and the GPU texture no longer matches - a re-upload, not a pivot poke. Such
  a sheet is SKIPPED and reported as skipped, never half-applied.
- **Which file is read, and the divergence that creates.** The default watch directory is the AUTHORING tree
  (`<asset_root>/../../stage/client/data`), NOT the deployed set the client mounted (`<asset_root>/data`) - watching `stage/` is what
  takes the deploy step out of the loop. **Consequence, which will confuse somebody:** after a reload the client's PIVOTS come from
  `stage/` while its PIXELS still come from `bin/`. Acceptable because the geometry check guarantees the two agree on every rect, and
  it disappears the moment the change is deployed normally; it is also why the feature is debug-only. With no source tree beside the
  exe (a shipped layout) it falls back to the mounted set, so the command still does something honest. A call may name its own `dir`,
  which is remembered for the watcher too; until `configure()` supplies the asset root every reload is a no-op with an explanatory
  error. The reloader keeps no pointer to a sprite, collection or archive between calls (groups are handed in FRESH every call), so a
  cleared or re-loaded collection can never be written through a stale pointer.
- **Selection.** `archive` empty = every `.hba` in the directory (a bare "tiles" or "tiles.hba" both work); `entry` empty = every
  sheet, else an exact entry path (`sprites/objects/07`) or a group prefix (`sprites/objects`).
- **The watcher.** Half a second is below the "did that do anything?" threshold while an author tabs between the Workbench and the
  client, and the scan is a handful of directory stats, so it never registers against a frame. The first look BASELINES the tree
  (starting the client is not an edit - treating it as one would re-apply every pivot on the first frame). It remembers write time AND
  size, because a same-second save that changes content is exactly what an authoring loop produces; an archive that fails to open
  keeps its old baseline so a save still landing is retried on the next poll. At most a bounded number of individual pivot moves are
  listed per sheet, the rest are still counted (a wholesale re-authored sheet would otherwise hand the bridge a reply thousands of
  rows long). The report is built in `pivot_reload` so the watcher and the bridge command describe a reload identically.


## log observer constraints (filed 2026-09-30, HB-0168 wave 3)

_From `shared/util/log.h`, the hook the bridge folds warnings and errors into its journal through._

- **An observer runs with the logger's own lock RELEASED**, so observing cannot deadlock the logger, but one that logs
  a level it observes still recurses forever: never log from it. It may be called from ANY thread, because any thread
  may log; a single-threaded consumer (the bridge journal is main-thread) stages the line under its own lock and
  drains it where it belongs.
- **Removal is not a barrier.** The observer is invoked with the lock released, so a call already in flight on another
  thread can land just after `set_observer(nullptr, ...)` returns: an observer whose context has a shorter life than
  the process must outlive its own deregistration (clear the observer, then keep the context alive).


## bridge batch 1 (2026-10-05)

_The bridge-side items of HB-0319 / HB-0347 / HB-0236 and the doc gaps of HB-0160 / HB-0182. How to use it: `.claude/docs/agent_bridge_playbook.md`; tool schemas: `src/tools/agent_mcp/README.md`. Batch 2 is the next section._

- **`get_state` carries the world's own keys, flat where a wait needs them.** `spawned`, `sky_time01`, `map {id, name, light, weather}`, `map_id`, `modal_open` and `windows[]` come from the in-world screen (`in_game_screen::agent_state`) and are merged in by `helbreath_game::agent_state_json`; a menu adds none and reads `spawned:false`. `map_id` repeats the map's id at the top level because a `wait_for` state condition reads only top-level keys. Sky time is readable so a warp's time-of-day continuity can be checked without a database read.
- **"What would a click reach" is asked in `handle_event`'s own order, before the click lands.** `agent_front_at` (the bar unless a window sits over it, then the windows, then the world locks: big map, NPC bar, shop, dead) feeds the probe's `front` / `covered_by`, a click reply's `consumed_by`, the `[COVERED by ...]` tag on `hb_widgets` and the `hb_click_widget` refusal, so they cannot disagree. It is asked BEFORE the injection because a click that closes a window would otherwise answer "world". A click taken by anything but the world or a menu also journals `ui.window/click_consumed`, so the answer survives the reply.
- **`self_hides_pick` is unchanged and is no discriminator.** It is true wherever nothing else contests the point, so the probe now always reports `on_self_sprite` (the pixel-accurate hit on the player's art) beside it. That is the pixel hit only; the wider click-on-self box is exposed in batch 2 (`on_self_box`, below).
- **The bridge keeps ONE connection per client** (user decision, 2026-10-05). The client holds a single `m_client`; accepting several was declined. The price is that the `hb_flow.py` CLI and the MCP server cannot share a client, so the rule is "once a client is registered, use the MCP `hb_flow` tool". The registry was made harder to trip over instead: `forget` / `discover` never bring a phantom `c1` back and `register` names whoever holds a port.
- **`hb_wait_for` is ANY-of and stays so** (HB-0160 decision: no ALL mode). Conditions that must all hold are chained as `hb_batch` steps. The trail defaults to the last 10 events (`trail` widens or silences it).
- **The journal vocabulary grew where a test was blind.** `state.entity.motion` (`entity_moved` / `entity_stopped`) split off `state.entity` because a monster field floods it (~60 rows/s measured) and it can now be switched off alone; `state.entity` still selects both by dotted segment. Added `audio.sound/music_start|music_stop {id, reason}`, `state.map/weather_changed` and `window_closed via` = `close` | `dismissed` | `esc` (Close and Esc used to read the same).
- **Screenshots are shaped in the MCP server, not the client.** The client always captures the whole output (HB-0352); `region`, `scale` (Lanczos, per the sharp-scaling rule), `format` and `quality` run in `agent_mcp.py` with Pillow as an OPTIONAL import, so the rest of the server stays stdlib-only and the raw PNG is removed after processing. The software cursor is drawn at the last injected mouse position until the real pointer moves, so a hover cursor can be captured. `hb_batch` returns up to 4 screenshot images.
- **A frame-time recorder reads out through the probe** (HB-0349, `DEF_CLAUDE_TESTING`). `frame_timing` keeps per-section times in a 32768-frame ring; the probe's `frame_times` block reports p50 / p99 / max and the worst frames over a window that opens when the `perf.frame` channel is switched on, and a frame past 20 ms journals `perf.frame/frame_spike`. The MCP drops the block unless asked (`frame_times:true`) because a probe runs many times a run. It exists because the Settings overlay is an EMA of render CPU time and hides spikes.
- **The MCP flows refuse what they cannot honour.** `hb_flow` and `hb_journal_drain` reject an unknown key naming the valid ones (a dropped `args` wrapper used to run a different query silently); `hb_flow` accepts `_` or `-`, is batchable and caches its tile calibration per connection; `click_tile` / `step` judge a walk by progress and refuse a covered target. These are MCP-server and `hb_driver` changes; the client did not move for them.


## bridge batch 2 (2026-10-05)

_Entities, walking, the click-on-self box, the sky override and journal filters (HB-0319 / HB-0347 / HB-0236 / HB-0182 leftovers). Use: `.claude/docs/agent_bridge_playbook/3c-finding-and-reaching-things.md`; schemas: `src/tools/agent_mcp/README.md`._

- **The client says what is where, so the harness stops inferring it.** `entities`, `tile_to_screen`, `walk_to` and `set_time_of_day` are client commands run by the in-world screen (`agent_world`); every one needs the entered world. `hb_click_entity` is NOT a client command: the MCP server resolves the point through `entities`, refuses a blocked one, then sends an ordinary `click` at the window pixel, so an entity click goes through the same path (and the same `consumed_by` and `click_consumed`) as a real one.
- **`entities` judges "can a click reach this" by the real pick.** For each remote entity the client tries points on its drawn silhouette (`agent_aim_at`, spread from the middle outward so a window over the head still finds the legs) and accepts the first that is on screen, not covered (`agent_front_at`), picks that entity and is not hidden by the player's own sprite; otherwise the row carries `blocked_by` (`off_screen`, `no_art`, `missed`, `self`, `entity:<id>`, a window owner or a front kind). `click_action` replays the left-click order (attack, talk, use_object, else pickup / move). It is a prediction, so the harness reports `consumed_by` and the journal beside it. Ground items are listed but never clickable by entity (a pickup is a click on your own sprite while standing on the tile).
- **`walk_to` is the client's own order, not a click.** It runs the same `issue_move_to` a ground click does, after the locks a click meets (dead, a teleport fade, a shop or conversation, casting) reported as errors, so it never silently does nothing; it also clears any queued swing, talk or object use. It exists for tiles no click can reach: off screen, or under the click-on-self box. A route never crosses a teleport but the goal's own cluster (HB-0348: stepping on one always warps); since HB-0765 (2026-10-28) a goal only a teleport leads to is no longer refused, the walk stops at the nearest tile reachable without one (path verdict `teleport_avoided`), and `move_refused` and the `refused` walk reason are retired.
- **Walk events are journalled for every walk, not only the tool's.** One follower (`agent_walk_*`) writes `walk_started` / `walk_arrived` / `walk_stopped {reason}` on `state.player`, with the reason taken from where the walk ended (`new_order`, `blocked`, `interrupted`, `map_changed`, `dead`, `in_range`). A wait matches on `goal_x` / `goal_y` and is registered BEFORE the order, so the previous walk's own end (fired by the very order that replaces it) is not mistaken for this one's. `hb_walk_to wait:true` reports ARRIVED, STOPPED or TIMED OUT as results, never as errors: a stop is a finding.
- **The click-on-self box is exposed because it is wider than the pixel hit.** `pointer_on_self` (one tile wide, 52 px up, or the foot tile) decides a pickup, while `on_self_sprite` is only the pixel hit, so the probe reports `on_self_box` and `self_box` (also in `get_state`). That closes HB-0347 item 2. `hb_flow step` stays a real click; its fallback to `walk_to` was narrowed in batches 3-4 (below).
- **The time-of-day override is client-only** (user decision, 2026-10-05): no packet, no server clock change. It holds the client's `m_sky_time01`, ignores `world_clock` pushes until `"off"` (the next push then snaps to the server instead of easing from the freeze) and shows only on maps whose light follows the cycle. `get_state` carries `sky_time_override` (null while following the server) and `sky_time01`.
- **Journal reads and wait conditions filter on an entity or a message.** `object_id` matches any of `object_id`, `attacker_id`, `target_id`, `caster`, `anchor`; `message_contains` is a substring of the event's `message` string (a packet's message name, a log line's text; batches 3-4 added the `text` string, so chat lines match). Both are text tests on the pre-serialized event data inside the read, so `max` counts only matches and a filter costs no JSON parse. `hb_click_widget` now also journals `ui.window/click_consumed {kind: widget, id}`, so a widget click is visible in the trail like any other consumed click.


## bridge batches 3-4 (2026-10-05)

_Widgets, audio, memory, journal timing and a stricter `step`. Use: `.claude/docs/agent_bridge_playbook/` sidecars `2b-reusable-flows.md`, `3-the-tools.md`, `3b-the-journal.md` and `6-widgets-by-name.md`; schemas: `src/tools/agent_mcp/README.md`. The MCP server now registers 33 tools._

- **Slots and Settings controls are reported by the code that lays them out.** The bag has no fixed grid (each item floats at its own position), so `inventory.slot<i>` is one row per carried item, in the order the owner fed them, bounded by the item's opaque art (the same mask a click's pick resolves against); `character_sheet.slot0..10` are the 11 equip slots in layout order, an empty one reported disabled because it is a drop target and not a source (`value` = the slot's name, `label` = the worn item). Both carry `slot`, `item_id` (absent = empty) and `quantity` (HB-0124). The in-world Settings window (`settings_dialog`) and the front-end screen (`settings_screen`) report the same control objects they draw and hit-test: rows as `settings.<name>`, the Sound rows as `settings.sound_<master|ambiance|effect|music|ui>_volume` / `_enabled`, so a row's rect is its hit rect.
- **A row scrolled out of its window is reported, not dropped.** Each widget has an optional `visible`, reported only when false: `clip_widget_to` tests the row's centre (where a click lands) against the scroll viewport (HB-0158). "The row exists but is out of view" and "the row is missing" are different findings, so `hb_widgets` tags it `[HIDDEN]` and `hb_click_widget` refuses it (`widget is scrolled out of view`) with a hint to scroll first, never a click that lands on something else. Sliders add `track` / `thumb`; dropdowns add `options` / `selected` and, while open, `option_rects` + `option_first`, since the open list takes the next click.
- **`set_audio` is the in-world mute** (`hb_set_audio`). Muting through Settings meant logging out to the front-end screen, which `hb_flow mute` used to do. `set_audio` writes the mixer fields the Settings sliders write and runs the same two callbacks (`apply_audio_settings`, so playing voices adopt the mix now; `persist_sound_settings` only when `persist:true`), on any screen; with no arguments it reads back. `hb_flow mute` / `unmute` use it when logged in (`via: set_audio`) and keep the Settings tick on the main menu.
- **`get_state` carries `audio` and `memory` on every screen.** `audio` is the mixer as `set_audio` names it (`master_muted`, `master`, `music`, `effects`). `memory` is the process's own counters (working set, commit, peak; Windows) and the sizes of the client's caches: the sound clip cache in exact bytes against its 32 MiB budget, the tile-sheet cache and the minimap cache. The MCP folds each into one line (`raw:true` for the JSON) because they are big blocks a state read repeats.
- **The journal got the timing and the failures a map-entry test was blind to.** The login socket is journalled through the same `packet_journal::record` with `socket:"login"`; `net.errors` gained `connect_failed` (world, and login with `socket`) and `request_failed {reason: timeout|dropped, elapsed_ms}`. A world `packet_in` carries `read_us` (the journal clock when the network thread read it) and `read_to_drain_us` (the wait for the frame), so a slow arrival and a slow frame are separable. `ui.screen` has three one-off markers (HB-0159): `screen_active` (the fade-in ended), `first_frame_presented` (the first present after a screen change, stamped by `note_frame_presented` after the present) and `world_ready {map, tile_x, tile_y}` (the end of the first drawn world frame). `time_entry` reports them as milestones with their spans, and its ready marker is `world_ready`.
- **`step` is judged by walk events and falls back less.** A single step is followed by the same `walk_started` / `walk_arrived` / `walk_stopped` follower as any walk (`judged_by: event`; the journal and probe decide only for an older client, and 2 s without progress is a stop with reason `no_progress`), and `player_moved` lands a frame BEFORE `walk_arrived`, so a started walk with no end yet is not judged by the journal. A failed aim now carries a `reason` (`self_box` | `covered` | `other`) and ONLY `self_box` (the tile north, under the click-on-self box) makes `step` fall back to `walk_to` on its own (`via: walk_to`, `click_blocked_reason`). A covered or off-screen tile fails with its reason, so a click test is never silently turned into a walk; `walk_fallback:true` forces the walk and `false` never walks. Aiming starts from `tile_to_screen` (three calls) instead of measuring a pitch with ~40 probes, and falls back to the measurement on a client without it.
- **The `walk_to` flow is retired.** `hb_walk_to` replaces it over MCP (the flow name answers with that pointer); `hb_flow.py walk-to` stays for the CLI.


## bridge leftovers, HB-0361 (2026-10-05)

_Split from HB-0236 / HB-0319; commits 762fea9 (harness half) and fd43c5b (client half). Use: `.claude/docs/agent_bridge_playbook/` sidecars `2-launch-a-client.md`, `2b-reusable-flows.md`, `3-the-tools.md`, `3b-the-journal.md`, `3c-finding-and-reaching-things.md` and `6-widgets-by-name.md`; schemas: `src/tools/agent_mcp/README.md`. The MCP server now registers 34 tools (`hb_cast_at` is the new one)._

- **Harness half, MCP server and `hb_driver` only (no client change).** `hb_flow` `logout` / `switch` take `proof_file` (a path under `working/`), `name` (default: the character being played) and `save_timeout`; one function, `player_db.logout_proof_around`, serves both the CLI and the MCP flow, marks the world log BEFORE the action and checks the path and name before it, so a bad argument never costs a logout. The MCP flow used to return `ok` and write nothing. `hb_wait_for max_events` (1..500, event conditions only) collects N matches oldest first: the client's wait answers the first match at once and the rest are read from the journal after it, so none is lost between calls; a timeout reports `k of N`. `hb_screenshot burst` (2..30) saves every frame, returns at most 4 images and checks the 20 MB cap before the first frame and again after it (N frames of that size must fit). `hb_cast_at` is MCP-side like `hb_click_entity`: it resolves the point through `entities`, drives the spell book to arm, clicks, and reads the cast's journal events, so it adds no client command.
- **The client states what a test used to infer** (`DEF_CLAUDE_TESTING`). `get_state` carries `hp`, `hp_max`, `mp`, `mp_max` and `armed_spell` {id, name, display_id, state armed|released} or null, flat so a state condition reads them (`in_game_screen::agent_armed_spell_json`). `status_icon_bar` journals `status_started` / `status_refreshed` / `status_ended` on `state.player` with `remaining_ms` and `duration_s` - a test used to read the countdown off a tooltip in a screenshot. `in_game_screen::set_pending_object_use` is now the ONE writer of the walk-to-use intent and journals `object_use_pending` / `object_use_pending_cleared {detail}` with the reason it changed (13 sites used to assign the field directly; it was a probe field only).
- **A way back is `npc_dialogue.back`, whatever the node.** The widget ids were minted by position, so an answer node's authored "(back)" choice took `choice0` and `back` did not exist there. `npc_dialogue_bar::is_back_choice` (a branch choice whose target is a talk root) routes every way back to `back` (a second one is `back1`), and `choiceN` counts only real choices. The testing-only helper sits in `DEF_CLAUDE_TESTING`; `is_talk_root` was factored out of `at_talk_root` for it.
- **A flood is folded where it is produced, not filtered afterwards.** `sound_refused out_of_range` is the one refusal a monster field repeats 5-10 times a second; the sound manager keeps one fold per sound id for 1 s, journals the first refusal at once and the rest as one event with `count` and `window_ms`, so no refusal is lost and the journal stays readable. Other refusal reasons are not folded. Measured on elvfarm (id 435: count 3, window 1015 ms); a 40-slime rate was not measured.
- **The loading screen was always reachable; the ticket's premise was wrong.** The bridge starts right after `game.initialize()`, before any loading stage. With `--start-screen loading` the bridge answered during the load (`loading_screen` at t=497 ms, `main_menu` at t=3552 ms); only a start screen other than `loading` runs the stages inside `initialize()`, before the bridge exists. No client change was made.
- **Not shown live.** A LANDED cast: the test kit has no attack spell and a heal on an NPC comes back cancelled (HB-0356). `spell_hit` is covered by the fake-bridge smoke test only.
