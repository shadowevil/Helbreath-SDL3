# player movement, the camera, AOI streaming and pathfinding (DECIDED 2026-06-14; BUILT P0-P7)

_Split out of `.claude/design/decisions/world-objects.md` to keep lookups cheap; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._

_KEPT WHOLE on purpose (reassessed 2026-09-28 at ~26 KB, having grown from ~16 KB by the server batch
G2 code-comment sweep). This is one system, and its design and its shipped state answer the same
questions: "how does re-pathing work" needs the re-path optimization below AND the Controls entry in
the BUILT list; "why did my move get rejected" needs the reject-reason taxonomy AND the movement
budget it protects; "why did I see them vanish" needs the AOI section AND the concealment rules that
ride on it. Every new section added by the sweep extends an existing question rather than opening a
new one, so the growth argues for keeping this whole rather than against it - a reader chasing any one
of those questions still opens exactly one file. Split only if a genuinely separate topic (not an
extension of movement, streaming, teleport-adjacent concealment, or pathing) needs to land here._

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
  position delta is > 2 tiles** (teleport/warp and reject snap-back; the threshold and why are in
  "The render slide" below).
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
  each ~0.5 s decision) -> back to WANDER where it stands (target lost / leashed beyond `leash_radius` / strayed
  too far; the RETURNING state and its A\* back to spawn were removed 2026-10-01, HB-0265 -
  `creatures-and-npcs/creature-movement-fixes.md`). Scales via dormancy culling (only NPCs near a player think), throttled re-path,
  and the node-capped A\*. Generalized `tile_occupied` covers players AND npcs; `stream_to` reconciles
  any subject into a client's interest set.
- **Animation clock.** `entity` carries three clocks (see "The render slide" below); this bullet is the animation one: `m_action_elapsed` and a
  CONTINUOUS `m_anim_elapsed` that advances every tick and resets only on a genuine action change
  (guard `next != m_action || !timing_of(next).loops`). `animation_step()` reads the continuous clock;
  `move_progress()` reads the slide clock. This removed a per-tile-seam frame-0 re-hold (a run hitch).
  Purely cosmetic and shared (the server never calls `animation_step`).

**Movement - current caveats / follow-ups (not blocking).** (STALE, corrected 2026-09-29: creature spawning is enabled - see `creature-spawning.md` - and `entity_stopped` exists for creatures and, via `settle_stopped_players`, for players - see `server-loop-cadence.md`.) NPC spawning was formerly DISABLED to focus on single-player feel; the stopped-remote gap noted here is closed.
Other follow-ups: data-driven NPC authoring in `world.db` + dev waypoint routes; the full tile-claim
contention integration test; the re-path prefix-splice optimization; NPC crowd spacing (combat-era);
running/stamina. Asset note (not a movement bug): a prone "fallen figure" near `default`'s spawn is
GROUND-TILE DECORATION baked into the converted map art (several are scattered across `default`),
tracked as a tile-art question for later.

**`handle_move`'s reject reasons, and the movement budget (server batch G2, 2026-09-28).** Moved verbatim
(condensed) from `world_runtime.cpp`'s `handle_move`/`advance_move_budget`/`tile_occupied` comments by the
2026-09-28 short-comments sweep; this extends the P5 networked-authority summary above with the taxonomy
that grew on top of it.

- **A reject carries a REASON, and the reason decides whether the client may re-path.** Only
  `blocked_entity` and `blocked_terrain` license a re-path (the client learns the tile is taken or blocked
  and routes around it); every other reason is an AUTHORITY correction the client must accept as-is, never
  plan around. The taxonomy, in gate order: `dead` (a killed player is immovable until revive - a
  well-behaved client already locks input while dead; this is the authority against a hacked one);
  `locked` (committed to a teleport tile - fires once the slide finishes, clears on a rejected warp);
  `staggered` (a hit's flinch is playing - its own reason rather than folded into `dead`/`locked`, because a
  stagger clears itself in well under a second and only a client that can tell the reasons apart can choose
  to retry rather than abandon the journey); `bad_facing` (the step and the claimed facing disagree - a
  malformed request, never a re-path target, since there is nothing to route around); `map_unavailable`
  (the session names a map the server does not hold - a server-side fault, not terrain, and previously
  indistinguishable from an unclassified reject); the anti-speedhack floor (`too_fast`); and the tile-claim
  race (`blocked_entity`).
