## Creatures keep acting after you walk away, arriving players get a moment of safety, and the world saves creatures in small steps

### SQL

**Fixed**
- The refused-migration log line no longer prints doubled parentheses around "not on disk".
- Sky checkpoint repeats send 4 commands with no PREPARE or CLOSE (was 5.3-5.4 on average), equal to hand-prepared statements; a PREPARE remains only the first time a row count is sent (HB-0257).

**Added**
- A data migration a database has recorded but no file names is refused at boot, by id, before anything runs (HB-0143; Schemata `refuse_missing` with the superseded files as `known_ids`), and the refusal lists every recorded migration with no file and the build that applied it.
- Facade self-test checks that a multi-row write is kept prepared by its shape and reused on repeat (HB-0245).

**Changed**
- Schemata re-vendored at `v0.1.0-rc.15` (`c008a826`), headers and Debug / Release archives; `external/schemata/refresh.md` records the pin, hashes and procedure (HB-0250).
- Multi-row writes are cut by Schemata's default (4,096 parameters a statement) and kept prepared by shape: the 100-row world save went from 6 wire commands a batch to 3 (Release median 106 ms to 43 ms for 47 batches; raw MySQL 38 ms).
- Single-row `upsert` is one Execute a call instead of four commands (Release median 262 ms to 92 ms per 1,000; raw 81 ms).
- The statement cache stays at 256 per connection, with its sizing evidence in `connection.h`.
- First rc.15 boot re-read each dev schema once and applied nothing; model fingerprints are now world `4eb3e75c35c4f54a`, player `4a99d7bf0ef3a7a4`, gamedata `222c837a67d901fd`.
- `stage/server/db/world/data/README.md` states that a data migration file is never deleted or renamed, superseded ones included.
- Statement cache resized for Schemata rc.16: 352 statements (128 kept row counts + 4 varying write shapes x 24 chunk statements + 128 own texts), `max_partial_bulk_statements` 128, as named constants in `connection.h` (HB-0257).
- Cached-statement idle limit 300 s to 4 h: at 300 s a sky row count's statement was closed before the count recurred (PREPARE on 0.72-0.88 of checkpoints, CLOSE on 0.52-0.62).

**Removed**
- The facade's own `bulk_rows_per_statement = 500` cut.

### Server (login/world)

