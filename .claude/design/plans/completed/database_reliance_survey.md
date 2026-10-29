# Database reliance survey - what still lives outside the database (HB-0247)

Status: SURVEY, closed as answered (HB-0247 done); the survey writes no code. Answers the user's question of 2026-09-30 ("similar to WoW TrinityCore, can we
not just live in the database or rely on it more than we are?"). Survey by the PM session overnight, 2026-10-01;
read-only on the tree at branch `dev-07-creature-activity`. Cost: small / medium / large. Owners: sql, server,
client, project (PM). "Tuned" = how often a designer would realistically change it once the game is playing.

## Summary (top recommendations)

1. **Fix the reload gap first.** The 60 s cache sweep reloads only the CLIENT cache blobs; the server's own
   services (items, creatures, spells, shops, dialogue, status effects) load once at boot and never again, so an
   `hb_world` edit reaches clients in <= 60 s while the server keeps the old numbers until restart. Reuse the
   sweep's hash-moved signal to reload server services (medium, server).
2. **Move the gameplay rule blocks of `worldserver.json` into typed `hb_world` tables** (combat, regen, stat caps,
   experience, ground items, sky, spell tuning); keep only process settings in JSON (medium, sql + server).
3. **Wire or drop the dead columns**: `creatures.gold_*`, `regen_*`, `base_crit_*` are loaded and never read;
   there is no loot at all. A loot table is a design task, not a move (later, sql + server).
4. **Leave persistence of live creatures as it is for now**; it is a user call (see open questions).
5. **Keep in code**: formulas, AI structure, anti-cheat floors, wire and protocol limits, tick and worker knobs.
   Promote only individual dials a designer will touch (shop rates, wander/sleep dials) and only after 1-2.

## 1. Where things live today (map)

| layer | content | evidence |
|---|---|---|
| `hb_world` (28 tables) | content: items, item_effects, creatures, creature_spawns(+members), maps, map_teleports, map_spawn_points, gameobjects (catalog), gameobject_spawns, gameobject_footprints, spells, spell_outcomes(+sets), aspects, status_effects(+damage modifiers), shops, shop_items, spell_shops, spell_shop_spells, npc offerings/greetings/talk nodes/choices, archetype_presets, localization | `src/schema/models/world_model.cpp` (one `table_builder` per table, lines 19-481) |
| `hb_gamedata` (5 tables) | live world state: spawned_creatures, ground_items, sky_state, world_clock_state, buyback_history | `src/schema/models/gamedata_model.cpp` |
| `hb_player` (5 tables) | accounts, characters, character_position, character_spells, player_items | `src/schema/models/player_model.cpp` |
| `worldserver.json` + defaults table | process settings AND gameplay tunables, mixed | `src/server/app.cpp:44-148` (defaults), `bin/server/worldserver.json` |
| `loginserver.json` | process settings only (ports, db, pepper, max_connections, world address) | `bin/server/loginserver.json`, `src/loginserver/app.cpp:740-809` |
| C++ constants | rules, cadences, formulas, limits | `src/server/world_runtime.h:145-317`, `src/shared/game/*.h`, `src/shared/net/{timing,protocol}.h` |
| `.map` files on disk | tile and collision data | `bin/server/maps/*.map`, loaded by `map_service` |
| `.hba` JSON (client) | presentation (section 6) | `.claude/docs/assets.md` |

Boot loaders, all one-shot SELECTs in `src/server/app.cpp`: maps 456, creatures 462, items 471, dialogue 479,
shops 487, spells 495 (this also loads status_effects, spell_outcomes and aspects: `spell_service.cpp:268,450,883`),
spell shops 503, sky 624 (gamedata), cache 148 (`world_runtime.cpp`).

## 2. Process settings and tunables in the JSON files

Defaults table: `src/server/app.cpp:44-148`. The tracked `bin/server/worldserver.json` has drifted from it:
it carries dev values (mp regen 9999 per second, `inventory_item_max` 1000 vs default 50, `dash_flat_bonus` 5 vs 0,
`critical_flat_bonus` 10 vs 0, summon radius 2 vs 3) and omits the weight maps, `pvp`, `criminal`, `chat_log` and
`per_tile_max` (they fall back to defaults). So today there is no single readable truth for the live numbers.