- **Moving cancels an armed cast, and this IS why spells.md 4.35 exists** (spells.md 4.35b). A move request
  during a cast used to reject with `immobile`, rooting the caster with no way out - the user hit this in
  real play. The cancel fires on the request ARRIVING, before the rest of validation, so a step that is
  itself refused further down (bad origin, blocked terrain, a lost tile race) still ends the cast: the
  client abandons its own cast the instant the player asks to move, and a server that kept the cast alive on
  a refused step would be holding a rooted caster the client had already let go of. No mana is refunded
  because none was spent (mana goes at resolution); every observer's rune circle is retracted by
  `spell_cast_cancelled` from inside `cancel_cast`.
- **The movement budget is a TOKEN BUCKET, not a strict minimum gap** - the incident that forced the change
  and the ruling itself are `server-tuning.md`'s ("movement floor is a token bucket"). The bucket refills at
  one second per real second and may bank at most `move_burst_steps` floors ahead of real time; `advance_move_budget`'s
  floor clamp (`now - floor * move_burst_steps`) means idling never banks more than that many steps of
  credit, however long the player stood still - without the clamp, a minute of idle would let a player
  cross a map in one drain. Only an ACCEPTED step charges the budget (mirroring the original's
  `m_bIsMoveBlocked`), so losing a tile race costs nothing and the player may retry immediately. A slowing
  status (`speed_modifier_factor`; 0.667 = acts 50% longer) STRETCHES both the floor and the burst allowance
  by the same factor, which is what "acts slower" means for a player - the server simply admits steps less
  often. The `too_fast` refusal logs every number in the test (the wall-clock gap, the floor) because the
  report that produced this gate could not be diagnosed without them: the log said 588 ms against a 180 ms
  floor, and the only way to see the server's own clock disagreed was to subtract two log timestamps by
  hand.
- **`self_test_move_rate_budget` pins five properties of the bucket, and why each is shaped as it is.** Its floor
  sits below the client's run cadence (0.304 s/tile) ON PURPOSE - that margin is the only thing that lets an
  honest run pass. (1) An honest run is never refused, checked over a LONG walk because the failure it replaces
  was rare (five refusals in 170 steps): a budget leaking a few ms per step would pass a five-step test and
  rubber-band a real player once a minute. (2) The logged burst: a stall bunches steps, exactly
  `move_burst_steps` extra land and the next does not. (3) The anti-cheat half, the reason the gate exists: a
  flooding client is held to the floor's rate over any long window; the head start must not grow. (4) Idling
  banks the allowance and nothing more (without the ceiling a minute of standing still would cross a map in one
  drain - worse than the bug fixed, and invisible, since it fires only after a pause); asserted as a RANGE, not
  an equality, because the last burst step lands on the budget's edge and which side a double falls on is not
  a rule worth pinning. (5) A slowing status stretches the allowance too - it is counted in floors so a slowed
  player is not given a bigger burst than a fast one - checked at speed_scale 1.5 (what a 0.667
  `speed_modifier_factor` composes to).
- **A character out of stamina is forced to walk.** An exhausted (0 SP) player can no longer run, so a
  requested run is silently downgraded to a walk in the authoritative accept - the client mirrors this rule
  in its own prediction, so there is never a run/walk mismatch to reconcile.