**Fixed**
- A creature no longer freezes mid-action the instant its player leaves range (HB-0248).
- A crowd of creatures woken by one step no longer all decide on one tick: each first decision is spread over the next decision interval (57 ms Debug hitch measured before the spread).
- `kill_creature` on an already-dead creature no longer repeats its bookkeeping.
- The arrival grace log line says whether the grace had expired before the input that cleared it, and by how long.
- A blow that lands on a player is logged (`damage: player ...`, debug); a creature's hit used to leave no line (HB-0255).
- `npc::attack_delay_ms` comment said "minimum time between strikes"; it is the longest rest (HB-0258).
- HB-0253: an `hb_world` content edit reached clients within 60 s while the world server computed with its boot copy until restart; the server now reloads first and pushes after.
- `creature_service::load` did not clear its multi-spawn member pools, so a second load would have appended to them.
- A creature struck from beyond its chase distance no longer drops the attacker at the next decision and stands taking every blow (HB-0273).
- A posted creature whose post is occupied no longer stays leash-pulled forever or re-plans the same blocked path every step delay (HB-0274).
- A concealed, arriving or non-hostile nearer candidate no longer hides a valid farther one; a concealed creature is refused at acquisition instead of taken and dropped (HB-0267).
- The creature rng was never seeded, so every boot rolled the same sequence (4706 of 4709 creatures landed on the same tiles on a second restart); `run()` seeds it from `std::random_device`.
- A guard saved off its post no longer gets a new post from its saved tile, and wander patches no longer drift across restarts (HB-0268).
- A refused first world-link connect no longer logs `[ERROR] connect failed (winsock error 0)`: the login server's link reports one warning and retries, so the boot and migration verify scripts pass on a loaded machine; a failed connect reports its real reason from `SO_ERROR` (HB-0281).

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
- `world: sim report` names how many maps hold awake creatures and the busiest map's id and awake count; `map service` logs the number of maps whose content hash verified; each creature sleep save logs the creature ids it wrote, capped at 16 (debug).
- `world_runtime::creature_swing_rest_seconds` (static, no change in result) and `self_test_creature_swing_rest`: the slime range of 1.4 to 2.1 s, every variance roll, the 0.6 s floor and the slowing-status stretch.
- `content_reload`: per-catalog fingerprints over the `hb_world` tables each service reads, a reader-side build of fresh catalogs for the groups that moved (items, creatures, spells with statuses, dialogue, shops, spell shops), and a tick-side apply that swaps, refreshes live copies, then swaps and pushes the cache.
- `load_report` on every catalog service: a reload carrying a new dropped, skipped or clamped row, or a failed read, is refused with one ERROR line and its cache resources withheld; both sides keep the old data until the next check.
- Live-copy refresh after a swap: creature template fields with rolled pools clamped, re-announce of creatures whose visible fields changed, ground item display id and name, held item maximum durability, worn gear re-broadcast, known-spell pruning, and closing of open shop, spell shop and dialogue windows.
- Self-tests `self_test_content_refresh` and `self_test_content_reload` (28 checks) and a `content: <trigger> check` log line per sweep.
- `combat.creature_min_sight_range_tiles` (default 4): the least aggro radius an aggressive creature gets, applied in `apply_creature_template` at spawn, boot resume and content reload (HB-0265).
- `world: sim report` carries per-part creature AI cost: target search, path search (max, nodes, budget hits, unreachable goals) and occupancy (HB-0265).
- `tile_index`: per-map 8x8-cell occupancy of players and live creatures, kept current through `world_runtime::sync_tile` at every tile, map or presence change (HB-0266).
- `path_scratch` and `region_map` in `shared/game/pathfinding`: a `find_path` overload on caller-owned storage, and a map's connected walkable regions built once at boot (HB-0266).
- Self-tests for the sight floor, targeting on a real `world_runtime`, the chase re-plan rule, path search identity and a creature AI bench; a Debug server checks the tile index against a full scan once per sim report.
- `creatures.chase_distance` -1 (`creature_template::chase_unlimited`) means no leash: `judge_leash` never reports the target beyond it or the creature strayed, at the chase-drop and at acquisition (HB-0271).
- A leash-pulled creature evades harm from a striker farther than `chase_distance` from its own spawn tile (`within_spawn_leash`, `strike_evaded`) on melee, casts, fields and status ticks; struck from inside it, it takes the blow and retaliates from a fresh contact point (HB-0272).
- Wire: `attack_event.hit` 2 = `attack_hit_evaded` (with named 0/1 constants) and `spell_hit_result::evaded` = 3; no packet size change (HB-0272).
- `npc::post_stand` and a timed retry of a held post, `combat.creature_post_retry_seconds` (default 30), with settle and back-on-post debug lines (HB-0274).
- Self-tests `self_test_leash_reach`, `self_test_acquisition_filters` and `self_test_posted_creature`; a debug line when a creature turns on its attacker.
- `world: boot placement` log line, chase give-up counts on the sim report, and self-tests `self_test_chase_give_up` and `self_test_boot_placement`.
- Chase give-up: a chasing creature the terrain offers no path to its target (`world_runtime::terrain_offers_path`, the last chase search's verdict) gives up after `combat.creature_chase_give_up_seconds` (10) as `gave_up`; the clock resets when a path reappears and pauses while rooted; a creature blocked only by bodies never gives up (HB-0278).
- The given-up target is not acquired again for `combat.creature_give_up_ignore_seconds` (30); a give-up outside the wander range is a leash pull whose ignore ends on arrival home, one inside it serves the full time; a blow from that target is never ignored (HB-0278).
- `tcp_socket::connect_failure()`, the `connect_failure_report` policy and `link_outage`: the world link logs one warning per outage, one error after 12 s down, and `world link: up after N s down` (HB-0281).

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
- A lone creature overwrite is a one-row upsert, the same statement a run uses, so a missing row is put back whether the save was alone or not; measured equal to the UPDATE it replaces (Release median about 0.2 ms a statement either way).
- An overwrite with no shape is refused as invalid.
- Sim report line reads "awake now (peak N since the last report)"; the peak is tracked per tick and reset at each report.
- Standards sweep (HB-0243): the 39 file-scope constants in server and shared `.cpp` files moved to their users - 25 into the one function that uses each, 1 into its class, 9 into the owning header; no value or type changed (391 `constexpr` declarations compared before and after).
- Ten types moved out of shared `.cpp` files into their headers; the pathfinding and map-file ones gained `path_` and `map_` prefixes.
- `protocol.cpp`'s two anonymous namespaces are one, every remaining shared anonymous namespace carries a one-line reason, and the logger's five file-local helpers are private static members of `hb::log`.
- `long` / `std::lround` replaced by `std::int64_t` / `std::llround` in the `world_enter_response` clamps; six comments cut to two lines.
- The cache sweep's reader job builds client blobs first and server catalogs after; the idle check runs 20 more statements a minute on the reader (Release about +3 to +6 ms, Debug about +17 ms) and costs the tick nothing more.
- The cache sweep and reload members moved from `world_runtime.cpp` to `world_runtime_content.cpp` (MSVC C1128 section limit in Debug).
- Sky checkpoint is the clock update plus one multi-row upsert of only the maps whose sky changed, in one transaction: 82 wire commands per checkpoint became 5 and Debug executed time 19.2 ms became 1.8 ms (HB-0259).
- `write_unit::on_refused` lets a unit react to a refused write; a refused sky checkpoint re-reads `hb_world.maps` and drops missing maps with a warning instead of failing every checkpoint (HB-0259).
- A dropped chase wanders from where the creature stands; only a creature with wander off walks back to its spawn tile, as an ordinary wander that still acquires (HB-0265).
- Chase-drop and acquisition share one leash test (`judge_leash`), so a target past the leash is never re-acquired (HB-0265).
- `tile_occupied`, `nearest_player`, `nearest_hostile_npc` and the activation check read the tile index instead of scanning every session and creature; Debug bench on middleland: target search 1759-1889 ms to 93-115 ms, occupancy 1157-1239 ms to 9-12 ms (HB-0266).
- A chase plans a path only when its target's tile changed, its path ran out somewhere new, or a step was blocked; a wander goal in another region is skipped and a chase toward an unreachable target searches 2000 nodes instead of 20000 (icebound Debug bench path search 3590-3871 ms to 241-307 ms) (HB-0266).
- `creature_service::load` treats `chase_distance` below -1 as a data fault: clamps to the default 12 and reports it, so a live reload carrying it is refused (HB-0271).
- The creature chase leash is measured from the point of contact (`npc::chase_contact`, its tile when it took the target) instead of the spawn tile; `world_runtime::take_target` is the single path that sets a creature's target (HB-0272).
- A chase dropped by the leash outside the wander range sets `npc::leash_pulled`: no acquisition until back within `wander_radius` of the spawn tile, or on it when wander is off (HB-0272).
- Every chase drop logs one debug line with its reason, tile, anchor and leash, replacing the concealment-only line.
- `judge_leash` measures only the creature's own distance from its point of contact (`leash_measure::creature`), so a chase ends at `chase_distance` + 1 tiles, logged `strayed`; a pet leashed to its summoner keeps the target half (HB-0273).
- Acquisition takes the nearest candidate that passes every filter (`player_is_prey` / `creature_is_prey` inside `tile_index::nearest`), players and creatures together, a player winning a tie; about 5% on the target search in the Debug bench (HB-0267).
- A posted creature's walk home is `return_to_post`; beside a held post counts as returned in `leash_return_done` (HB-0274).
- Boot resume rolls each saved creature onto a fresh tile of its spawner's area with `pick_spawn_tile`, and that tile is its spawn point; guid, stats and saved pools are kept, nothing is written at boot and the 300 s save cycle rewrites the stale rows (boot 102 to 117 ms in Debug, rolls 14-17 ms) (HB-0268).

**Removed**
- The per-tick `nearest_player` dormancy scan over every creature.
- The 240 s whole-world creature scan in the periodic save.
- `tile_registry` and `object_registry` classes, their four files and project entries (HB-0110).
- `faction_count`, `holiday_count` and `game::ms_per_second`, none of which had a reader (HB-0150, HB-0239).
- `spell_service` no longer checks for columns the model declares: the "has no 'X' column" boot warnings, their fallback reads, `named_columns::has` and `persists_through_death_world_schema` (HB-0252).
- `mysql_persistence_backend::execute_overwrite`.
- The anonymous namespaces in `entity.cpp`, `connection.cpp` and `map_repository.cpp`.
- `npc::ai_state::returning` and `summon_chase_leashed` (HB-0265).
- `nearest_player` / `nearest_hostile_npc` and their unfiltered scan twins, replaced by the filtered prey lookups (HB-0267).

### Client

**Added**
- An evaded blow floats a localized "Evade" word (`spell.hit.evaded` in `general.hba: data/lang.json`) over the struck entity for melee and spells, shown to every observer, at most one live per target (`mark_evaded`, `spawn_evade_word`) (HB-0272).
- Agent journal: `visual.damage` gains `evade_word` (`target`, `source`, `shown`) and `attack_event` gains an `evaded` field.
- `hb_probe` reports `minimap_view` (`origin_tile`, `origin_px`, `player_tile`, `level`) from the corner minimap's last draw, under `DEF_CLAUDE_TESTING` (HB-0276).

**Changed**
- Ten client files include `shared/game/tile_geometry.h` instead of `tile_registry.h` / `object_registry.h`, with the standard headers those had supplied by accident now included directly (HB-0109).
- The client's `str_damage_bonus_bp` members are `str_damage_bonus_per_mille` and `basis_points_per_unit` is `per_mille_per_unit`, matching the renamed wire member (HB-0117).
- Re-vendored `hba.lib`, `zstd.lib` and the hba headers from hba-lib `d323be6` (was `cdf88b4`); `archive.h` layout changed, `profile.h` is new, no client source change was needed (HB-0242).
- A mounted archive holds its files open for the life of the client (11 handles for the seven archives) and reads them as a snapshot with positional, thread-safe reads.
- Archive materialize is 9-13% faster in Debug and Release (tiles group 218.7 to 198.7 ms Release, minimaps 1842.7 to 1617.1 ms); mount time, boot time and memory are unchanged within noise.
- `external/hba/refresh.md` records the commit, sha256 of all ten vendored files, flags, behaviour changes and the before/after measurements.
- Standards sweep (HB-0243): 148 file-scope `constexpr` moved out of client `.cpp` files - 137 into their one function, 15 into their class, 17 to the owning header (`content_box.h`, `ui_controls.h`, `status_overlays.h`, `sound_settings.h`, `emoji_store.h`); values and types unchanged (423 declarations compared, the only differences being 9 removed duplicates).
- `checkbox_label_gap` is one constant in `ui_controls.h` instead of six per-class copies, and the settings hint tooltip takes its fill, border, corner radius and cursor offset from `tooltip_style` instead of four duplicate constants.
- `dropdown::draw_field_box` / `draw_caret` and `status_overlays::spelling_of` / `log_record` are private statics instead of anonymous-namespace helpers; `ui_controls.cpp` and `ui_icons.cpp` no longer have an anonymous namespace, and every remaining client one carries a reason.
- `emoji_table` and `catalog_store` are declared in their headers; `emoji_store` uses `lang::string_hash` instead of its own copy.
- `spell_player::spawn_shot` marks `shot_index` `[[maybe_unused]]` (read only by the testing journal), clearing Release warning C4100 (HB-0175).
- Melee impact and pain sounds and the flinch play only for `attack_hit_landed`, so an evaded swing sounds like a miss.
- Minimap and big map take the player's fractional glide position (`entity_render_center` at the camera's interpolated instant, fed from `render()`) instead of the integer tile; `minimap::draw` keeps a fractional view origin and blits the covering source span at a float destination clipped to the widget (HB-0276).
- `damage_number_style` gives every spell-word label (Evade, Immune, Resisted) the small readout style, regular face at `damage_number_low_scale`; colour unchanged (HB-0277).

