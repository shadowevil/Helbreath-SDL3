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
- **Capabilities**: framebuffer screenshots to PNG (`hb_screenshot`, auto-saved under `build/screenshots`);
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
  fade is in flight, cursor shown, the tracked mouse position, the character identity (present only when a screen is playing
  one, so a menu client is visibly a menu client rather than one with an empty name) and the font-cache dump (a size cache can
  only be checked by looking at what is in it).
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