- **Running spends stamina and hunger as carried debt, not whole units per tile.** Running (never walking)
  spends a fractional `run_stamina_per_tile` SP per tile, accumulated as a debt so a rate like "1 SP per 2
  tiles" actually lands every other tile rather than rounding away every tile; each SP actually spent nibbles
  hunger by `hunger_percent_per_stamina`, debt-carried the same way. Both rates are `worldserver.json`-tunable
  (`server-tuning.md`'s "halved rate" ruling for the historical values). Debt only accrues while there is SP
  to actually spend, so it can never grow unbounded at 0 SP - which would otherwise drain a later refill (a
  level-up, eating) in a single tile - and a pool that hits exactly 0 drops its leftover fractional debt for
  the same reason. New stamina/hunger are streamed to the owner only when a pool actually changed.
- **A dash is charged to the movement budget like any other tile** (`handle_attack`'s dash branch): the
  lunge moves the player a tile they did not walk, so without this a dash chain would be a speedhack the
  movement gate never sees. It logs its own line for the same reason the too-fast gate does - the dash was
  once suspected of skewing a move-timing measurement because it moved a player a tile and left nothing in
  the log.
- **A summon in the way is told to step aside; the step is still refused** (user, 2026-09-08 - "the classic
  pet bug"). A follower parking in a doorway walls its owner in, and the tempting fix - letting a summon
  share a tile with its summoner - is the wrong half to bend: one body per tile is the invariant the move
  validator, the creature settle test, `tile_occupied`, and the spell step-occupancy rule all rest on. So
  the step is still refused with `blocked_entity` (the one reason the client is licensed to re-path on), and
  the summon is separately told to get out of the way NOW, so the retry a moment later finds the tile free.
  A pet yields to its owner; it does not phase through them.
- **A slain creature's corpse does not hold its tile** (`tile_occupied`, matching the 1999 `m_sDeadOwner`
  behaviour). Without this skip a body held its tile for the whole `corpse_linger` window (1.5 s,
  `melee-combat-core.md`), so killing a monster in a doorway would wall it off exactly as a live creature
  does.
- **A streamed step owes observers a stop.** Once a step goes out to observers, `settle_stopped_players`
  must eventually send a stop once that step's slide finishes and no further step has replaced it - except a
  dead player's pose, which is the dying animation and must never be settled back to a stand.
- **Turning in place is deliberately the thinnest gate list of any accepted request**, because facing gates
  no mechanic on this server (`handle_attack` computes its own facing from the target's tile, reach is
  Chebyshev, and there is no flank/back-attack rule) and `entity::set_direction` only touches the direction
  index - it never restarts an action or its timer, so a turn can neither interrupt an animation nor buy the
  turner anything. It refuses only a malformed byte (0-7 is the whole encoding) and a request for the
  facing the entity already holds (the client's right-hold re-sends every 0.1 s while held, so this dedupes
  a held turn before the no-op reaches any observer). It is deliberately NOT gated on being dead's opposite
  cases - staggered, mid-swing, or moving - because turning changes neither the pose held nor an action's
  cooldown, and gating it on the client's own predicted "stopped" state (which precedes the server's
  `settled_at_seconds` by roughly one network round-trip) would refuse a legitimate turn about half the
  time. `broadcast_facing` sends to OBSERVERS ONLY (no echo to the turner, who already drew its own turn and
  would only be told what it already knows) and a refusal is silent for the same reason - nothing depends on
  it, and the turner's next step's `entity_moved` puts everyone back in step regardless. `save_player` banks
  the facing with no schema change of its own.

## concealment is an AOI question, not a wire flag (server batch G2, 2026-09-28)

_Moved verbatim (condensed) from `world_runtime.cpp`'s `stream_to`/`concealed_from_viewer`/
`refresh_concealment`/`restream_subject`/`announce_leave` comments by the 2026-09-28 short-comments sweep._

**Invisibility is a range test** (spells.md 4.50 item 20). A concealed subject is treated by `stream_to`
exactly as one standing outside the interest radius: the `known` branch sends `entity_vanished` to whoever
was watching, and an enemy who walks up afterwards is never sent anything at all. There is no second code
path and no flag on the wire for a modified client to ignore. The cheap test runs first - `m_concealed_ids`
is empty in every world nobody has cast the spell in, and `stream_to` runs once per (observer, subject) pair
on every step anybody takes.

- **The concealment test uses the SHARED `relationship()`, never a bare faction compare** -
  `concealed_from_viewer` must mean exactly what the nameplate and cursor mean by "enemy", criminal rule 0
  included: a criminal viewer has no friends (so nothing hides from a criminal) and an invisible criminal is
  hidden from everyone. Both fall out of `relationship()` for free and neither would from a faction test.
  The direction is VIEWER -> SUBJECT and is not symmetric: a criminal sees every entity as an enemy without
  every entity seeing the criminal as one, so asking the question the other way round would hide an
  ordinary player from a criminal - the opposite of what the brand costs.
- **The concealment set is updated BEFORE the re-stream**, because `stream_to` reads it: vanishing and
  reappearing is the whole visible behaviour of the spell on an enemy's screen, and doing it here rather
  than at the outcome that applied the status means the expiry sixty seconds later takes the identical code
  path with nothing to keep in step.
- **A subject's statuses follow the appearance message, on the same flush, so an observer who enters range
  mid-buff sees the aura immediately** rather than nothing until the buff expires (which would then read as
  the "empty set" expiry announcement - the worst possible half-truth). Queued for players and creatures
  alike, and only when the subject actually carries something, since the empty case is what a client already
  assumes. Zero wire change: it reuses `entity_status_effects` rather than widening `entity_appeared`,
  exactly as the peace/combat pose reuses `entity_status_changed` for the same reason (`entity_appeared` has
  no room left for the pose).
- **A leaver is GONE, not concealed.** Statuses are never persisted, so a concealed player who logs out and
  back in returns visible; leaving their id in the concealment set would make the streamer keep asking a
  relationship question about an entity that no longer exists. Object ids are never reused within a server
  run, so this is hygiene rather than a correctness fix - "the set only holds live concealed entities" is
  simply a much easier invariant to keep true.
- **Nobody is hidden from themselves**, and the check is not merely defensive: a session never appears in
  its own `known_ids`, but `restream_subject` walks every client and would otherwise ask the relationship
  question of the carrier about themselves.

**Player position persistence (2026-06-14, user).** Previously a character's position was only ever READ
(at preload) and never written, so logging out discarded all movement. The world server now writes a
session's authoritative position - `character_position` row (map_name, x, y, direction keyed by
character_id) - via `save_player(session)`: (1) on disconnect/logout, in `service_clients` right before
the session is erased (covers clean logout AND dropped connections); (2) periodically every
`world_save_interval_seconds` = 240s (players only since 2026-09-30; creatures save on a 300 s map cycle,
HB-0249) (a crash/power-loss safety net; `save_all_players` flushes every
entered session); (3) on clean shutdown (flush all before clearing sessions). `save_player` snapshots
the live `session.entity` and persists the durable fields; as the entity gains stats/HP/inventory those
persist from the same point (the "snapshot the whole instance, save what's necessary" intent). Verified
end-to-end against the live server: a character at (134,37) walked 8 east and logged out -> stored
position became (142,37) -> re-entering spawned at (142,37). Note: this also resolves a brand-new
character's (-1,-1) "use initial spawn" sentinel into the real resolved tile on its first logout.