| setting | where now (app.cpp line) | tuned | table + reload better? | cost / owner | rec | why |
|---|---|---|---|---|---|---|
| `bind_address`, `port`, `interserver_port`, `max_players` | 47-49, 53 | per deploy | no | - | stay | process wiring, differs per host |
| `database` block (host, credentials, schema names, ready wait) | 51 | per deploy | impossible (it is how we reach the DB) | - | stay | bootstrap |
| `assets_dir` | 56 | per deploy | no | - | stay | filesystem path |
| `password_pepper`, `max_connections` (login) | loginserver.json | never | no | - | stay | secret and process limit; never in a content table |
| `chat_log` (enabled, directory, retention, compress) | 142-146 | rarely | no | - | stay | operational, file output |
| `sim_report_seconds` | 634 | debugging | no | - | retired 2026-10-07 | diagnostics |
| `combat.hand` damage, `crit_attack_range`, `attack_swing_ms`, flat bonuses, `corpse_linger_seconds` | 61-66 | often in design | yes | medium / sql + server | move | pure balance numbers |
| `combat.max_hp/max_mp/max_sp` weight maps, `hunger_max` | 68-71 | often early | yes (child rows: pool, stat, weight) | medium / sql + server | move | balance; maps need rows not a column |
| `combat.stamina` (run cost, hunger drain, regen pause) | 74-78 | sometimes | yes | small / with above | move | economy dials, already "data-driven so it retunes without a rebuild" (`decisions/server-tuning.md`) |
| `combat.regen` hp/mp/sp (interval, amount, bonus caps, weight maps) | 81-88 | often early | yes (3 rows + weight rows) | medium / with above | move | balance |
| `combat.stat_caps`, `str_damage_bonus_max`, `defense` (k, cap) | 89-93 | sometimes | yes | small / with above | move | balance |
| `combat.pvp` gates, `combat.criminal` | 96-100 | rarely (rules) | yes, low value | small / with above | move | belongs with the other rules, flips are rare |
| `combat.spells` (summon cap, lifetime, radius, follow, leash, retarget, defends, resurrect) | 103-112 | sometimes | yes | small / with above | move | file says "the catalog has no column for it": the answer is a column or a rules row |
| `experience` (max_level, points_per_level, base, exponent, curve, gained_factor) | 115-121, parse `leveling.cpp:10-27` | often early, then frozen | yes | small / with above | move (as 4-6 rule columns) | keep the formula; a per-level table is only worth it if a designer wants hand-drawn brackets |
| `ground_items` (per_tile_max, lifetime, owner_protect, inventory_item_max) | 124-125, parsed 598-605 | sometimes | yes | small / with above | move | gameplay |
| `sky` (day cycle, day/night split, weather step, dwell, cloud and weather weights) | 128-139, parsed 609 | rarely | yes, weak | small / with above | move (later in the wave) | `checkpoint_seconds` and `sim_tick_seconds` are process cadence and stay in JSON |

Note: the three-way split of an existing combat block (formula constants in code, weights in JSON) is the place
the user will feel the pain: the only way to change `spell_success` or `creature_defense_softness` is a rebuild.

## 3. Rules and constants hardcoded in code

Fields: the constant, where, tuned, rec.

