# creature / npc: loading, wander/presence, attack range, and the real per-map spawns

_Split out of `.claude/design/decisions/creatures-and-npcs.md` to keep lookups cheap; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`. The canonical combat plan is `.claude/design/combat_design.md`._

**Phases 1-2 BUILT + verified (2026-06-16).** `creature_service` loads the 100-creature roster +
active spawns from world.db; `world_runtime::spawn_npcs` resumes `spawned_creatures` from gamedata
then tops each spawn up to its limit, rolling hp/mp/defense with `hb::shared::util::rng` (an
`mt19937_64` wrapper - not PCG/xoshiro; quality is ample and it is in the stdlib) and persisting each
on spawn. The `npc` struct (still named so) carries the instance combat state; a dedicated
`creature_instance` type is deferred until combat needs it. (Since HB-0268 a resumed creature is rolled onto a
fresh tile of its spawner's area: below.) Wire: `entity_appeared` gained
`entity_kind` (`player`/`creature`) + `display_id`; the client store is polymorphic
(`unordered_map<id, {unique_ptr<entity>, is_creature}>`, built via `make_entity`, drawn by
`creature_renderer`). Movement: `tick_npcs` wanders/chases with the shared A*; a step GLIDES one tile
over the walk-animation duration then RESTS on the tile for the creature's `move_delay_ms` before the
next step (so motion reads as deliberate hops, per-creature paced). The rest needed a stop signal in
the stream: new `entity_stopped` message + `entity::start_rest()` - the server emits it when a glide
finishes (and on idle/blocked), the client returns the remote to its rest pose, fixing the
"moonwalk-in-place" gap that had NPCs disabled. Verified by `move_npc_verify.ps1` (8 spawned, aggro +
chase fired, ~per-tile moves and matching stops) and `client_enter_verify.ps1` (screenshot).
Adjusted from the plan in `creature-data-and-plan.md`: creature ucid range is `0x20000000+` (not `0x10000000`), still disjoint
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
- **Respawn is map-gated; fresh and boot creatures get an active window (user design, 2026-10-07, HB-0390).**
  User: "Spawns should work map wide if a player is in the map. Movement/frozen should happen only if seen or
  loaded by a player. So when the mob spawns, it should be active for the 60s window or kept active if in view."
  And: "On bootup - all maps should be active for 60s to spawn creatures" ... "Then fallback to their frozen state".
  Why, in the user's words: "the idea behind this is to prime the servers on cold boot ... then drop back down to
  per player active map... then drop down to only "update" entities where a player might see them (30 tile range)
  so we aren't updating entities that no one cares about. However, we still want that 60s before frozen window to
  allow them to naturally move ... Once spawned, they should have 60s to move about." So "seen" is the 30-tile range.
  - A spawn refills only while an entered player is on its map, anywhere on the map; on an empty map no countdown
    starts and a running one keeps its time. This replaces "respawn runs on its own clock" above.
  - A respawned creature is awake for `creatures.spawn_active_seconds` (60) whether seen or not, then sleeps by the
    rule above (no player within 30 tiles for `sleep_grace_seconds`). Before this a creature born more than 30 tiles
    from every player stood frozen on its birth tile, which read as "not spawning".
  - For `creatures.boot_spawn_window_seconds` (180 since 2026-10-08) after boot every map respawns and every creature is awake; when
    the window closes, unseen ones on empty maps sleep, with no window of their own past it.
  - Measured 2026-10-07: 255 spawns on 61 maps, about 20 creatures each at `respawn_delay_ms` 2000 + 0-3 s jitter,
    so an emptied spawn of 20 refills in about 50-110 s; `creatures.respawn_rate_factor` tunes that rate.
  - "Seen" is the 30-tile activation range, and the 60 s sleep grace stays (user, 2026-10-07). Self-test:
    `world_runtime::self_test_map_respawn`. Map-bound "random spawns" (town critters) are HB-0391.

**A boot spawns every saved creature again (user, 2026-10-01, HB-0268).** User: "On server restarts the spawn point
should be randomly generated again when placing each creature, basically a fake 'spawn' unless that is not
possible", and, on creatures standing somewhere else after a restart: "This is actually beneficial because it gives
the world a lively feel". The boot resume used to put a creature back on its saved tile AND make that tile its
spawn point, so a wander patch drifted with every restart and a guard saved mid-chase got a new post.
- **The placement.** For each `spawned_creatures` row `world_runtime::pick_boot_tile` asks `pick_spawn_tile` - the
  roll a new spawn uses, with its rules: 12 random tiles of the spawner's rectangle, passable and held by no other
  body (the tile index, so no two creatures share a tile), then the spawner's anchor, then the rings around it out
  to 4 tiles. `resume_creature` puts the creature there and that tile is its spawn point. Ucid, spawner, template,
  rolled max HP / max MP / defense and the saved HP / MP are kept. The saved x,y place nothing.
- **Facing.** A spawner with a pinned facing applies it, as a fresh spawn does; any other creature keeps its saved
  facing (a fresh spawn's is random anyway).
- **A zero-size spawner is its anchor**, so a creature posted there lands on its post however far off it was
  saved; if another body holds the anchor it lands on the nearest ring tile. (No seeded spawner is zero-size: all
  255 have a rectangle, so a guard's post is rolled inside it at every boot, as at a fresh spawn.)
- **No free tile.** Where the roll finds nothing a fresh spawn is simply not made. A saved creature exists, so it
  keeps its SAVED tile when that is passable and free (`boot_tile_source::saved`); when that is held too it is left
  out of this boot with a warning, its row kept for the next one (`left_out`). Measured on the seeded world: 1 to 3
  creatures per boot keep their saved tile (spawner 98 on `dglv3`, a 210x210 rectangle of mostly wall whose anchor
  128,128 has no walkable tile within 4), none left out.
- **A creature whose spawner or template is gone or inactive** is skipped and its row kept, as before; a creature
  whose map is not loaded keeps its saved tile, as before. Summons have no row and are not involved.
- **The row.** `npc::saved` still says what the row holds, so a re-placed creature is stale by the tile it moved,
  and `creature_activity::list_for_save` puts it on its map's next save step though it is asleep. Nothing is
  written at boot: the 300 s save cycle writes the rows map by map. Measured (Debug, throwaway pair, 4709 rows):
  4678 rows queued over the first cycle in 39 map steps, the largest unit 659 rows, the worst step 10.27 ms on the
  tick, each unit landed 7 to 41 ms after it was queued. A shutdown inside that first cycle writes what is left as
  one unit: 4392 rows, 78.5 ms on the tick, landed in 174 ms. No schema change.
- **The creature rng is seeded at boot.** `world_runtime::m_roll` was never seeded, so every boot rolled the same
  sequence: with the placement alone a second restart put 4706 of 4709 creatures on the tiles the first had rolled
  (21 rows stale, then 1). `run` now seeds it from `std::random_device` before the population is built, which also
  ends every boot rolling the same stats, wander goals and damage in the same order. A self-test rig never calls
  `run`, so the tests keep their fixed sequences.
- **Boot time** (Debug, from "game port listening" to the population line, 4709 rows): 102 and 96 ms before, 125,
  113 and 117 ms after; the tile rolls are 14 to 17 ms of that. The self-test places the whole seeded world from
  rows saved on their spawners' anchors in about 85 ms, 10 ms of it the rolls (its `boot placement` line).
- Pinned by `self_test_boot_placement`.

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
