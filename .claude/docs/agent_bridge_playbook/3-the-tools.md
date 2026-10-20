# agent bridge playbook sect. 3 - the tools (36)

*Part of [`agent_bridge_playbook.md`](../agent_bridge_playbook.md) (the index). Read before calling a bridge tool you have not used this session, or when a tool's reply looks wrong. Section numbers cited inside ("sect. 2b") are the playbook's; the index maps each to its file.*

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