| rule | where now | tuned | rec | one-line reason |
|---|---|---|---|---|
| Creature activation radius (150% of view = 30 tiles), AOI 20, object AOI 30 | `world_runtime.h:201-206` | rarely; HB-0248 is evaluating it | stay | performance and streaming geometry, tied to the client view |
| Creature sleep grace 60 s, save cycle 300 s | `creature_activity.h:17,19` | rarely | stay | persistence cadence; a rules dial only if HB-0248 wants it live |
| Creature decision interval 0.5 s, wander stay chance 0.25, wander goal attempts 8, spawn tile attempts 12, spawn search radius 4 | `world_runtime.h:208,213-215,221` | wander stay chance sometimes, rest never | later | wander feel is a candidate dial; the rest is algorithm shape |
| Creature attack timing floor 0.6 s plus random 0-700 ms variance | `world_runtime.h:241-242`, used `world_runtime.cpp:4082` | sometimes | later | feel; per-creature `attack_delay_ms` is already data |
| Respawn jitter 3000 ms, respawn check 0.5 s | `world_runtime.h:222-223`, `world_runtime.cpp:11114` | sometimes (jitter) | later | per-spawn `respawn_delay_ms` is data, the jitter on top is not |
| Creature experience award (effective hp band, softness 50) | `world_runtime.cpp:4198-4225`, `world_runtime.h:251` | rarely | stay | formula in code, band is in `creatures.experience_min/max` |
| Spell success roll (mastery 100, `(int-50)/2`, 5%-100%) | `world_runtime.cpp:6054`, `world_runtime.h:258-262` | will change when skills land | stay | a formula; skills will replace it, not tune it |
| Spell aim tolerance 1 tile | `world_runtime.h:269` | never (user ruling) | stay | `decisions/server-tuning.md` |
| Melee reach, dash distance, swing grace 0.15 s, stance/facing floors | `world_runtime.h:237-248` | rarely | stay | input and anti-cheat shape |
| Movement floor 0.18 s + burst 2 steps | `world_runtime.h:193-196` | rarely | stay | anti-speedhack token bucket |
| Weapon and armor wear per hit (1 and 1) | `world_runtime.h:252-253` | sometimes | later | a real dial; one number each, small |
| Arrival grace 10 s | `world_runtime.h:212` | rarely | stay | derived from measured map load (HB-0151) |
| Shop rates: buyback markup 1.15, repair rate 0.5, buyback pool 12, max buy 99 | `shared/game/shop.h:18,21,24,27` | sometimes | move (shop rates only) | economy dials; shared with client, so the client needs them via cache or leaves display math to the server |
| Gold item id 12 | `shared/game/shop.h:14` | never | stay | a fixed identity (the wallet item) |
| Faction home maps for revive, start map `"default"`, spawn direction 4 | `world_runtime.h:284-285`, `world_runtime.cpp:4428-4449`, `shared/game/spawn.h:12,20` | rarely | later | could be a `maps`/faction row (home map per faction); small, needs sql |
| Chat rate 3 per 2 s | `world_runtime.h:55-56` | sometimes (abuse) | stay | operational throttle |
| Character stat base 10, creation points 10, slots 4, name and password sizes | `shared/net/protocol.h:175-188` | never | stay | wire contract validated by client, login and world |
| Cloud and weather band thresholds | `sky_service.h:134-140` | rarely | stay | with the sim; the weights are already config |
| Day phase start/end 0.25/0.75 | `shared/game/day_cycle.h:10-11` | never | stay | shared client/server geometry |
| Sim tick 50 ms, world save 240 s, durability flush 5 s, persistence worker linger 20 ms and cap 100, recheck 60 s | `world_runtime.h:145-157`, `persistence_worker.h`, `cache_service.h:20` | by measurement | stay | process cadence; user-measured values (`db_off_tick.md` sect. 7) |
| Hitch warning 50 ms | `shared/net/timing.h:29` | by measurement | stay | diagnostics |
| Item and damage-type enums, effect-type codes, equip positions | `shared/game/item.h`, `damage.h` | with code | stay | code identity; the data rows reference them by integer |

Not found as hardcoded: a creature loot table (there is none - section 5), a death penalty or revive cost rule (not
examined, so not determined), a starting kit for a new character (no grant in `accounts.cpp`; the test kit pool
is PM tooling - not determined whether the game intends one).

## 4. Already table-driven (and what each loader covers)

| area | tables | loader | reloaded live on the server? |
|---|---|---|---|
| Items | `items`, `item_effects` | `item_service.cpp:29,68,83` | no (boot only); client blob yes (60 s) |
| Creatures + spawns | `creatures`, `creature_spawns`, `creature_spawn_members` | `creature_service.cpp:23,61,102` | no |
| Maps | `maps` (active, damage_allowed), `map_teleports`, `map_spawn_points`, `gameobjects` + `gameobject_spawns`; tiles from `.map` files | `map_service.cpp:51,90,106,240,261` | no |
| Spells | `spells`, `spell_outcome_sets`, `spell_outcomes`, `aspects` | `spell_service.cpp:383,453,741,882` | no; client blob yes |
| Status effects | `status_effects`, `status_effect_damage_modifiers` | `spell_service.cpp:268,993` | no; client blob yes |
| Shops | `shops`, `shop_items`, `spell_shops`, `spell_shop_spells` | `shop_service.cpp:22,35`, `spell_shop_service.cpp:24,33,43` | no |
| NPC dialogue | `npc_offerings`, `npc_greetings`, `npc_talk_nodes`, `npc_talk_choices` | `dialogue_service.cpp:41-79` | no; client blob yes |
| Localization | `localization` (server-authored content only; client UI strings are in the `.hba`) | `cache_service.cpp` | client blob yes |
| Char-select presets | `archetype_presets` | login server `cache_reader.cpp` | login cache sweep |
| Live state (hb_gamedata) | `spawned_creatures`, `ground_items`, `sky_state`, `world_clock_state`, `buyback_history` | boot read, write-behind | n/a |

