## Creatures keep acting after you walk away, and the world saves them in small steps

### Server (login/world)

**Fixed**
- A creature no longer freezes mid-action the instant its player leaves range (HB-0248).
- A crowd of creatures woken by one step no longer all decide on one tick: each first decision is spread over the next decision interval (57 ms Debug hitch measured before the spread).
- `kill_creature` on an already-dead creature no longer repeats its bookkeeping.

**Added**
- `creature_activity` (`src/server/creature_activity.*`): awake, corpse and summon id lists, a per-map roster and awake-since-last-save set keyed by integer map id, and the save cycle scheduler.
- Creature map save cycle (HB-0249): 300 s (`save_cycle_seconds`), one map per step, interval derived from the live map count; a map with nothing awake since its last step is skipped unscanned; each map is its own `creature map save (map N)` unit.
- One save gate (`take_creature_save`) shared by the sleep save, the map step and shutdown, with per-creature and per-map last-synced times in memory.
- Summons follow their owner across maps (`bring_summons` from `perform_warp`).
- `world: sim report` line every 60 s (`sim_report_seconds` in `worldserver.json`, 0 turns it off) and a `world: creature save cycle` line per cycle.
- Debug-only `--npc-activation-radius <tiles>` world-server argument, for measurement.
- Self-tests `self_test_creature_activity` and `self_test_creature_save_cycle` (27 checks).

**Changed**
- Activation radius is `aoi_radius_tiles` x 150% = 30 tiles (was `aoi_radius_tiles + 4`).
- A creature wakes on a player step, arrival or in-place resurrection inside the radius, or on being struck, afflicted or hunted; it sleeps only when settled and 60 s (`sleep_grace_seconds`) have passed with no player in range, with one save.
- `tick_npcs`, `advance_entities`, the status sweep and reaping walk the awake, corpse and summon lists, not `m_npcs`; respawn uses a per-spawn head count kept at spawn and death.
- Idle sim tick, mean: Debug 5.32 ms to 0.05 ms, Release 0.65 ms to 0.006 ms; one player on the 660-creature map: Release 0.77 ms to 0.14 ms with 91 awake.
- `find_npc` is a hash lookup; reaping removes by swap-and-pop; tile occupancy, `npc_at`, `nearest_hostile_npc`, spell tile occupants and player-to-creature streaming walk one map's roster.
- Creatures and sessions carry `map_id`; the tick resolves map data by id (`npc::map_name` remains for the name-keyed callers).
- The periodic 240 s world save is players only; `--resave-creatures` forces whole-map units per step and at shutdown (worst tick 95.9 ms to 10.1 ms, largest unit 4,709 to 660 rows).

**Removed**
- The per-tick `nearest_player` dormancy scan over every creature.
- The 240 s whole-world creature scan in the periodic save.

### Project

**Changed**
- Coding standards: a constant used by one function lives inside that function (`formatting-and-naming.md`, user ruling 2026-09-30).
- `creature-spawning.md`, `movement-and-pathfinding.md` and `network-dual-connection.md` describe the awake list, the sleep rule and the 300 s map save cycle.

Summary: Creature simulation moved from a per-tick radius scan to an awake list with a settle-and-grace sleep rule, and creature saves moved from a 240 s world scan to a 300 s per-map cycle sharing one save gate. (2026-09-30)
