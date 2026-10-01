# creature / npc: loading, wander/presence, attack range, and the real per-map spawns

_Split out of `.claude/design/decisions/creatures-and-npcs.md` to keep lookups cheap; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`. The canonical combat plan is `.claude/design/combat_design.md`._

**Phases 1-2 BUILT + verified (2026-06-16).** `creature_service` loads the 100-creature roster +
active spawns from world.db; `world_runtime::spawn_npcs` resumes `spawned_creatures` from gamedata
then tops each spawn up to its limit, rolling hp/mp/defense with `hb::shared::util::rng` (an
`mt19937_64` wrapper - not PCG/xoshiro; quality is ample and it is in the stdlib) and persisting each
on spawn. The `npc` struct (still named so) carries the instance combat state; a dedicated
`creature_instance` type is deferred until combat needs it. Wire: `entity_appeared` gained
`entity_kind` (`player`/`creature`) + `display_id`; the client store is polymorphic
(`unordered_map<id, {unique_ptr<entity>, is_creature}>`, built via `make_entity`, drawn by
`creature_renderer`). Movement: `tick_npcs` wanders/chases with the shared A*; a step GLIDES one tile
over the walk-animation duration then RESTS on the tile for the creature's `move_delay_ms` before the
next step (so motion reads as deliberate hops, per-creature paced). The rest needed a stop signal in
the stream: new `entity_stopped` message + `entity::start_rest()` - the server emits it when a glide
finishes (and on idle/blocked), the client returns the remote to its rest pose, fixing the
"moonwalk-in-place" gap that had NPCs disabled. Verified by `move_npc_verify.ps1` (8 spawned, aggro +
chase fired, ~per-tile moves and matching stops) and `client_enter_verify.ps1` (screenshot).
Adjusted from the plan in `creature-data-and-plan.md`: creature guid range is `0x20000000+` (not `0x10000000`), still disjoint
from players (`1+`) and objects (`0x40000000+`).

**Wander/presence polish + review (2026-06-16).** The wander loop is now: move along the path one tile at
a time (each step = a walk-slide GLIDE + an on-tile REST), and when the path finishes roll a 25% chance
to STAY PUT (idle one rest, re-roll) vs path to a new goal - so roaming is unhurried, not constant. Every
action is paced by the creature's own delay, which IS `creatures.move_delay_ms` read verbatim (the "make
it 25% slower" tuning lives in the seed generator's authored values, NOT a code scale - user's call: the
data is the source of truth). `entity_stopped` now fires at each glide-end (and on idle/blocked), so a
remote leaves its walk animation during the rest. One rng (`m_roll`) for all creature randomness (stats,
spawn tiles, wander goals, stay rolls). An adversarial review (3 lenses) caught + fixed a real bug: a
creature whose home anchor is unreachable was trapped in `returning` forever (never re-wandered/re-aggroed)
- now an empty return path settles it back to wandering. (The `returning` state itself was removed 2026-10-01,
HB-0265: there is no walk home - `creature-movement-fixes.md`.) Also: `step_pause` is floored at one server tick
(a rest shorter than the tick can't be represented - sim-time validity, not tuning); a creature going
dormant mid-glide settles its pose to rest. **Debug aid:** a `DEF_CLAUDE_TESTING`-only
`creature_spawn_region` stream (sent per map on enter/warp, debug servers only) lets the client tint each
spawn's home tile and outline its roam rectangle in the `h` tile-tint overlay - to check spawn placement
against the terrain (the gap that hid the Amphis spawn on blocked tiles).

**Attack range (2026-06-16).** Added `creatures.attack_range` (world.db, from the original NPC.cfg
`AttkRange` column: 1 = melee/adjacent, more = reach/ranged - Skeleton 2, Beholder 4, Liche 5, Dark-Elf
8, ...). The chase AI now CLOSES ONLY to within `attack_range` of the target (`decide_npc`: hold + clear
the path when `chebyshev(here, target) <= attack_radius`) instead of always pressing onto the target's
tile - so reach/ranged creatures stop back and melee holds adjacent; combat strikes from there in phase 4.
Client click-to-move also became entity-aware the same day: the pathfinder oracle + the per-step
re-validate treat tiles occupied by other entities as blocked (the set of streamed-entity tiles), so the
client routes AROUND creatures/players and never plans a step the server rejects as occupied (clicking an
occupied tile walks adjacent via the partial path).

**Phase 3 - real per-map spawns (BUILT 2026-06-16).** The world is populated from the original HGServer
`MAPDATA/<map>.txt` directives, translated by `gen_creature_spawns_seed.ps1` into `0010_seed_creature_spawns.sql`
(0009 is now the roster only; the test spawns were removed):
- `spot-mob-generator` (Type 1, rectangular roam) -> a SIMPLE spawn (one creature by display_id = MobType-10,
  its rect, MaxMobs cap). Type 2 (waypoint, fightzones) skipped. 212 emitted.
- `random-mob-generator = 1 <tier>` -> a MULTI spawn (`multi_creature` = 1) over a large roam rect, whose
  creature is weight-rolled per instance from `creature_spawn_members`. **We deliberately ignore the
  original's runtime tier SWITCH (user's call)** and instead author an explicit, level-appropriate pool per
  tier as DATA (the map's original tier 1-21 is just the hint); modern + hand-tunable. 24 emitted.
- `npc = <Name> <MoveType> <wp1..wp10> <prefix>` (named shop/hall/warehouse keepers - Howard, Tom, William,
  Kennedy, ShopKeeper-W, Gandlf, Gail) -> a SIMPLE spawn with spawn_limit 1 (one respawning keeper, 30s), pinned
  to the NPC's FIRST waypoint (`waypoint = Num X Y` in the same map). Resolved by `c.display_name = <Name>`
  (each named NPC is a unique roster entry). All 22 directives sit on active interior maps (shops/halls/
  warehouses), so all 22 spawn. Their roster art (display_id = type-10: shopkeeper_woman 5, gandalf 9, howard 10,
  guard 11, tom 14, william 15, kennedy 16, gail 80; all `npc_humanoid`) was already converted. These NPCs are
  STATIONARY (gen_creatures_seed gives `npc_humanoid` wander 0, so they hold their post) and passive (no chase).
  MoveType-1 waypoint PATROL is not modelled (waypoints are near-identical anyway); the original's shop/dialogue
  behaviour is future. Active spawns 232 -> 254.
- Resolution is at apply time via `INSERT..SELECT` joining maps x creatures, so unknown types and inactive
  maps insert nothing; multi members are guarded by `EXISTS` the parent spawn. ALL spawns carry an explicit
  id from one counter (auto-numbering collided once an explicit-id multi row bumped sqlite's rowid counter).
- **Scale: ~4638 creatures spawn at boot** (all active maps' zones at capacity - authentic to the original's
  per-zone caps). Eager all-maps spawn + full persistence; the per-tick dormancy cull keeps the sim cheap
  (only creatures near a player are stepped). Lazy per-map spawning (spawn a map only when a player is on it)
  is the documented optimization if the boot/persist cost or the O(creatures x players) dormancy scan bites.
- **Superseded 2026-09-30 (HB-0248, HB-0249; user design):** the per-tick dormancy scan is gone. A creature
  wakes when a player comes within 1.5x the view range (30 tiles), or when it is struck, afflicted or hunted;
  it stays awake until it is settled (no target, not moving, no timed status) and 60 s have passed with no
  player in range, then is saved once and sleeps. The tick walks the awake list only (`creature_activity`).
  Creature saves cycle the maps over 300 s, one map per step, skipping maps with nothing awake since their
  last step; the sleep save and the map step share one gate, so an unchanged creature is written once.
  Respawn timers and corpse reaping run on their own clock. Summons are always awake and follow their owner
  across maps. Measured idle sim tick: Debug 5.3 ms -> 0.05 ms, Release 0.65 ms -> 0.006 ms.

## spawn and resume rationale (server batch G3b, 2026-09-28)

- **Faction and keeper flag are mirrored onto the shared entity in `init_npc_from_template`**, the one path
  spawn AND resume share - `relationship()` reads them on both sides. A missed mirror in the resume path once
  streamed every creature as a traveler; one shared path is what stops resume drifting from fresh spawn.
- **A deactivated spawn (or a template `creature_service` refused) drops out of the live set but keeps its row**,
  so reactivating resumes it; a spawn or template REMOVED from world.db never reaches that code (the boot
  reference sweep already deleted the row - `reference-sweep.md`).
- **When the spawn rectangle AND the anchor are blocked, `pick_spawn_tile` searches outward, nearest ring first**,
  so a fixed-post NPC whose exact waypoint is an object (the wizard pinned to his desk) stands on the open tile
  in front of the post instead of failing to spawn at all.

**One `init_npc_from_template` for both spawn paths (server batch G4, 2026-09-28).** The template-derived fields
(including mirroring team + keeper flag onto the shared entity) are set in one place for a fresh roll and a
persisted resume, so the two paths cannot drift - a missed entity-faction mirror in the resume path was a real
bug. The caller fills only the path-specific state (rolled vs persisted stats, home tile, entity id/tile/facing).