Source for "boot only": the services are constructed and loaded once in `app.cpp:455-506`; `world_runtime.cpp`
has no later `.load(` (grep), and the only periodic job is `refresh_cache` (`world_runtime.cpp:12146`, called from
`:12340`). It is not verified by a live test that no other reload exists.

Dead data: `creatures.gold_min/gold_max` (`creature_service.cpp:39-40`), `regen_time/regen_percent/regen_tick`
(`:51-53`) and `base_crit_chance/base_crit_damage` (`:35-36`) are copied into the template and read by no code
under `src/server` or `src/shared` (grep, 2026-10-01). Authoring them has no effect today.

Unit-state caveat for any creature reload: an instance copies template fields at spawn
(`world_runtime.cpp:11013-11039`) and persists its rolled `max_hp/max_mp/defense` (`:10924-10928`). A template edit
therefore reaches only new spawns unless the reload also re-initialises live instances.

## 5. Live reload: what exists

| mechanism | covers | does not cover | evidence |
|---|---|---|---|
| Cache recheck, every 60 s, one reader thread | the 6 structure resources (items, creatures, npc_dialogue, spells, status_effects, archetype_presets on login) and 8 `loc_*` slices; rebuilt off-tick, swapped and pushed to every connected client when the hash moved | server services (section 4), `worldserver.json`, maps, shops, spell shops | `world_runtime.cpp:12146-12216`, `cache_service.h:20`, `protocol.h:1143-1158` |
| Admin command / GM reload | none: `refresh_cache` has one caller, the timer. User: "There is no admin command system yet" (`db_off_tick.md` sect. 6 P5) | everything | grep, `world_runtime.cpp` |
| Config reload | none: `worldserver.json` is read once (`app.cpp:424`) | everything in it | `app.cpp:424-633` |

Consequence: shops, spell shops, creatures, maps and every config number need a restart. Items, spells, creatures
and dialogue are worse than "stale": the client sees the new value in <= 60 s and the server still enforces the old.

## 6. Client-side JSON inside `.hba` (list only, per `.claude/docs/assets.md` sect. 1)

| archive | JSON | mirrors server data? | rec |
|---|---|---|---|
| `general.hba` | `data/lang.json` (client UI strings), `data/emoji.json` | no (client-owned localization) | stay |
| `items.hba` | `data/items.json` (display catalog) | keyed by `items.display_id`; presentation only | stay |
| `entities.hba` | `data/entity_registry.json` | keyed by `creatures.display_id`; art and animation | stay |
| `effects.hba` | `data/effects.json`, `data/spells.json`, `data/statuses.json` | spell and status presentation, matched to the server rows by name or display id | stay (client-owned; the server rows hold the numbers) |
| `sounds.hba` | `sounds.json`, `music.json`, character/event/monster/spell sound bindings | no | stay |
| `tiles.hba` | `light_emitters.json`, `map_environments.json`, `tiles_{carnival,christmas,day_of_dead,easter,halloween}.json` | map presentation; holiday sets | stay |

Not determined: which fields of `data/spells.json` / `statuses.json` duplicate a server number (cast time, duration)
and could drift from the `spells` / `status_effects` rows. The cache blobs already carry the numbers the client
displays; a ticket to audit the overlap belongs with step 1 below.

## 7. Recommended order