**Removed**
- `shop_dialog::preview_confirm`, `preview_repair_item`, `set_force_sell_cue` and `m_force_sell_cue`: testing hooks with no caller (HB-0112).

### Project

**Added**
- `.claude/design/plans/database_reliance_survey.md`: what game data and tunables still live outside the database, with a move / stay recommendation per item (HB-0247).
- `.claude/design/plans/worldserver_config_audit.md`: the 97 existing config keys, 27 hardcoded balance values, their hot-reload class, the loader's hazards and a comment convention (HB-0262).

**Changed**
- Coding standards: a constant used by one function lives inside that function (`formatting-and-naming.md`, user ruling 2026-09-30).
- `creature-spawning.md`, `movement-and-pathfinding.md` and `network-dual-connection.md` describe the awake list, the sleep rule and the 300 s map save cycle.
- `db_migrate_verify.ps1` step 7 also proves a deleted applied data migration is refused by name with the schema untouched (HB-0143).
- Ticket closures and findings from the overnight waves; HB-0171 closed (root `worldserver.json` already retired).
- `.claude/agents/test.md` lists the three test-kit facts that are by design (30 HP start, no summon spell, buy-back rows kept); `server-data.md` opens with the current MySQL state and marks its SQLite text as history (HB-0254).
- `deploy_assets.ps1` says a changed `.hba` cannot be replaced while a running client has it mounted, instead of a bare robocopy failure; `environment.md`, `assets.md` and `external/readme.md` describe the held-open archives and the 34-line LNK4099 noise (HB-0242).
- Schemata vendored at `v0.1.0-rc.16` (`eb0a1b8`); headers `driver/driver.h` and `query/bulk.h` changed, model fingerprints and existing schemas unchanged; `external/schemata/refresh.md` carries the pin, commands, hashes and the statement-cache sizing rules.

Summary: Creature simulation moved to an awake list with a settle-and-grace sleep rule, creature saves to a 300 s per-map cycle, arriving players get a 10 s server-side grace, world content now reloads on the server before it is pushed to clients, Schemata rc.16 and hba-lib d323be6 were vendored, and the coding-standards stragglers were swept. (2026-10-01)
