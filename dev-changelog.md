## Creatures keep acting after you walk away, arriving players get a moment of safety, and the world saves creatures in small steps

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
- Arrival grace (HB-0151): a player entering the world or changing map cannot be acquired, chased, struck, afflicted or ticked for `arrival_grace_seconds` (10 s) or until their first input; a same-map warp grants none; server-only, no packet change.
- `self_test_arrival_grace`: the window bounds, corpse and cleared cases, and which messages end the grace.
- `parse_combat_config` warns on every unknown `combat` key with its dotted path, via `unknown_combat_keys` (HB-0147).
- `self_test_combat_config`: `parse_combat_config(default_config()["combat"])` equals the seeded defaults and carries no unknown key (HB-0148).
- `map_service::load` recomputes each active map's content hash and refuses the boot on a mismatch with its header (HB-0240).

**Changed**
- Activation radius is `aoi_radius_tiles` x 150% = 30 tiles (was `aoi_radius_tiles + 4`).
- A creature wakes on a player step, arrival or in-place resurrection inside the radius, or on being struck, afflicted or hunted; it sleeps only when settled and 60 s (`sleep_grace_seconds`) have passed with no player in range, with one save.
- `tick_npcs`, `advance_entities`, the status sweep and reaping walk the awake, corpse and summon lists, not `m_npcs`; respawn uses a per-spawn head count kept at spawn and death.
- Idle sim tick, mean: Debug 5.32 ms to 0.05 ms, Release 0.65 ms to 0.006 ms; one player on the 660-creature map: Release 0.77 ms to 0.14 ms with 91 awake.
- `find_npc` is a hash lookup; reaping removes by swap-and-pop; tile occupancy, `npc_at`, `nearest_hostile_npc`, spell tile occupants and player-to-creature streaming walk one map's roster.
- Creatures and sessions carry `map_id`; the tick resolves map data by id (`npc::map_name` remains for the name-keyed callers).
- The periodic 240 s world save is players only; `--resave-creatures` forces whole-map units per step and at shutdown (worst tick 95.9 ms to 10.1 ms, largest unit 4,709 to 660 rows).
- Wire member `world_enter_response::str_damage_bonus_bp` renamed `str_damage_bonus_per_mille`; byte layout unchanged, matched by the client in the same change set (HB-0117).
- 39 log and self-test strings name `hb_world` or `legacy world NNNN` instead of `world.db` (HB-0235).
- `shared/game` frame timing uses `units::milliseconds_per_second` (HB-0239).
- The combat config structs and `pvp_rules` gained defaulted `operator==`.

**Removed**
- The per-tick `nearest_player` dormancy scan over every creature.
- The 240 s whole-world creature scan in the periodic save.
- `tile_registry` and `object_registry` classes, their four files and project entries (HB-0110).
- `faction_count`, `holiday_count` and `game::ms_per_second`, none of which had a reader (HB-0150, HB-0239).

### Client

**Changed**
- Ten client files include `shared/game/tile_geometry.h` instead of `tile_registry.h` / `object_registry.h`, with the standard headers those had supplied by accident now included directly (HB-0109).
- The client's `str_damage_bonus_bp` members are `str_damage_bonus_per_mille` and `basis_points_per_unit` is `per_mille_per_unit`, matching the renamed wire member (HB-0117).

### Project

**Changed**
- Coding standards: a constant used by one function lives inside that function (`formatting-and-naming.md`, user ruling 2026-09-30).
- `creature-spawning.md`, `movement-and-pathfinding.md` and `network-dual-connection.md` describe the awake list, the sleep rule and the 300 s map save cycle.

Summary: Creature simulation moved from a per-tick radius scan to an awake list with a settle-and-grace sleep rule, creature saves moved to a 300 s per-map cycle with one save gate, arriving players get a 10 s server-side grace, and dead shared registries and constants were retired. (2026-10-01)