| step | what | cost / owner | depends on |
|---|---|---|---|
| 1 | Server reload: the cache sweep's "hash moved" triggers a rebuild of the matching server service off-tick, swapped at a tick boundary. Order by risk: items, shops, spell shops, dialogue, status effects, localization, then spells, then creatures (new spawns only, plus an explicit re-roll option) | medium / server | confirm no tick-spanning pointers into `item_service` and `spell_service` (not determined) |
| 2 | Rule tables: one typed single-row table per domain plus child rows for weight maps (an `id = 1` row, as `world_clock_state` does); server reads them at boot and on the step-1 reload; `worldserver.json` shrinks to process settings; client mirror fields (such as `crit_attack_range`, `world_runtime.cpp:898`) ride the cache | medium / sql then server | step 1 (a rules table that never reloads gains only a tidy file) |
| 3 | Dead columns and loot: either implement gold drop and creature regen/crit from the existing columns, or retire them (user rule: retire what is unused); design a loot table separately | small to large / design first | user |
| 4 | Single-dial promotions: shop rates, wear per hit, wander stay chance, respawn jitter | small each / server + sql | step 2 |
| 5 | Audit client `.hba` JSON against the server rows for drifting numbers | small / client | - |

## 8. Persisting live creatures (the ticket's reverse question)

Today: `spawned_creatures` holds one row per live creature (about 4,700), with position, direction and rolled
hp/mp/defense; boot resumes them (`world_runtime.cpp:10885-10940`, comment: "unlike 1999 creatures survive a
reboot"), and HB-0249 already cut the save to the awake maps in incremental steps. TrinityCore stores spawn
points and respawn timers only; a restart re-spawns everyone fresh.

| option | gain | loss | cost | rec |
|---|---|---|---|---|
| Keep (as built) | position/hp survive restarts; dead creatures simply re-top-up at boot | 4,700 rows, one cascade chain, a save cycle to maintain | none | stay |
| Spawn-only (TrinityCore) | removes the table and the save cycle, simplest boot | creatures reroll hp and re-stand at the anchor each restart; the rolled-stat variance is lost across restarts (it is already re-rolled after a crash, `db_off_tick.md` 4.8) | large (retire a table, the activity save machinery and HB-0249 work) / sql + server | later, only if the user does not value resume |
| Persist only what differs from fresh (hurt, displaced, or a pending respawn) | smallest table, keeps respawn timers | more logic than either extreme | medium | later |

## 9. What TrinityCore does that we do not

- A GM `.reload <table>` command; we have no admin system and no server-side reload at all.
- A `game_config`/world-config table for rates and rules (xp rate, drop rate, regen rate) separate from the process
  config file; ours are JSON with a drifted defaults copy.
- Loot, reputation, spell-proc and similar rule tables as data (`creature_loot_template` etc.); ours has gold
  columns that nothing reads and no item drops.
- Per-instance respawn timers stored as data; ours are re-created at boot.
- A single content tool path: SQL update scripts applied to a world DB. Ours: append-only migrations plus a
  boot-time model check (`server-data.md`, `mysql_transition.md`), with no documented path for a live hand edit.
- Hot swap of data caches under a read-write lock; ours would swap at a tick boundary (single thread, so no lock
  is needed), but the code that holds raw pointers to loaded rows has not been audited for it.

## 10. Open questions for the user

1. Edit path: should a designer change `hb_world` by hand (SQL, a tool) with reload, or only through migrations
   and baselines? Reload is only worth building for the first (`server-data.md` describes the second).
2. The "int keys except localization" rule rules out a string-keyed `game_config` table. Is a typed single-row
   table per domain (columns plus child rows) what you want, or fewer, wider tables?
3. Do you want the server to reload on the 60 s hash signal (no admin command), or wait for the admin command
   system you deferred?
4. Creature persistence: keep resume across restarts (current), or spawn-only like TrinityCore?
5. Loot and gold drops: in scope for this release, or retire the unused creature columns until the design exists?
6. Should `worldserver.json` keep optional per-environment overrides of the rules tables (a DEV tuning aid), or is
   the DB the single source from the day the rules move?

## Discrepancies noticed on the way

- `.claude/design/decisions/server-data.md` still describes three SQLite databases and `PRAGMA user_version`;
  the databases are MySQL schemas now. Not fixed here (survey is read-only).
- `bin/server/worldserver.json` differs from the `app.cpp` default table (section 2); it is a tracked file with dev
  values in it.
- `creatures.gold_*`, `regen_*`, `base_crit_*` have no reader (section 4).