**`save_player` also persists death state and PvP identity (server batch G2, 2026-09-28).** Moved verbatim
(condensed) from `world_runtime.cpp`.

- **A DEAD player is never persisted as a death state** (user rule) - `save_player` writes the state the
  player will revive INTO (full hp at the faction-home town spawn), so the next login loads them alive at
  home; this is the auto-revive for a player who logged out or disconnected while dead. A live player
  persists its real position and hp. An unresolvable home falls through to full hp at the player's current
  tile - still a valid LIVE state, just not relocated home (`resolve_spawn` logs the reason).
- **The PvP identity is written back alongside the vital pools, and this closed a real gap**:
  `handle_world_enter` has always LOADED `engagement` and the criminal count and put them on the wire, but
  nothing ever WROTE them, so a change made in-world (a criminal brand, an engagement flip) lived only until
  the session ended. The pools are always written as numbers - NULL is only ever the fresh-character state,
  and a saved session is never fresh.

## The render slide, the clocks and the pathfinder (filed 2026-09-30)

_What `entity.h`, `direction.h` and `pathfinding.h` carried before the comments were cut._

- **Three clocks, not two** (`entity`). `m_slide_elapsed` / `m_slide_duration` are the render slide, which belongs to the
  STEP and not to the action: only `start_move`, `slide_to`, `glide_to` and `start_lunge` restart it, so an action change
  mid-step (the flinch on being hit, a stop commanded mid-tile) snaps the ANIMATION but never the position - the sprite
  keeps gliding into the tile it is logically on; only `set_tile` (warp, spawn, the authoritative snap-back of a rejected
  step) ends a slide outright. `m_action_elapsed` is the action's own clock and drives one-shot completion.
  `m_anim_elapsed` is the animation phase, continuous within an action and reset only by a real change to a one-shot (the
  1999 client's global frame counter), so a looping walk or run flows across tile seams.
- **Every host of the state machine must call `advance()`**: nothing ticks itself. The client drives it from its frame
  loop, the server from `world_runtime::advance_entities()` on the 20 tps tick. It was written as a guarantee before the
  server made one such call, and the resulting fault was hunted on the client first: with no clock `m_action_finished` is
  false for ever, every gate keyed on it stays shut (`player::can_start` refused every change once dying was set, pinning a
  resurrected player in the dying action and zeroing the wire's `running` flag), and the render clock never moves, so
  `is_sliding()` reads true and `move_progress()` 0.0 for the rest of that entity's life. (The history is in
  `entity-kinds-and-art.md`; this is the symptom list a new host inherits.)
- **A slide continues from where the entity is DRAWN**, never from the logical tile, so back-to-back steps never pop the
  sprite forward first: the origin is fractional tile units (`slide_position_x/y`), and `slide_to` is the path that most
  often begins a slide while the previous one is still on screen, since a remote's steps arrive on network cadence.
  `glide_to` is the small rubber-band a rejected step produces - it corrects the logical tile but glides there from the
  drawn position over its duration, leaving action and facing untouched (`set_tile` is the teleport and would snap the
  sprite mid-stride for a half-tile correction, which read as a bug rather than a stumble).
- **Snap vs glide, and catch-up** (`begin_slide`, `slide_snap_distance_tiles` = 2.0). Distance is CHEBYSHEV from the drawn position to the destination, so
  one 8-way step is exactly 1.0 straight or diagonal; past 2.0 (the nominal tile plus one whole tile of accumulated lag)
  the gap is a burst of buffered steps, a teleport or a desync, and gliding it would read as the sprite flying across the
  map, so it snaps. Below that the slide keeps its NOMINAL duration however far it must travel, so a late entity moves
  proportionally faster and drains the backlog instead of accumulating it (steps arriving every f of a step-time settle at
  1/f tiles per slide; the excess is absorbed by the first slide allowed to run whole); 2.0 is therefore also the speed cap,
  twice the gait.
- **A dash (lunge)** is one tile travelled WHILE swinging (`start_lunge`): like `start_move` it jumps the logical tile and
  begins the slide, but plays the attack action, and `m_lunging` makes the renderer pace the slide off the swing's frames
  (an eased frame phase, `camera.cpp`) even though an attack is not a moving action; the flag clears on the next
  `start_action`. Ending the swing ends the dash, so the remaining slide is resolved onto the destination tile rather than
  handed to the linear clock, which sits at a different point on that curve; a step commanded mid-dash therefore seeds from
  slightly BEHIND the drawn sprite, never ahead. `hold_action_frame` dwells the current action on one frame for extra
  periods (the dash holds its down-strike so the hit reads), cleared by the next `start_action` and counted by
  `action_duration`.
- **`swap_action`** changes the action index WITHOUT resetting either clock, for actions sharing identical timing (the
  peace and combat stance variants); the caller guarantees the timing matches, so a mid-slide stance toggle neither
  restarts the tile's slide nor snaps the gait. `is_running()` is true only for a kind with a separate run gait
  (`run_action() != walk_action()`), so a generic entity reusing the index the player uses for run never reports running.
- **`direction_to` is cardinal-biased** (aiming a facing at a distant cursor): a direction goes diagonal only when the minor
  axis exceeds HALF the dominant one, so N/E/S/W own about a 53 degree wedge and the diagonals about 37 (an even split
  would compare against tan 22.5 degrees), the feel wanted for a tile game. `direction_from_delta` is the exact-step form for
  walking a path (each axis by sign, a pathfinder step is always to an 8-neighbour): `direction_to` would snap a diagonal
  step to a cardinal. A zero delta returns south in both; callers keep the current facing instead.
- **The pathfinder** (`shared/game/pathfinding.h`): 8-connected A* with the octile heuristic, integer costs 10 / 14, and
  FAITHFUL corner-cutting - a diagonal step does not need its two orthogonal neighbours open (the 1999 movement let
  characters slip past wall corners). The result is the tiles to STEP THROUGH, excluding the start and ending at the goal;
  with `allow_partial` and an unreachable goal it ends at the reachable tile nearest it; empty when already there or no
  first step exists. The start tile is always treated as standable (the entity is there) whatever the oracle says. The
  passability oracle is injected: the client backs it with the static map (in bounds, not blocked, not water - our
  deviation) plus known dynamic blocks, the server with authoritative occupancy, so prediction and validation cannot hold
  different reachability models.
- **Two stores, one search (2026-10-01, HB-0266).** `find_path` is one templated core over the place it keeps a
  tile's cost and parent. The plain overload hashes them and allocates per call; the overload taking a caller-owned
  `path_scratch` keeps them in arrays indexed by tile, where "noted in THIS search" is a stamp compared with a
  counter, so starting a search clears nothing. Both expand the same nodes in the same order and return the same
  path, node count and budget verdict (`self_test_path_search_identity` compares them pair for pair on real maps).
  The scratch is the caller's - no global, so the client can hold its own - and is not safe to share between threads.
  `path_search_cost` reports the nodes expanded and whether the budget was spent. `region_map` labels a map's
  connected walkable regions with the same step rule (8 neighbours, corners cut), built once for a static oracle:
  `unreachable(start, goal)` is true only when no path can exist, which is what lets a caller skip or shorten a
  search that would otherwise spend its whole budget proving it.
