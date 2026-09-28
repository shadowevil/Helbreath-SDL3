# player movement, the camera, AOI streaming and pathfinding (DECIDED 2026-06-14; BUILT P0-P7)

_Split out of `.claude/design/decisions/world-objects.md` to keep lookups cheap; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._

_KEPT WHOLE on purpose (~16 KB). This is one system, and its design and its shipped state answer
the same questions: "how does re-pathing work" needs the re-path optimization below AND the
Controls entry in the BUILT list. Splitting design from implementation would make one question span
two files._

**Player movement design (DECIDED 2026-06-14; analysis in working/reference/analysis/movement.md).** Faithful to the
1999 model but smooth. Settled choices:
- **Server stays per-step authoritative** with per-tile ownership (replicate the original `m_sOwner`):
  validates one 1-tile step at a time against its own stored position; the client's pathfinder is only a
  CLIENT-SIDE PLANNER that produces the step stream - the server never sees a path.
- **Client-side A\* pathfinding** (octile heuristic, 8-connected, integer 10/14 costs) with a node-budget
  cap. **Path-to-nearest-reachable:** if the clicked tile is unreachable/blocked, return the path to the
  closest explored tile to the goal (lowest h in the closed set) and stop there - never reject outright.
  A\* routes AROUND dynamic obstacles (objects/entities fed into its blocked set); this is the explicit
  fix for the old greedy-stepping bug (got stuck when the direct step was blocked).
- **Walkability = in-bounds AND not blocked AND NOT WATER.** *Deviation from the original*, which did not
  block water server-side; we block it (maps generally border water anyway). Both pathing and movement
  treat water as impassable.
- **Corner-cutting: FAITHFUL** - diagonal moves do not check the two orthogonal corner tiles (matches the
  original; allows cutting past wall corners).
- **Optimistic prediction** with the original's in-flight window (<=6 commands, re-issue at 5). On REJECT:
  snap predicted->server-confirmed tile, learn the blocking tile, re-path. **Snap (do not lerp) when the
  position delta is > 1 tile** (teleport/warp and reject snap-back).
- **Re-path triggers (all three):** (1) PROACTIVE - re-validate the remaining path against known occupancy
  each step and re-path before ever requesting a tile we know is blocked; (2) REACTIVE - on a server
  REJECT for an obstacle we did not know about; (3) PERIODIC - while the mouse is held, re-path ~every 1 s
  for continuous movement + map scroll toward the cursor.
- **Re-path optimization (prefix reuse):** do NOT recompute from scratch each periodic tick. (a) If the
  goal is unchanged and the remaining path is still valid, skip the re-path entirely (just keep
  following). (b) For continuous mouse-held movement (a direction/cursor-offset chase, so the goal keeps
  extending in the same direction), keep the still-valid remaining prefix and run A\* only from its tail
  to the new goal, then splice. (c) ALWAYS cheaply re-validate the reused prefix against current occupancy
  first (O(path length)) - on the first now-blocked tile, full re-path from there (preserves obstacle
  avoidance). (d) Dog-leg guard: only splice when the new goal is "ahead" of the old path end (within a
  small cone/distance); otherwise full re-path. Debug build asserts spliced-path == full-recompute to
  catch dog-legs/staleness. Formal incremental replanners (D\* Lite / LPA\*) are noted but rejected as
  overkill at our scale (a full A\* to a nearby goal is already sub-ms).
- **Smooth presentation** (replacing the original's 4px/frame quantized slide): logical tile = destination
  immediately (tile-true logic), render position = `lerp(from_tile, to_tile, move_progress)` driven by the
  action clock + `interpolation_alpha`, sampled every display frame; animation FRAME stays quantized to
  the authentic period; camera centers on the interpolated player position. Target cadence 0.544 s/tile
  walk, 0.304 s/tile run (already encoded in `entity_action.h`).
- **Debug path visualization (DEF_CLAUDE_TESTING):** planned path = light green, tile currently sliding
  into = darker green, requested-but-unconfirmed (predicted in-flight) = light red, server-confirmed =
  yellow. Lets us watch the predict->request->confirm pipeline per step.
- **TODO - deferred until multi-entity exists (do not forget):** the dynamic tile-claim / occupancy race
  layer (server occupancy broadcasts feeding the client's dynamic blocked set; full contention handling -
  two movers one tile, stale occupancy, swap/follow stalls) can only be EXERCISED once remote entities +
  server occupancy broadcasts exist (later movement phase). The model is designed now and the client/
  server hooks will be SCAFFOLDED with TODO markers; the first movement milestone is single-player over
  the static map (pathfind + walk + debug viz). Flagged here so the race layer is not forgotten.

**Camera (DECIDED 2026-06-14).** A single client-side `camera` object owns the **view origin** and the
**world<->screen transform** (`world_to_screen`/`screen_to_world`, centralizing what is currently inline
in `in_game_screen::draw_map`); it has a **follow target** that is normally the local player but can
attach to ANY entity or a free position (`follow(entity&)` / `set_free_position(...)`), with eased
follow + a snap-not-lerp guard on >1-tile jumps. A camera is a VIEWER, not a per-entity property (no
camera-per-entity). The camera dictates **client rendering** always; it dictates **server streaming**
only for trusted roles - see below.

**Area-of-interest / entity streaming (DECIDED 2026-06-14).** The server keeps a per-connection
**interest center** that drives which entities/objects it streams. For normal players it is **locked to
the player's authoritative character position** (anti-maphack; a client-controlled streaming region
would be a wallhack). For **flagged admin/developer accounts** the interest center may be opened up to
follow an arbitrary camera position/entity (server-gated by role). The client camera free-looks only
within the margin already streamed. Scaffold the role-gated hook now; the observer mode lands with admin
tooling.

