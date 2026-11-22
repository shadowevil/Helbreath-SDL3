# agent bridge playbook sect. 3 - the tools (47)

*Part of [`agent_bridge_playbook.md`](../agent_bridge_playbook.md) (the index). Read before calling a bridge tool you have not used this session, or when a tool's reply looks wrong. Section numbers cited inside are the playbook's (the index maps each to its file).*

`hb_ping`, `hb_self_tests` (runs the client self-tests on demand, once in the world, after every client build;
they no longer run at world entry - user decision 2026-11-22), `hb_get_state {verbose?,raw?}`, `hb_probe {x,y,space?,full?,frame_times?}`, `hb_widgets`,
`hb_screenshot {name?,path?,region?,scale?,format?,quality?,inline?}`, `hb_mouse_move {x,y,space?}`,
`hb_click {x,y,space?,button?,right?,shift?,ctrl?}`, `hb_click_widget {id,button?,right?,shift?,ctrl?}`,
`hb_mouse_down` / `hb_mouse_up` (same arguments as `hb_click`; `button` is `left` (default), `right` or `middle`,
`right:true` still means right, and the two disagreeing is refused - HB-0625, so a middle-hold such as the level-up
window's repeat is testable), `hb_key {name,shift?,ctrl?,repeat?}`, `hb_modifiers {shift?,ctrl?,alt?}`,
`hb_text {value}`, `hb_set_text {value}`, `hb_wheel {x,y,space?,notches}`, `hb_wait {ms}`,
`hb_kill_player`, plus `hb_wait_for`, `hb_batch`, `hb_flow` (sect. 2b), the journal tools (sect. 3b), the world
tools `hb_entities`, `hb_click_entity`, `hb_tile_to_screen`, `hb_walk_to`, `hb_set_time_of_day`, `hb_set_god` and `hb_cast_at` (sect. 3c),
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
  in the reply, never assume the interval. That holds for FULL-WINDOW frames only: region crops measured 115-250 ms
  apart (HB-0720). A burst into an existing `name` writes `_1` copies; an explicit `path` reuses (replaces) its
  `_01.._NN` files. A cap refusal now lists who holds the folder (each subfolder, the loose files, size and age):
  give every agent its own subfolder with `path:"<role>/<name>.png"` so it prunes only its own. A held `.raw_*`
  file (Windows: the client worker, a scanner) is retried for about a second before it fails.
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
- **`hb_press_bench {display_id?, live_path?}`** (HB-0748) builds a creature's last-death-frame grass press for all 8
  directions (or every creature) and reports the build time per shape by silhouette size, old brute force vs the
  distance transform, with their max difference. `live_path:"old"|"new"` switches the live world between the pre-fix
  corpse press and the fixed one, for an in-game A/B in one build. Needs no spawns. Schema in the README.
- **`hb_path_bench {fixture?, repeats?, raw?}`** (HB-0398) times the click-to-move pathfinder candidates on the LIVE
  map from the player's tile: a short and a long walk, an unreachable click and a click on a creature, each under
  A* (shipped), A* flat and Jump Point Search, pre-check off then on. The reply is a table (first ms = cold scratch,
  warm median ms, nodes, tiles scanned, steps, cost, verdict) plus the rows whose path cost or end differs from the
  shipped A* (the correctness check). `fixture` (inside the repo; scratch goes in `.claude/scratch/<role>/<task>/`)
  also saves the timed map for `path_bench.exe --fixture` to replay in Release. The client's frame is held while it
  runs (seconds in Debug). Each real click also journals `state.player path_planned`, and `hb_get_state`'s `path`
  object holds the Debug tab's picks and the last 16 requests. A session whose MCP host predates the tool runs the
  same command as `python src/tools/agent_mcp/hb_flow.py path-bench --port N [--fixture .claude/scratch/...] [--repeats N]`.
- **`hb_inject {type, ...}`** (HB-0395) dispatches server messages built by the client's own serializers as if the
  world socket had read them, for content nothing in play sends yet: `script_strings {rows:[{id,text}]}` (the whole
  table), `entity_subtitle_changed {object_id, slot, subtitle_id, colour?:[r,g,b]}`, `script_text {string_id,
  audience:"notify"|"announce"}`, and `raw {id, payload?}` - a u16 message id (`protocol.h` `message_id`; 512 is
  `entity_motion_bundle`) then the body as hex, two digits a byte, fed through the same pump unchecked, so a malformed
  message (a count of 0, a trailing byte) can be tested. Replies `{type, queued}`; the messages run on the next pump.
  Batchable.
- **`hb_set_text`** clears then types - use it, not `hb_text`, for a field that may be prefilled.
- **`hb_probe`** is your friend in-world (see sect. 4). Its reply is COMPACT by default; `full:true`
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

## Gotchas

*Moved here from sect. 7 (HB-0703): the state, modifier, drag, screenshot and batch gotchas.*

- **`hb_get_state` carries the world's own keys, but no positions or creatures.** Everywhere: `screen`,
  `transitioning`, `cursor_visible`, `mouse_x/y`, `latch_*`, `server_ping_ms` (in-world), `frame_rendered`. In
  the world also `character`, `object_id`, `spawned` (the first world frame has run - wait for it before a
  probe), `sky_time01`, `sky_time_override` (null unless `hb_set_time_of_day` froze it), `self_box`, `map {id,
  name, light, weather}` plus the flat `map_id` (a `wait_for` state condition reads
  only top-level keys), `hp` / `hp_max` / `mp` / `mp_max` and `armed_spell` (HB-0361, in the entered world only; flat, so
  `{"state":"hp","equals":..}` works; `armed_spell` is `{id, name, display_id, state: armed|released}` or null once the
  cast resolves - measured defense_shield armed, null after the resolve, mp 82 -> 63), `modal_open` and `windows[]` (`{name, modal, x, y, w, h}`, back to front); a menu has
  `spawned:false` and none of those. `audio` and `memory` are on every screen (sect. 3). The font-cache fields are gone. Creatures and ground items are
  `hb_entities`, a tile's pixel `hb_tile_to_screen`, and what is under one point `hb_probe`. `hb_probe` only returns world detail IN THE WORLD - the in-game
  screen is the only one that implements it, so probing a menu returns an empty `detail` (only `frame_times`
  comes back). Its fields are nested under `detail`, and are conditional: `on_stance_button` appears only when
  `on_hud`, `world_tile`/`entity_id` only when not, and `creature_id` only when the pick is a creature.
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
- **A drag is `hb_mouse_down` -> `hb_mouse_move` -> `hb_mouse_up`, in ONE `hb_batch`.** `click` still
  injects move + button-down + button-up atomically, so it can never express a drag; the two halves
  are their own commands (`mouse_down` / `mouse_up` on the wire, same `x,y,space,right,shift,ctrl`).
  Batch the whole gesture: between two tool calls the client sits holding the button, and a release
  that never arrives leaves the next test driving a client mid-drag. Nothing tracks the button on the
  bridge side - the screens hold that state, exactly as they do for a real mouse - so an unmatched
  `mouse_down` is YOUR unmatched press to release. This is what makes the drag-only surfaces
  reachable: the chat resize grip (drag the corner, watch the clamps), and the BAG window's item
  tooltip, which `inventory_dialog.cpp::render_cursor_overlay` draws only while `m_drag_row_id != 0`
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
- **Two back-to-back `hb_click` steps in ONE `hb_batch` register as a double-click.** There is no
  double-click action and none is needed - that is how a potion gets used. Undocumented until
  2026-09-06; it works, and it is the only way to express one.
- **`hb_batch` has a 180 s sequence budget.** A batch of 20 x `hb_wait 10000` aborted at step 18 with
  `sequence exceeded its 180s budget`, leaving the client partway through the sequence. Batching long
  waits to sit out a regen window does not work; break it into several batches.
- **Tool arguments the harness calls out as "wrong name" (HB-0718).** `hb_set_time_of_day {t01}`, `hb_set_audio
  {master_muted, master, music, effects, persist}`, `hb_clients` takes no `client`, the `enter` flow takes `name`.
  `hb_walk_to {wait:true}` that times out now CANCELS the walk (a walk to the tile the player stands on, reported as
  `walk cancelled at (x,y)`); `cancel_on_timeout:false` lets it run on. `hb_probe {frame_times:true, sections:["render"]}`
  keeps only the named sections of the frame-time report (about 15 KB whole); `from_ms` / `to_ms` windows the report.
- **Bridge additions of HB-0718 (second pass).** NEW MCP TOOLS (an agent session must RESTART to see them):
  `hb_close_window {name}` (a registry name from `hb_get_state` `windows`, `minimap`, or `all`; replies what it closed); the minimap closes through a bridge-only override, so the saved settings never change,
  `hb_drag_slot {from, to_x+to_y | to_widget, steps?}` (presses on the item's art, see sect. 6) and
  `hb_send_chat {value, open?, submit?}` (opens the chat box with Enter when `open:true`, CLEARS it, types, Enter;
  `hb_text` on an open box APPENDS to whatever it holds). All three are batchable. `hb_get_state` and `hb_probe` carry
  `player_facing` (0-7, 0 north, clockwise) and `player_facing_name`. `hb_cast_at {wait:false}` clicks the aim and
  returns at once so a screenshot burst can catch the charge; read the outcome from the journal afterwards.
  `chat_command_reply` journal events carry `text`, the reply as shown (resolved), beside `code`.
  **`hb_batch` refuses a step with fields at its top level** (`{"tool":"hb_click","x":1,"y":2}`): they used to be
  dropped and the click went to (0,0). Put them under `"arguments"`.
- **A NEW MCP tool is not usable until the agent session restarts**: the tool list is fixed when the session
  starts, and a freshly added tool (`hb_set_god` was the case) is not batchable until its name is in `BATCH_ALLOWED`.
  A bot test agent needs `hb_set_god` in its own tool list; the PM can call it for the agent meanwhile.
- **`/to` whisper syntax**: `/to <name>` takes the NAME ALONE (more words are refused) and puts the input line into
  the whisper channel ("To <name>"); the next chat line typed is the whisper. Type `/to Name`, Enter, then the text,
  Enter; the lines come back on `chat.message` as `chat_send` / `chat_line`.