**Shared pathfinding (DECIDED 2026-06-14).** A\* lives in `shared/game` (octile, 8-connected, faithful
corner-cutting, path-to-nearest-reachable, node-budget cap), parameterized by an injected **passability
provider** so the server feeds authoritative tile-occupancy and the client feeds static map + known
broadcasts - same algorithm, different data. A shared greedy `next_step_toward` helper sits alongside it.
The move-state machine is already shared (`entity`). (The 1999 original used different code per side;
we share for client/server consistency.)

**NPC AI (DECIDED 2026-06-14): full pathfinding, NOT dumb** (overrides the 1999 greedy-step model;
entities are not dumb). Server-authoritative, data-driven per NPC type/spawn in `world.db`. Params:
spawn point, spawn range, wander range, aggro range, chase-from-spawn (leash) range, move speed/cooldown,
targeting rules, dev-defined waypoint route (later). Behavior state machine (server): idle-wander (random
A\* paths within wander range of spawn) -> acquire target (nearest valid hostile in aggro range) -> chase
(full A\* toward the target, throttled/cached re-path) -> leash/return (drop target + path back to spawn
when the target exceeds chase range or the NPC strays too far) -> waypoint patrol (later). Targeting
system: acquire/hold a target now; the full threat/aggro table arrives with combat. Scales to ~2k smart
NPCs/map via the shared pathfinder + perf techniques: cached/throttled re-path (path-once-follow-many,
re-path only on block or interval), capped A\*, per-tick time-slice of A\* queries, and dormancy culling
(only NPCs near a player tick their AI). This is the Phase 7 NPC-AI track, built on the movement
foundation (Phases 0-6).

**Movement - BUILT (P0-P7).** The phased plan (Part A P0-P3, Part B P4, Part C P5, Part D P6-P7)
is complete and verified - solo phases by driving the client directly, networked phases via the
server harness (`move_protocol_verify.ps1`, `move_two_clients_verify.ps1`, `move_npc_verify.ps1`).
Current state, by layer:

- **Interpolation + tile-true logic.** The main loop computes `interpolation_alpha` and plumbs it to
  screens via `screen_context`; sim-tick constants live in `screen.h` (one source of truth). A move
  sets the destination tile immediately (tile-true); the slide is render-only.
- **Direction + entity slide** (`shared/game/direction.h`, `entity`): 8-way enum (0-7 clockwise,
  south=4 default facing), `direction_delta` / `direction_from_delta` / cardinal-biased
  `direction_to`; `entity` has `start_move` / `slide_to` / `is_moving` / `move_progress` + a slide
  origin (`from_tile_x/y`). (The old `direction()` getter was renamed `facing()`.)
- **Camera** (`src/client/camera.{h,cpp}`) owns the world<->screen transform (`origin_x/y` for
  seam-free tile blits, `to_screen` / `to_world`) and the follow target (`follow(entity&)` /
  `set_free_position` / `pan_free`). FEEL (user, authentic): follow is **hard-lock** - the player
  stays dead-center while the world slides; the eased follow + a >1.5-tile snap guard are retained
  ONLY for the detached debug free-cam (`c` toggles, arrows pan, DEF_CLAUDE_TESTING). The shared
  `entity_render_center` keeps camera and entity draw in agreement and returns the tile position
  directly when not moving (the stop-backtrack fix - previously a stop re-slid a tile over the stand
  clock, a visible bounce).
- **Shared A\* pathfinding** (`shared/game/pathfinding.{h,cpp}`): an injected `passability` oracle +
  `find_path` (8-connected, octile heuristic, integer 10/14 costs, FAITHFUL corner-cutting,
  node-budget cap, path-to-nearest when the goal is unreachable) + greedy `next_step_toward`.
  **Walkability = in-bounds AND not blocked AND NOT water** - a deliberate deviation from the original
  (which did not block water). A shared `map_data::is_passable` is used identically by the client
  pathfinder/prediction and the server validation, so reachability can never disagree.
- **Controls.** Left-click -> A\* path -> walk one tile per slide; left-hold re-paths toward the
  cursor each ~1s (skips when the goal tile is unchanged; the prefix-splice optimization is still
  deferred); proactive re-validate re-paths when the next tile turns unwalkable. **Authentic
  right-click:** the right button does NOT turn the character mid-move - while moving, a held right
  button STOPS the walk at the next tile boundary (a held left button cannot override the stop);
  facing changes only at rest (then right-click/hold turns to face the cursor, cardinal-biased,
  ~100ms throttle). **Running** (original hotkeys): HOLD SHIFT runs, CTRL+R toggles; the effective run
  state is sampled only when a step starts (no sub-tile toggle); SHIFT is polled each frame
  (`window::current_modifiers` -> `game::set_input_modifiers` -> `screen_context`). Run uses
  `entity_action::run` (0.304 s/tile) vs walk_peace (0.544). Debug path overlay (`p`): planned tiles
  light green, the tile being entered darker green.
- **Networked, server-authoritative (P5).** Protocol: `move_request` (sequence, from, to, direction,
  running), `move_confirm`, `move_reject` (snap-back to the authoritative tile/facing).
  `world_runtime::handle_move` validates origin-matches-authoritative, single-tile adjacency,
  facing-matches-delta, destination passable, an anti-speedhack floor (0.18 s, below the run cadence),
  and tile occupancy, then confirms or rejects with its tile. The client predicts optimistically, caps
  unconfirmed steps at 6 (the in-flight window), retires on confirm, and on reject SNAPS (not lerps) to
  the authoritative tile. (Networked tests must run in REAL TIME - a faster-than-wall-clock sim trips
  the anti-speedhack floor.)
- **Remote entities + AOI + tile-claim (P6).** Protocol: `entity_appeared` / `entity_moved` /
  `entity_vanished`. The server keeps a per-connection interest set; the interest CENTER is locked to
  the player's own authoritative position (anti-maphack; a role-gated open center for admin/observer is
  the documented future hook) with a 20-tile Chebyshev radius (past the 14-tile client render margin).
  `broadcast_move` reconciles other sessions per accepted step; tile-claim rejects a step onto a tile
  another entity occupies (first mover wins). The client drives remote entities through the same
  move-state machine (`slide_to`), so they slide as smoothly as the local player. (P6 implemented the
  tile-claim + broadcast hooks; the two-mover collision branch is code-verified but not independently
  integration-tested - a deterministic headless race is impractical.)
- **Server NPC AI (P7, server-only)** (`src/server/npc.h` + `world_runtime`): NPCs broadcast
  through the same entity messages clients already render. State machine: WANDER (random reachable tile
  within `wander_radius` via shared A\*) -> acquire nearest player in `aggro_radius` -> CHASE (re-path
  each ~0.5 s decision) -> RETURNING (target lost / leashed beyond `leash_radius` / strayed too far ->
  A\* back to spawn). Scales via dormancy culling (only NPCs near a player think), throttled re-path,
  and the node-capped A\*. Generalized `tile_occupied` covers players AND npcs; `stream_to` reconciles
  any subject into a client's interest set.
- **Animation clock.** `entity` carries two clocks: `m_action_elapsed` (per-step slide) and a
  CONTINUOUS `m_anim_elapsed` that advances every tick and resets only on a genuine action change
  (guard `next != m_action || !timing_of(next).loops`). `animation_step()` reads the continuous clock;
  `move_progress()` reads the per-step one. This removed a per-tile-seam frame-0 re-hold (a run hitch).
  Purely cosmetic and shared (the server never calls `animation_step`).

**Movement - current caveats / follow-ups (not blocking).** NPC spawning is **currently DISABLED**
(the `spawn_npcs()` call in `world_runtime::run` is commented out) to focus on single-player feel -
the AI is intact and re-enables in one line. Before NPCs / other players return, fix the **stopped
remote entity** that keeps looping its walk animation (the entity stream has no "stopped" signal yet).
Other follow-ups: data-driven NPC authoring in `world.db` + dev waypoint routes; the full tile-claim
contention integration test; the re-path prefix-splice optimization; NPC crowd spacing (combat-era);
running/stamina. Asset note (not a movement bug): a prone "fallen figure" near `default`'s spawn is
GROUND-TILE DECORATION baked into the converted map art (several are scattered across `default`),
tracked as a tile-art question for later.

**Player position persistence (2026-06-14, user).** Previously a character's position was only ever READ
(at preload) and never written, so logging out discarded all movement. The world server now writes a
session's authoritative position - `character_position` row (map_name, x, y, direction keyed by
character_id) - via `save_player(session)`: (1) on disconnect/logout, in `service_clients` right before
the session is erased (covers clean logout AND dropped connections); (2) periodically every
`world_save_interval_seconds` = 240s (a crash/power-loss safety net; `save_all_players` flushes every
entered session); (3) on clean shutdown (flush all before clearing sessions). `save_player` snapshots
the live `session.entity` and persists the durable fields; as the entity gains stats/HP/inventory those
persist from the same point (the "snapshot the whole instance, save what's necessary" intent). Verified
end-to-end against the live server: a character at (134,37) walked 8 east and logged out -> stored
position became (142,37) -> re-entering spawned at (142,37). Note: this also resolves a brand-new
character's (-1,-1) "use initial spawn" sentinel into the real resolved tile on its first logout.
