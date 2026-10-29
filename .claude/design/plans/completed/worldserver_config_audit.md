# worldserver.json audit - what is there, what could be there, what could hot reload (HB-0262)

*Kept whole (documentation_standards sect. 1): read start to finish once to pick the first batch; sections 2-4 cross-reference
each other by key path, so a split would cost more reads than it saves.*

Status: AUDIT, closed (HB-0262 done); the audit itself writes no code. Written 2026-10-01 by the PM session, read-only on the
tree at branch `dev-07-creature-activity`. Answers the user's request of 2026-10-01 ("audit what game play rules should be
added and put inside worldserver.json - some of these settings should also trigger a hot reload ... what is there and what
could be there for balancing purposes"). It supersedes survey recommendation 2 of `database_reliance_survey.md`
(move the rule blocks to tables): gameplay rules stay in `worldserver.json`. That survey's findings on the config are reused
and re-measured here.

**Evidence rules.** Lines are `file:line` as of HEAD 76e1ad3 (2026-10-01). `src/server/app.cpp`, `world_runtime.cpp` and
`world_runtime.h` carry uncommitted HB-0253 edits, so their WORKING-TREE lines have already drifted (world_runtime.cpp is
12504 lines at HEAD, more now): the function name beside each cite is the durable pointer (documentation_standards sect. 9).
"Not determined" means exactly that; nothing here is guessed. Suggested ranges are my reading of what the code tolerates,
not tested limits, and say so. Counting rule: a `{stat: weight}` map is one key; a pool block counts its leaf keys.

**BATCH 1 BUILT 2026-10-01 (HB-0262), not committed.** Section 7.1 items 1-18 are in the tree: the key table
(`src/server/world_config.cpp`, 120 keys in Debug: 76 live, 10 new-only, 19 deferred, 15 restart), the candidate loader,
the reload, the comments and the two-file layout. What differs from this audit: (1) sections 2-3 are HISTORY - the key
list now lives in the table and the generated `bin/server/worldserver.json`, so do not maintain these tables; (2) the
hazards of 2.7 and the gaps of 2.8 are fixed; (3) 2.5 / 2.6 are resolved - the tracked file is the generated template
and the machine's values moved to the untracked `worldserver.local.json`; (4) section 4.1's "live with care" keys are
classed `deferred` (19 of them): logged "needs a restart: clients or live state hold a copy" and not applied until the
client push of 4.5, which is batch 2 and NOT built; (5) the trigger is 4.3's mtime poll (2 s) with a one-poll debounce
and a content hash; (6) section 5 was built with real `//` comments (5.2), generated from the table (5.3), and the tool
readers were fixed (`server_config.ps1`, `db_schemas.ps1`, `dev_servers.ps1`, `extract_world_seed.py`,
`hb_driver/common.py`, `hb_driver/player_db.py`); (7) added beyond 7.1 on the user's word: three global creature
factors, `sim_report_seconds`, and creature regeneration behind `creatures.regen_enabled` (built for testing, two
choices unruled). Still open: batch 2 (care keys + client push, shop rates), batch 3, and 7.2. As built:
`.claude/design/decisions/server-tuning.md`, first section.

## 1. Summary

1. **97 production keys exist** (14 process, 58 combat, 6 experience, 4 ground_items, 11 sky, 4 chat_log; plus 4 Debug-only
   `claude_testing_persistence` keys). By reload class: **59 live, 25 live with care, 13 restart**. Nothing reloads today:
   the file is read once (`app.cpp:425`) and every consumer takes a copy (`world_runtime.h:2247-2250`, `sky_service.h:148`).
2. **The config is not yet safe to reload.** The loader answers a parse error with ALL defaults (`config.cpp:39-43`);
   `nlohmann::json::value()` throws on a wrong-typed value in most parsers (combat, sky, leveling; only `chat_log` catches);
   ground_items, process keys and most combat numbers have no range check; only the `combat` block warns on unknown keys;
   the live file differs from the defaults table in 8 values and omits 21 of the 97 keys (sections 2.5-2.6).
3. **27 more balance values are hardcoded** (4 high, 9 medium, 14 low; 22 live, 5 with care) plus 3 suggested global rate
   dials that need new code. Four rules do not exist at all, so no key can: hit and crit rolls, death penalty, loot and gold
   drops, hunger drain over time (section 3.8).
4. **Hot reload design:** poll the file's mtime on a cheap timer, hash and parse into a CANDIDATE, validate the whole thing,
   refuse whole on any fault (never fall back to defaults), swap at a tick boundary, then push client mirrors. Eleven values
   the client receives once at enter-world have no re-send path today (section 4.5).
5. **Recommended first batch (section 7): the reload path plus 14 server-only live keys** (creature attack cadence, wander,
   sleep grace, activation ratio, respawn jitter, arrival grace, wear per hit, revive HP, level-up heal, defense softness,
   chat rate), and the comment convention of section 5; the 25 care keys and the shop rates follow with one client push.

## 2. What is there

Source of truth for the defaults: the table in `app.cpp:44-148` (`default_config`), merged under the file at load
(`config.cpp:33-35`, `merge_patch`), so the table is the EFFECTIVE default; the per-struct defaults (`combat_config.h:117-155`,
the seeds `combat_config.cpp:217-234`, `leveling.h:18-26`, `world_runtime.h:66-72`, `sky_service.h:32-47`,
`chat_log.h:98-103`) are a second and third copy, pinned to the table by a round-trip self-test for `combat` only
(`app.cpp:230`, `combat_config.cpp:496-535`). "Live" = `bin/server/worldserver.json` as tracked. "Reload": live / care /
restart (definitions in section 4.1). "Valid" says what the parser enforces; "-" means nothing.

Per-block unknown-key behaviour (summary in 2.8): **combat warns** (`combat_config.cpp:241-246`, list at `:119-173`); every
other block and the top level are silent.

### 2.1 Process keys (and loginserver.json)

| key | default | live | unit / sane range | read by | valid | reload |
|---|---|---|---|---|---|---|
| `bind_address` | "0.0.0.0" | same | IPv4 text | `app.cpp:591`, listeners `world_runtime.cpp:12296,12303` | - | restart |
| `port` | 12201 (`ports.h:11`) | same | 1-65535 | `app.cpp:589` (`get<uint16_t>`) | - (wraps silently out of range; not tested) | restart |
| `interserver_port` | 12301 (`ports.h:14`) | absent (default) | 1-65535, never client-facing | `app.cpp:587` | - | restart |
| `max_players` | 500 | same | >= 1; world_full gate | `app.cpp:590`, gate `world_runtime.cpp:286` (`handle_preload`) | - | live (new connections only; nothing sized from it) |
| `assets_dir` | "." | absent | path | `app.cpp:426`, schema options `:437` | - | restart |
| `database.host` | 127.0.0.1 | same | host | `database_config.cpp:246` (`read_database_config`) | string, non-empty | restart |
| `database.port` | 3306 | same | 1-65535 | `database_config.cpp:71-86` | integer, range checked | restart |
| `database.user` / `.password` | root / root (DEV build only; TEST and PROD refuse them in the file) | same | credentials | `database_config.cpp:138-185` | string rules; env-only off DEV | restart |
| `database.ready_wait_seconds` | 300 | same | >= 1 | `database_config.cpp:120-136` | integer >= 1 | restart |
| `database.schemas.{world,player,gamedata}` | hb_world / hb_player / hb_gamedata | same | schema names | `database_config.cpp:88-118` | non-empty, unknown schema key refused, name guard | restart |
| `sim_report_seconds` (**retired 2026-10-07**, the sim report line was removed) | absent from the table; runtime default 60 (`world_runtime.h:152`) | absent | seconds; <= 0 turns the line off | `app.cpp:634-638`, `world_runtime.h:2301` | `is_number` only | live |
| `claude_testing_persistence.{flush_linger_ms, max_ops_per_transaction, linger_anchor, cache_recheck_on_writer}` | absent (DEF_CLAUDE_TESTING only) | absent | measurement overrides | `app.cpp:544-565` | `linger_anchor` name checked | restart (Debug only, 4 keys, not counted in the 97) |

`loginserver.json` carries NO gameplay rule: `bind_address`, `port` 12100, `max_connections` 100, `password_pepper`,
`database.*`, `assets_dir`, `world_address`, `world_interserver_port`, `world_game_port` (`loginserver/app.cpp:49-67`,
read `:739-743,795-798`). All process wiring; it stays out of this audit. Its pepper is a secret and a live edit would
invalidate every stored hash, so it is never hot-reloadable.

### 2.2 `combat` block (58 keys)

Parser: `parse_combat_config`, `combat_config.cpp:212-493`; the runtime holds a copy, `world_runtime.h:2247`.

| key | default | live | unit / sane range | read by (HEAD) | valid | reload |
|---|---|---|---|---|---|---|
| `hand.base_damage.min` | 1 | same | HP; >= 0 | `handle_attack` `:4028` (bare hand), enter wire `:900` | - (inverted range is safe: `rng.h:25-27` returns low) | live |
| `hand.base_damage.max` | 5 | same | HP; >= min | `:4029`, wire `:901` | - | live |
| `hand.crit_attack_range` | 2 | same | tiles 1-6 | reach gate `:3986`, wire `:898`; client mirrors `in_game_screen.cpp:710` | - | care (client mirror) |
| `attack_swing_ms` | 600 | same | ms 200-2000 (0 or less disables the swing floor) | floors `:2482,3877,3980`, wire `:897`; client `in_game_screen.cpp:700,708` | - | care (client mirror + settle stamps) |
| `dash_flat_bonus` | 0 | **5** | HP added to a dash | `handle_attack` `:4055-4056` | - | live |
| `critical_flat_bonus` | 0 | **10** | HP added to a critical | `:4057-4058` | - | live |
| `corpse_linger_seconds` | 1.5 | same | seconds >= 0 | `reap_dead_creatures` `:5169` | - | live |
| `max_hp` map | vit 3.0, str 1.8, spi 1.2, level 2.0 | same | multiplier per term; terms: str vit dex int mag spi agi level | `evaluate` `combat_config.cpp:196-210`; sites `world_runtime.cpp:748,4245` (`recompute_max_pools`) | unknown term, non-number and negative skipped with a warning (`:31-60`) | care (session copies) |
| `max_mp` map | mag 3.0, int 1.0, spi 1.0, level 2.0 | same | same | `:749,4246` | same | care |
| `max_sp` map | spi 3.0, str 0.5, vit 1.0, level 2.0 | same | same | `:750,4247` | same | care |
| `hunger_max` | 100 | same | points >= 1 | session copy `:792`, wire `:896`, `send_player_vitals` `:2745` | - | care (session copy) |
| `stamina.run_cost_per_tile` | 0.5 | same | SP per tile >= 0 | `handle_move` `:1399` | - | live |
| `stamina.hunger_percent_per_stamina` | 0.05 | same | % of max hunger per SP | `:1405` | - | live |
| `stamina.regen_hunger_percent` | 1.0 | same | % of max hunger per productive regen tick | `regen_players` `:12159` | - | live |
| `stamina.regen_pause_seconds` | 1.5 | same | seconds after a run step | `:12127` | - | live |
| `regen.<pool>.interval_min_ms` | hp 11000 / mp 15000 / sp 6000 | hp, sp same; **mp 1000** | ms; > 0 (a pool with `interval_max_ms <= 0` never regens, `regen_pool` `:12081-12085`) | `regen_pool` `:12081-12171` | - | live (the wait already rolled finishes first) |
| `regen.<pool>.interval_max_ms` | hp 19000 / mp 25000 / sp 10000 | hp, sp same; **mp 1000** | ms >= min | same | - | live |
| `regen.<pool>.amount_min` | hp 2 / mp 1 / sp 5 | hp, sp same; **mp 9999** | points; >= 1 in effect (`std::max(1, ...)` `:12170`) | same | - | live |
| `regen.<pool>.amount_max` | hp 5 / mp 3 / sp 9 | hp, sp same; **mp 9999** | points >= min | same | - | live |
| `regen.<pool>.amount_bonus_max` | 2.0 (all) | same | ceiling of the stat bonus (2.0 = +200%) | same | - | live |
| `regen.<pool>.interval_cut_max` | hp 0.40 / mp 0.40 / sp 0.20 | same | 0-0.9 (hard cap `regen_interval_cut_limit` 0.90, `world_runtime.h:202`) | same | warns when below the seeded value (`combat_config.cpp:312-319`) | live |
| `regen.<pool>.amount` map | hp {vit 1.0}; mp {mag .65, spi .25, int .06, level .04}; sp {spi 1.0} | not in the file (defaults) | shares summing to 1.0 | `regen_weight_fraction` `:12113-12131` | terms checked, sum warned (`combat_config.cpp:69-87`) | live |
| `regen.<pool>.interval` map | hp {vit .5, spi .5}; mp {spi .65, mag .25, int .06, level .04}; sp {spi 1.0} | not in the file | same | same | same | live |
| `stat_caps.per_stat` | 200 | same | 11-1000 | enter gate `:722-730`, allocation `:4347`, wire `:886` | - | care (client mirror; lock-out risk, section 6) |
| `stat_caps.total` | 560 | same | >= 7 x base + points | enter gate `:727` | - | care (lock-out risk) |
| `str_damage_bonus_max` | 1.0 | same | fraction >= 0 (1.0 = +100% at cap STR) | `:4053`, wire `:902-903` | - | care (client mirror) |
| `defense.k` | 60 | same | >= 1 (smaller is stronger) | `mitigated_damage` `:3452-3466`, wire `:904` | - | care (client mirror) |
| `defense.cap` | 0.80 | same | 0-1 | `:3464`, wire `:905-907` | clamped 0-1 (`combat_config.cpp:490`) | care (client mirror) |
| `pvp.traveler_immunity` / `.civilian_immunity` | true / true | absent | bool | `attack_permission_of` `:3926,4722,5983,7327,8576,9257` | - | live |
| `criminal.mutual_combat_window_seconds` | 300.0 | absent | seconds >= 0 (0 = nobody exempt, `:3519`) | `:3681,7679,8833` | negative refused (`combat_config.cpp:346-356`) | care (existing marks keep their expiry) |
| `criminal.brand_per_kill` | 1 | absent | >= 0 | `:3614` | negative refused | live |
| `criminal.decay_on_death` | true | absent | bool | `kill_player` `:4406` | - | live |
| `spells.summon_max_per_caster` | 3 | same | >= 0 (0 disables summoning) | `:4665,4896,7246` | negative refused | live |
| `spells.summon_default_lifetime_ms` | 60000 | same | > 0 | `:4943` | must be positive | care (stamped at conjure) |
| `spells.summon_placement_radius_tiles` | 3 | **2** | > 0 | `:4877,4915,6062,11546` | must be positive | live |
| `spells.summon_follow_distance_tiles` | 2 | same | >= 0 | `:11796` | negative refused | live |
| `spells.summon_leash_tiles` | 12 | same | > 0 | `:11680` | must be positive | live |
| `spells.summon_retarget_delay_ms` | 1500 | same | >= 0 | `:4692` | negative refused | live |
| `spells.summon_defends_summoner` | true | same | bool | `:4703` | - | live |
| `spells.resurrect_hp_fraction` | 0.5 | same | (0, 1] | `revive_player_in_place` `:5084` | range checked | live |
| `spells.resurrect_offer_ms` | 30000 | same | > 0 | `:4970,7269` | must be positive | care (pending offers keep their expiry) |

Combat has the best validation in the file, and still lacks: `hand.base_damage` ordering and sign, `attack_swing_ms`,
the flat bonuses, `corpse_linger_seconds`, `hunger_max`, the `stamina` four, every `regen.<pool>` number, `stat_caps`,
`str_damage_bonus_max` and `defense.k` (0 or negative makes `def / (def + k)` divide by zero or exceed the cap's meaning).

### 2.3 `experience`, `ground_items`, `chat_log`

| key | default | live | unit / sane range | read by | valid | reload |
|---|---|---|---|---|---|---|
| `experience.max_level` | 160 | same | >= 1 | `leveling.cpp:16`, table `:26-37`, built `world_runtime.cpp:164`, wire `:888`, regen ramp `:12090` | `max(1, v)` | care (level table; characters above a lowered cap) |
| `experience.points_per_level` | 3 | same | >= 0 | `leveling.cpp:17`, grant `world_runtime.cpp:4281`, reconcile `:739`, wire `:887` | `max(0, v)` | care (retroactive on next enter) |
| `experience.base` | 100.0 | same | >= 1 | `leveling.cpp:18,34` | `max(1.0, v)` | care |
| `experience.exponent` | 0.78 | same | 0.1-8.0 | `leveling.cpp:19-20,34` | clamped (`leveling.h:12-13`) | care |
| `experience.curve_factor` | 1.0 | same | >= 0.01 | `leveling.cpp:21,34` | `max(0.01, v)` (`leveling.h:14`) | care |
| `experience.gained_factor` | 1.0 | same | >= 0 (kill reward scale) | `creature_experience_award` `world_runtime.cpp:4239` | `max(0, v)` | live |
| `ground_items.per_tile_max` | 12 | absent | items >= 1 | `place_ground_item` `:3101` | - (0 refuses every drop) | live |
| `ground_items.lifetime_ms` | 300000 | absent | ms > 0 | stamped `:3114`, boot clamp `:2922` | - (<= 0 despawns on the next sweep) | care (each item holds its own `despawn_at`) |
| `ground_items.owner_protect_ms` | 15000 | absent | ms >= 0 | stamped `:3115`, boot clamp `:2923` | - | care (item stamp, and the client gets the absolute time per item) |
| `ground_items.inventory_item_max` | 50 | **1000** | slots 1..1800 (bag limit in SLOTS since HB-0282: a stack is one, worn pieces count, gold none) | `bag_intake_of` (`world_runtime.cpp`), asked by pickup, both spell grants, shop buy and buy-back | - | live |
| `chat_log.enabled` | true | absent | bool | `chat_log.cpp:308,378,441` | type errors reset the whole block to defaults (`:283-301`) | care (turning ON needs the directory opened) |
| `chat_log.directory` | "logs/chat" | absent | relative path | `chat_log.cpp:315` | empty becomes the default (`:293-296`) | restart |
| `chat_log.retention_days` | 90 | absent | days; <= 0 keeps forever | sweep `chat_log.cpp:596-621` | - | live |
| `chat_log.compress_rotated` | true | absent | bool | `chat_log.cpp:588` | - | live |

### 2.4 `sky` block (11 keys)

Parser `sky_service.cpp:37-85`; derived values fixed at construction `:87-132` (day fraction, phase seconds, wire
durations); the clock is re-sent to every client every `clock_push_seconds` with the phase durations (`world_runtime.cpp:12399-12415`).

| key | default | live | unit / sane range | read by | valid | reload |
|---|---|---|---|---|---|---|
| `day_cycle_seconds` | 3600.0 | same | seconds > 0; each phase must fit 65535 s | `sky_service.cpp:54,126-129` | must be positive; phase clamp warned (`:24-35`) | care (derived, then pushed within `clock_push_seconds`) |
| `day_percent` / `night_percent` | 50 / 50 | same | >= 0; normalized to 100 | `:55-56,94-124` | normalized with a log line | care (derived) |
| `sim_tick_seconds` | 5.0 | same | seconds > 0 | `update` `:242` | must be positive | live |
| `max_step_percent` | 2.0 | same | percent > 0 | `step_level` `:279` | must be positive | live |
| `dwell_min_seconds` / `dwell_max_seconds` | 180 / 600 | same | seconds >= 0; max >= min | `:59-61,268` | clamped | live |
| `clock_push_seconds` | 2.0 | same | seconds > 0 | `world_runtime.cpp:12399` | must be positive | live |
| `checkpoint_seconds` | 30.0 | same | seconds > 0 | `checkpoint_due` (`world_runtime.cpp:12433`) | must be positive | live |
| `cloud_weights` (4) / `weather_weights` (5) | [30,30,25,15] / [58.75,15,13.5,7.5,5.25] (rain cut 25%, user 2026-10-23) | same | non-negative; all zero = clear sky | `roll_goal` `:287-310` | length checked, negatives floored (`:64-83`); a non-number element throws | live |

### 2.5 What the live file omits

`assets_dir`, `interserver_port`, `sim_report_seconds`, `chat_log` (4), the `pvp` and `criminal` blocks (5),
`ground_items.per_tile_max/lifetime_ms/owner_protect_ms`, and all six `regen.<pool>.amount/interval` weight maps. They run
on the table defaults. A reader of the file therefore cannot see the numbers the server is using (21 of the 97 keys are
invisible), which defeats a balancing file.

### 2.6 Drift between the live file and the defaults table

| key | table (`app.cpp`) | live | note |
|---|---|---|---|
| `combat.regen.mp.interval_min_ms` / `interval_max_ms` | 15000 / 25000 | 1000 / 1000 | the user's deliberate local tweak (reported, not a fault) |
| `combat.regen.mp.amount_min` / `amount_max` | 1 / 3 | 9999 / 9999 | same tweak; the committed file had the table values (`git diff` of the working tree) |
| `combat.dash_flat_bonus` | 0 | 5 | dev value (tracked) |
| `combat.critical_flat_bonus` | 0 | 10 | dev value (tracked) |
| `combat.spells.summon_placement_radius_tiles` | 3 | 2 | dev value |
| `ground_items.inventory_item_max` | 50 | 1000 | dev value (the limit counts slots since HB-0282, so 1000 rows are reachable while the wire still holds at most 256 items, `protocol.h:206`; the server logs an error when a snapshot drops rows, until the packet change lands) |

Everything else in the file equals the table (checked key by key). The file is also formatted by PowerShell 5.1
(`"key":  value`, double space), so someone or something rewrote it through `ConvertTo-Json`; which tool is not determined.

### 2.7 Hazards of the loader itself (all matter for a live reload)

- **Parse error means all defaults.** `config.cpp:39-43` logs and returns `defaults`. At boot that is survivable; on a live
  reload a half-saved file would silently reset every balance number to default. A reload needs its own loader that returns
  "no candidate" on failure.
- **A missing file is created from the defaults** (`config.cpp:12-25`); a reload must never do that.
- **`merge_patch` semantics** (`config.cpp:34-35`): by RFC 7386 a JSON `null` in the file DELETES the default for that key, and
  arrays replace whole. Documented behaviour of the library; not run here. A `null` for a required key (`port`) would make
  `config.at("port")` throw at boot (`app.cpp:589`).
- **Type errors throw.** `value(key, default)` on a wrongly typed value throws `type_error`: `parse_combat_config`
  (`combat_config.cpp:255-491`), `parse_sky_config` (`sky_service.cpp:46,55-63,79`) and `parse_leveling_config`
  (`leveling.cpp:16-22`) are not wrapped, despite the "never throws" comments (`combat_config.h:157-158`,
  `sky_service.h:49`). Only `parse_chat_log_config` catches (`chat_log.cpp:298-302`), and then drops the whole block.
- **Unknown keys:** table in 2.8.

### 2.8 Validation and unknown-key summary

| block | range checks | unknown keys warned |
|---|---|---|
| top level | none for `port`, `max_players`, `bind_address`, `interserver_port` | no: a typo such as `"combatt"` is ignored |
| `database` | full (type, range, names, schema keys) | schema keys: refused; other keys: ignored |
| `combat` | partial (spells, criminal window and count, defense cap, stat terms) | **yes** (`combat_config.cpp:119-173,241-246`) |
| `experience` | clamped (`leveling.cpp:16-22`) | no |
| `ground_items` | none (`app.cpp:597-606`) | no |
| `sky` | clamped and checked | no |
| `chat_log` | defaults on any error | no |

## 3. What could be there

Method: every literal and `constexpr` in `src/server` and `src/shared/game`, read against its use. Creature aggro, wander,
chase and leash distances, attack range, move and attack delay, hp, damage, defense, experience band and respawn delay are
ALREADY per-creature or per-spawn data in `hb_world` (`creature_service.h:28-44,63-64` at HEAD), reloadable by HB-0253, so
no global key is proposed for them. Keys follow the existing naming: top-level block, snake_case, unit suffix
(`_ms`, `_seconds`, `_tiles`, `_percent`). Priority is for BALANCING: high = a designer reaches for it first.

### 3.1 Creature behaviour (new block `creatures`)

| proposed key | file:line (HEAD) | current | controls | prio | reload |
|---|---|---|---|---|---|
| `creatures.attack_min_seconds` | `world_runtime.h:242`, used `creature_swing_rest_seconds` `world_runtime.cpp:4090-4094` | 0.6 | floor on a creature's rest between swings; below it the template's `attack_delay_ms` is ignored | **high** | live |
| `creatures.attack_variance_ms` | `world_runtime.h:243`, `begin_creature_swing` `:4101` | 700 | random 0..N ms taken OFF the template delay each swing | **high** | live |
| `creatures.wander_stay_chance` | `world_runtime.h:222`, `:12018` | 0.25 | chance a wandering creature idles instead of stepping | medium | live |
| `creatures.sleep_grace_seconds` | `creature_activity.h:20`, `creature_activity.cpp:19` | 60.0 | seconds with no player in range before a settled creature sleeps | medium | live |
| `creatures.activation_view_percent` | `world_runtime.h:206`, radius `:208-209`, member `:2324`, used `:11148,11480,11500,11918` | 150 | creature wakes at this percent of the 20-tile view (150 = 30 tiles); must stay >= 100 | medium | live |
| `creatures.respawn_jitter_ms` | `world_runtime.h:224`, `respawn_creatures` `:11132` | 3000 | random 0..N ms added to every spawn's own `respawn_delay_ms` | medium | live |
| `creatures.spawn_active_seconds` | `world_config.h`, `npc::active_until_seconds` | 60.0 | a fresh spawn stays awake this long with no player in range (HB-0390) | medium | new only |
| `creatures.boot_spawn_window_seconds` | `world_config.h`, `m_boot_spawn_window_end_seconds` | 60.0 | after boot every map respawns and every creature is awake this long (HB-0390) | medium | restart |
| `creatures.save_cycle_seconds` | `creature_activity.h:22`, `.cpp:25` | 300.0 | a crash costs an awake creature at most this much movement; shared out over the live maps | low | live |
| `creatures.decision_interval_seconds` | `world_runtime.h:210`, `:4802,11458,11923` | 0.5 | how often an awake creature thinks (feel and cost) | low | live |

Worked effect of the first two (computed from `creature_swing_rest_seconds`, `world_runtime.cpp:4090-4103`; the variance is
uniform in 0..700 inclusive): a template with `attack_delay_ms` 1000 rests `max(0.6, (1000 - v) / 1000)` s, mean about 0.71 s,
never above 1.0 s. For a 1000 ms template the two globals make it swing about 30 percent faster than authored, before any template is touched.

### 3.2 Combat, damage, durability, death

| proposed key | file:line (HEAD) | current | controls | prio | reload |
|---|---|---|---|---|---|
| `combat.durability.weapon_wear_per_hit` | `world_runtime.h:253`, `apply_weapon_wear` `:10541` | 1 | durability shaved off the wielded weapon per landed hit | medium | live |
| `combat.durability.armor_wear_per_hit` | `world_runtime.h:254`, `apply_armor_wear` `:10571` | 1 | durability shaved off one random worn piece per hit taken | medium | live |
| `combat.death.revive_hp_fraction` | `revive_player` `:4483` | 1.0 (full, literal `max_hp`) | HP a player stands up with after the Revive button; MP and SP are left as they were (`:4479-4505` touches neither) | medium | live |
| `players.arrival_grace_seconds` | `world_runtime.h:213`, `begin_arrival_grace` `:936-941`, ends on first input `:925-929` | 10.0 | how long a just-entered player cannot be hunted or harmed (HB-0151; about 5x the slowest measured map load) | medium | live (new arrivals; running graces keep their stamp) |

Already keys that cover the rest of this area: hand damage, flat bonuses, swing time, crit reach, STR bonus, defense k and cap,
PvP gates, criminal brand, corpse linger (section 2.2). The hit rule (no hit roll, `world_runtime.cpp:4051-4052`) and crit
rule (the CLIENT chooses the attack type; no chance) are rules that do not exist (3.8), so there is nothing to tune.

### 3.3 Experience and levelling

| proposed key | file:line (HEAD) | current | controls | prio | reload |
|---|---|---|---|---|---|
| `experience.creature_defense_softness` | `world_runtime.h:252`, `creature_experience_award` `:4227` | 50.0 | how strongly defense counts toward a creature's "effective hp" when its reward is placed in its authored band | medium | live |
| `experience.level_up_full_heal` | `grant_experience` `:4275-4279` | true (hardcoded full heal of HP, MP, SP) | whether a level-up refills the pools (the 1999 rule) | low | live |

The curve (`base`, `exponent`, `curve_factor`, `max_level`, `points_per_level`, `gained_factor`) is already config; a per-level
bracket table is not proposed (survey section 2 reached the same view). Stat base 10 and creation points 10 stay in code
(wire contract, 3.9).

### 3.4 Spells

Per-spell timing is already data: `cast_ms`, `cooldown_ms`, `beat_step_ms`, `cast_range_tiles`, `tick_*`, mana cost
(`spell_service.h:229-262`). The global fallbacks and formulas:

| proposed key | file:line (HEAD) | current | controls | prio | reload |
|---|---|---|---|---|---|
| `combat.spells.success_base_pct` | `world_runtime.h:259`, `:6072` | 100 (spell_mastery_default; "no skill system yet") | cast success before the INT term | low | live |
| `combat.spells.success_int_floor` | `world_runtime.h:260`, `:6073` | 50 | INT at which the bonus starts | low | live |
| `combat.spells.success_int_divisor` | `world_runtime.h:261`, `:6074` | 2 | INT points per success point | low | live |
| `combat.spells.success_min_pct` | `world_runtime.h:262`, `:6075` | 5 | "never certain failure"; the roll is d100 (`:263`) | low | live |
| `combat.spells.cast_range_floor_tiles` | `shared/game/spell.h:13`, baked at `spell_service.cpp:679-681`, client row `cache_service.cpp:559-562` | 13 | every spell reaches at least the 4:3 view | low | care (server catalog and client cache row both carry it; needs the HB-0253 spells reload) |
| `combat.spells.beat_step_fallback_ms` | `spell_service.h:23,246` | 80 | per-tile beat ramp for a spell row that authors none | low | care (copied into each spell definition at load) |
| `combat.status.composed_speed_floor` | `shared/game/spell.h:28`, used `world_runtime.cpp:5306` | 0.25 | slowest any stack of slows can make a mover (user ruling, spells.md 4.54) | low | live (server only; the client does not use it, grep) |

The success formula is explicitly a placeholder until skills land (`world_runtime.h:259`), which is why it is low.

### 3.5 Shop and buy-back

| proposed key | file:line (HEAD) | current | controls | prio | reload |
|---|---|---|---|---|---|
| `shop.buyback_markup` | `shared/game/shop.h:24`, server `world_runtime.cpp:10193`, client `shop_dialog.cpp:691,836,1052` | 1.15 | buy-back costs this multiple of the sale value | **high** | care (client computes the displayed price from the same constant) |
| `shop.repair_rate` | `shop.h:27`, server `:10255`, client `shop_dialog.cpp:504`, `in_game_screen.cpp:3966` | 0.5 | repair gold per missing durability fraction of sell value | **high** | care (client mirror) |
| `shop.buyback_pool_max` | `shop.h:18`, `:9885-9887,10135` | 12 | previously sold items remembered per character; there is NO lifetime or expiry, rows live until bought back | low | live (a lowered cap truncates what is shown, `:9885`) |
| `shop.max_buy_quantity` | `shop.h:21`, `:10051`, client stepper `in_game_screen.cpp:5846`, `shop_dialog.cpp:913` | 99 | most one Buy may ask | low | care (client stepper mirror). **Retired 2026-10-06 (HB-0375):** the cap per Buy is now the item's `max_stack` (`shop_purchase_max`, `shop.h`); the key and `world_rules.shop_max_buy_quantity` are gone |

Buy and sell prices are per-item data (`items.buy_price`, `sell_price`: `world_runtime.cpp:9860,10068,10127`). A buy-back
lifetime would be a new rule (3.8). The gold item id 12 stays in code (an identity, 3.9).

### 3.6 Chat

| proposed key | file:line (HEAD) | current | controls | prio | reload |
|---|---|---|---|---|---|
| `chat.rate_period_seconds` | `world_runtime.h:55`, bucket `:10826-10838` | 2.0 | token-bucket refill period | low | live |
| `chat.rate_burst` | `world_runtime.h:56`, `:10831` | 3 | messages allowed in a burst | low | live |

Text limit 192 bytes and the rest of chat are wire limits (3.9). `chat_log.*` is already config (2.3).

### 3.7 Suggested global rate dials (NEW behaviour, not found in code, not counted in the totals)

TrinityCore keeps global rates apart from per-row data; the audit found no equivalent here. Candidates the user may want,
each a multiplier applied where the template value is rolled or used: `creatures.damage_scale` (on `damage_min/max` at
`creature_attack`, `world_runtime.cpp:4125`), `creatures.hp_scale` (at `roll_creature` `:11070`), `creatures.respawn_scale`
(at `respawn_creatures` `:11131`). Experience already has one (`experience.gained_factor`). Question 2 in section 7.

### 3.8 Rules that do not exist yet (no key can be proposed)

| rule | evidence it is absent |
|---|---|
| hit roll and crit chance | `handle_attack` `:4051-4052` ("No hit roll yet: that belongs to the skills effort"); `creatures.base_crit_*` loaded and read by nothing (`creature_service.cpp:35-36`) |
| death penalty (experience, items, durability) | `kill_player` `:4384-4417` and `revive_player` `:4479-4505` apply none |
| loot and gold drops | `creatures.gold_min/gold_max` read by nothing (`creature_service.cpp:39-40`; grep of `src/server` and `src/shared`) |
| creature regeneration | `creatures.regen_time/regen_percent/regen_tick` read by nothing (`creature_service.cpp:51-53`) |
| passive hunger drain and a hungry penalty | hunger falls only by running and by regen ticks (`:1405,12159`); `combat_config.h:135` says the low-hunger regen penalty is "a later slice" |
| buy-back expiry | `buyback_pool_row` has no timestamp in use (`world_runtime.cpp:10138-10152`) |

### 3.9 Excluded groups (stay in code), one line each

- **Wire limits**: name, password and slot sizes, stat base 10, creation points 10, `chat_text_size` 192, `max_inventory_items`
  256, shop and spell-shop row caps (`protocol.h:175-206,874-1002`) - the contract the client, login server and world validate;
  changing one is a protocol change, not a tuning.
- **Anti-cheat and input floors**: movement floor 0.18 s and burst 2 (`world_runtime.h:195,198`), swing grace 0.15 s `:240`,
  stance and facing floors `:248-249`, stop grace `:241` - tolerances against a modified client, not balance.
- **Client-mirrored geometry**: melee reach 1 and dash distance 2 (`world_runtime.h:238-239`; client `in_game_screen.h:417`),
  AOI 20 and object AOI 30 (`:203-204`, tied to the client's view range), player and creature animation periods
  (`shared/game/entity_action.h:35`, `creature.h:30`; creature pace is per-template `move_delay_ms`).
- **Engine and persistence cadence**: tick 50 ms `:145`, world save 240 s `:151`, durability flush 5 s `:157`, cache recheck
  60 s (`cache_service.h:21`), respawn and ground-sweep checks `:223,225`, persistence worker numbers, hitch warning
  (`timing.h:29`) - measured by the user (`db_off_tick.md` sect. 7).
- **Algorithm shape**: wander goal attempts 8, spawn tile attempts 12, spawn search radius 4, landing radius 30
  (`world_runtime.h:214-219`), regen safety clamps 0.90 and 0.5 s (`:202,318`), hunger divisor 100, key-packing shifts.
- **User rulings**: spell aim tolerance 1 tile (`world_runtime.h:268-270`, "see decisions/server-tuning.md").
- **Shared client/server geometry**: day phase boundaries 0.25 and 0.75 (`day_cycle.h:10-11`); sky band ranges
  (`sky_service.h:134-146`) - the weights are the dial and are already config.
- **Identity**: gold item id 12 (`shop.h:14`); the starting map and faction home maps (`world_runtime.h:285-286`,
  `spawn.h:12`) - a map reference in a config file collides with the int-key rule (question 7).

### 3.10 Count

27 proposed keys from hardcoded values: **high 4** (attack_min_seconds, attack_variance_ms, shop.buyback_markup,
shop.repair_rate), **medium 9** (wander_stay_chance, sleep_grace_seconds, activation_view_percent, respawn_jitter_ms,
weapon_wear_per_hit, armor_wear_per_hit, revive_hp_fraction, arrival_grace_seconds, creature_defense_softness), **low 14**
(save_cycle_seconds, decision_interval_seconds, level_up_full_heal, four spell-success keys, cast_range_floor_tiles,
beat_step_fallback_ms, composed_speed_floor, buyback_pool_max, chat.rate_period_seconds, chat.rate_burst).

## 4. Hot reload

### 4.1 Classes

- **live** - safe to swap between ticks: the runtime reads the value from its config copy at the point of use, and no live
  object stored a derived number.
- **live with care (care)** - live state holds copies or stamps; the swap must say what happens to them (4.2).
- **restart** - ports, credentials, schema names, paths, anything sized or opened at boot.

| group | live | care | restart | total |
|---|---|---|---|---|
| process (incl. database) | 2 (`max_players`, `sim_report_seconds`) | 0 | 12 | 14 |
| combat | 44 | 14 | 0 | 58 |
| experience | 1 | 5 | 0 | 6 |
| ground_items | 2 | 2 | 0 | 4 |
| sky | 8 | 3 | 0 | 11 |
| chat_log | 2 | 1 | 1 | 4 |
| **existing total** | **59** | **25** | **13** | **97** |
| proposed (section 3) | 22 | 5 | 0 | 27 |
| **all** | **81** | **30** | **13** | **124** |

Combat tally: live = hand min and max (2), dash and critical bonus (2), corpse linger (1), stamina (4), regen scalars and
weight maps (24), pvp (2), criminal brand and decay (2), spells (7); care = crit range and swing time (2), the three pool maps
and `hunger_max` (4), stat caps, STR bonus, defense k and cap (5), criminal window (1), summon lifetime and resurrect offer (2).
Restart (13) = the 12 process keys plus `chat_log.directory`. The 4 Debug-only keys are restart and not counted.

### 4.2 What the care keys hold, and what the swap must do

| keys | what holds a copy | swap rule |
|---|---|---|
| `max_hp`, `max_mp`, `max_sp` | `client_session.max_hp/mp/sp` (`recompute_max_pools` `world_runtime.cpp:4243`), current pools clamped on enter (`:781-783`) | after the swap recompute every entered session, clamp currents to the new maxima, push `send_player_vitals` (`:2745`) and the HP broadcast |
| `hunger_max` | `session.max_hunger` (`:792`) | refresh each session, scale or clamp current hunger, push vitals |
| `stat_caps.*`, `str_damage_bonus_max`, `defense.*`, `hand.*`, `attack_swing_ms`, `hand.crit_attack_range`, `experience.max_level`, `points_per_level` | the client stores them at enter-world (`in_game_screen.cpp:693-710`) | push (4.5); raising is safe, LOWERING a cap strands characters (section 6) |
| `attack_swing_ms` | `session.settled_at_seconds` and `last_attack_seconds` stamps (`:3980,2482`) | the next swing uses the new value; no stamp rewrite needed |
| `experience.base/exponent/curve_factor/max_level` | `level_table m_levels` (`world_runtime.h:2250`), each character's stored in-level experience | rebuild the table, then `grant_experience(session, 0)` per session (it re-evaluates levels and always pushes the bar, `:4250-4299`) |
| `experience.points_per_level` | `earned = creation + ppl * (level - 1)` is recomputed ON ENTER (`:738-745`) | changing it grants or removes unspent points retroactively at next login; decide before shipping (question 4) |
| `ground_items.lifetime_ms`, `owner_protect_ms` | each ground item holds its own `despawn_at` and `owner_protect_until` (`:3114-3115`; boot clamp `:2922`) | applies to NEW drops only; say so in the log line |
| `criminal.mutual_combat_window_seconds` | `aggression_mark.expires_at_seconds` (`world_runtime.h:396-402`) | new marks only |
| `spells.summon_default_lifetime_ms` | `npc.expires_at_seconds` (`:4943`) | new summons only |
| `spells.resurrect_offer_ms` | `resurrect_offer_expires_seconds` (`:4970`) | pending offers keep their expiry |
| `sky.day_cycle_seconds`, `day_percent`, `night_percent` | `m_day_phase_seconds`, `m_night_phase_seconds`, wire durations, derived once (`sky_service.cpp:94-131`) | `sky_service` needs a `reconfigure` that re-derives them; clients follow on the next clock push (<= `clock_push_seconds`) |
| `chat_log.enabled` | an opened directory and buffer (`chat_log.cpp:306-335`) | off is immediate; on needs the directory opened (treat as restart-to-enable) |
| `shop.buyback_markup`, `repair_rate`, `cast_range_floor_tiles`, `beat_step_fallback_ms` | client price math, server spell definitions copied at load | needs the client push (shop) and the HB-0253 spells reload (spell keys) |
| spawned creatures (any future `creatures.*_scale`) | `npc` copies damage, delay, radii, hp, defense at spawn (`init_npc_from_template` `:11031-11045`, `roll_creature` `:11070-11074`) | new spawns only, unless the user wants a re-roll option (same rule as HB-0253) |

I found no code that stores a reference to a config member across ticks (grep of `&m_combat`, `&m_leveling`, `&m_ground`,
`&m_levels` in `world_runtime.cpp` at HEAD: none); `regen_pool` receives `m_combat.regen_*` by const reference for one call
only. That is a grep, not an exhaustive audit.

### 4.3 How the server could notice a change

| option | how | pros | cons |
|---|---|---|---|
| **A. mtime poll on the existing 60 s check** | in the tick's `cache_recheck_interval_seconds` slot (`world_runtime.cpp:12388-12394`) `last_write_time` the file; on change read, hash, parse | no new thread or platform API; one `stat` per minute; lands in the same place as HB-0253's reload and obeys the same "server first, then clients" order; trivially portable | up to 60 s from save to effect, slow for a balancing loop; a save mid-write must be debounced |
| **A2. same, own faster timer** | a separate 2-5 s `last_write_time` poll on the tick, independent of the cache sweep | near-instant for the designer; still one `stat` per poll; reads the file only when the stamp moved | one more timer; a short interval needs the debounce rule below |
| **B. file watcher** | `ReadDirectoryChangesW` (Windows) or inotify | immediate | Windows-proprietary (project rule: minimize them); editors fire several events per save, so it still needs a debounce; a watcher thread is a new thread (R5 discipline: completions on the tick); more to test than a poll |
| **C. admin command** | a GM or console command `reload config` | explicit, atomic, auditable, can report a diff to the issuer | none exists (`db_off_tick.md:504-507`: "There is no admin command system yet"); the user deferred it; the designer must remember to run it |

Common to all: debounce by requiring the same mtime and size on two consecutive polls before reading; read and parse into a
CANDIDATE (never `load_or_create`, 2.7); a candidate that fails to parse, fails type checks or fails validation is refused
whole with one error line naming the key and the running config stays; an unchanged content hash is a no-op (touching the file
reloads nothing).

**Recommendation:** A2 (own timer, 5 s) as the trigger, because balancing is a tight edit-and-watch loop and A's 60 s is
long, with the reload entry point written so C can call it later (the same function, an issuer-specific log line). If the user
prefers zero new timers, A on the 60 s check is correct and strictly simpler, at the cost of the delay. B is not recommended.

### 4.4 The swap

1. One `parse_world_config(json) -> {config, errors, warnings}` that owns every block and never throws (catch `type_error`
   per key, as `parse_chat_log_config` does but WITHOUT resetting the block).
2. A key table in code (`path, default, unit, range, reload class, description`) as the single source for the default file,
   range validation, unknown-key warnings in EVERY block, and the diff below. It replaces the three copies of each default
   (2, intro) and extends the combat round-trip test to all blocks.
3. The tick-boundary swap: replace `m_combat`, `m_leveling` (rebuild `m_levels`), `m_ground`, the sky config
   (`sky_service::reconfigure`), `chat_log` retention and compress, `m_max_players`, the proposed creature and shop fields;
   run the per-key care actions of 4.2.
4. Log one line per changed key (`config: combat.regen.mp.amount_min 9999 -> 2 [live]`) and ONE warning per changed restart
   key (`ignored until restart`). Keep the previous config for a one-step "revert" if a swap hook fails.
5. HB-0253's rule (user, 2026-10-01: "the server should update, then send the update to the clients"): its in-flight design
   (`content_reload.h:107-122` in the working tree: `build()` on the reader, `apply()` on the tick, a `swapped` hook for live
   copies, `push` after every swap, a refused group keeps its old catalog) is the model. The config reload is simpler (a file,
   no reader thread needed) but must call its client pushes strictly AFTER the swap, and refuse whole on a fault.

### 4.5 What the client needs, and the push

Eleven config values reach the client once, in `world_enter_response` (`world_runtime.cpp:885-907`), stored at
`in_game_screen.cpp:693-710`, and no later message re-sends them (only hunger via `vitals_update`, `:8835`). Without a push
a connected client keeps the old numbers until it re-enters:

| config key | client use | today |
|---|---|---|
| `combat.stat_caps.per_stat` | stat allocation UI bound, character sheet | enter only |
| `experience.points_per_level`, `experience.max_level` | allocate dialog, level display | enter only |
| `combat.hunger_max` | hunger bar | enter, then `vitals_update` carries `max_hunger` |
| `combat.attack_swing_ms` | swing animation and attack pace | enter only |
| `combat.hand.crit_attack_range` | attack cursor reach for criticals | enter only |
| `combat.hand.base_damage.min/max`, `str_damage_bonus_max` | character sheet damage range | enter only |
| `combat.defense.k`, `defense.cap` | character sheet mitigation | enter only |
| pool maxima (derived from the `max_*` maps) | bars | pushed by `vitals_update` and `entity_experience` when the server recomputes |
| `experience_next` (derived from the curve) | experience bar | pushed on every gain only (`:4288-4299`) |
| `shop.buyback_markup`, `repair_rate` | displayed prices and quantity stepper (shared constants, `shop.h`) | compile time; needs a carrier (not determined whether `shop_open`/`shop_state` has spare fields; not read) |
| `sky.*` | none: `world_clock` (every `clock_push_seconds`) carries the phase durations, `map_weather` the levels | automatic |
| ground item windows | none: `owner_protect_until` rides each `ground_item_appeared` | automatic |

Everything else (creature behaviour, regen, wear, chat rate, PvP gates, criminal, summon dials, revive, spell success)
is server-only and needs no push. Delivery options for the eleven: a small new `combat_rules_update` message (also sent at
enter, replacing the scattered `world_enter_response` fields in time), or a new cache resource built from the file instead of
the database (the cache machinery reads `hb_world`, so that is a larger change). Question 6.

## 5. Comments in the config files

The user wants real comments in the JSON files that outline what is hot reloadable plus a brief description. Facts checked:

- **The C++ loader accepts comments.** `config.cpp:31`: `nlohmann::json::parse(in, nullptr, true, true)`, the last argument
  being `ignore_comments` (`//` and `/* */`). The login server uses the same loader (`loginserver/app.cpp:739`).
- **The generated file has none.** A missing file is written with `defaults.dump(...)` (`config.cpp:14-15`), which emits no
  comments. The defaults table in `app.cpp:44-148` carries code comments, but they never reach the file.
- **Strict readers break.** PowerShell 5.1's `ConvertFrom-Json` REJECTS both comment forms (run here, 5.1.26100: "Invalid
  object passed in, ':' or '}' expected"), and Python's `json.load` rejects them too (also run here: "Expecting property name enclosed in double quotes").
  `ConvertTo-Json` round trips drop comments.

Every reader or writer of the server json files in the tree (grep of `src/`, `stage/` and `.claude/docs`, 2026-10-01):

| file:line | tool | does | needs for a commented file |
|---|---|---|---|
| `src/tools/scripts/db_schemas.ps1:92` (`Get-HbDbConnection`) | PowerShell 5.1 | `ConvertFrom-Json` of `bin\server\worldserver.json` for the `database` block; used by `db_snapshot.ps1` (4 calls), `db_migrate_verify.ps1:438`, `handoff_verify.ps1:80`, `load_measure.ps1:109`, `world_boot_verify.ps1:83`, `world_self_test_verify.ps1:56` and `db_schemas.ps1` itself | **breaks today** on a comment: strip comments before parsing (one string-aware `Read-HbJsonc` helper in `db_schemas.ps1`) |
| `src/tools/scripts/dev_servers.ps1:61` (`Get-DatabaseEndpoint`) | PowerShell 5.1 | own `ConvertFrom-Json` for host and port (does not dot-source `db_schemas.ps1`) | **breaks**: the supervisor would fail to start; same helper (dot-source it or duplicate the 10 lines) |
| `src/tools/scripts/extract_world_seed.py:428` | Python | `json.load` of `--config` (default `bin/server/worldserver.json`, `:111,724`) for the `database` block | **breaks**: tolerant reader |
| `src/tools/agent_mcp/hb_driver/player_db.py:58` via `common.read_json_file` (`common.py:66-69`, `utf-8-sig`, `json.load`) | Python (MCP bridge) | reads the `database` block; callers `hb_flow.py:59,209,214` | **breaks**: put the comment stripper in `read_json_file` (it also serves `client.json` and identity files, which have none: harmless) |
| `src/tools/scripts/verify_servers.ps1:44` (`Write-VerifyJson`, `ConvertTo-Json`) | PowerShell 5.1 | WRITES fresh configs, but only into test directories (`world_boot_verify.ps1:111-113`, `db_migrate_verify.ps1:283,458`, `handoff_verify.ps1:107-108`, `load_measure.ps1:137-138`, `world_self_test_verify.ps1:74`) with a few keys plus the `database` block | **nothing**: it never touches `bin/server` and the server fills the rest from defaults (`config.cpp:33-35`) |
| `src/shared/util/config.cpp:14-15` | C++ servers | writes the default file when missing | decide the generation approach below |
| docs: `.claude/docs/environment.md:191,247,288` | - | prose and a command line using `--config bin/server/worldserver.json` | none |

Nothing else reads or writes `worldserver.json` or `loginserver.json` (no CI, no vcxproj step: `server.vcxproj:116` mentions the
deployed folder only; `deploy_assets.ps1` does not copy the json). Not determined: whether the user, or the MCP workbench,
rewrites `bin/server/worldserver.json` through `ConvertTo-Json` by hand (the file's double-space style suggests it was).
Any such rewrite would erase the comments; the rule is "edit the live file as text".

### 5.1 Proposed convention

One `//` line per key, or one line per block when the keys share a unit and a rule. Each comment gives: a brief description,
the unit, the sane range, and a reload tag in square brackets, placed on the line above the key it describes. Tags:

- `[live]` - applied on the next reload, nothing else needed.
- `[live: new <thing> only]` - applied on reload but existing objects keep their old value (for example `[live: new drops only]`).
- `[live: clients re-sent]` - applied on reload and pushed to connected clients (section 4.5).
- `[restart]` - read once at boot; a reload logs "ignored until restart".

Example (regen and combat; defaults shown, `mp` as in the table):

```jsonc
{
    // Combat tuning. Pool formulas, damage, regen, caps.
    "combat": {
        // Bare-hand damage roll in HP, inclusive; a worn weapon replaces it. [live]
        "hand": { "base_damage": { "min": 1, "max": 5 },
        // Tiles a critical strike reaches (basic attacks reach 1). Range 1-6. [live: clients re-sent]
                  "crit_attack_range": 2 },
        // Milliseconds per melee swing and the minimum gap between swings. Range 200-2000. [live: clients re-sent]
        "attack_swing_ms": 600,
        // How long a slain creature's body stays before it is removed. Seconds, 0 or more. [live]
        "corpse_linger_seconds": 1.5,
        // Max HP = sum of (stat or level) x weight, floored, at least 1. Terms: str vit dex int mag spi agi level.
        // [live: pools recomputed and pushed for connected players]
        "max_hp": { "vit": 3.0, "str": 1.8, "spi": 1.2, "level": 2.0 },
        "regen": {
            "mp": {
                // Wait between regen ticks is rolled in [min, max] ms, then shortened by the "interval" weights.
                // The wait already rolled finishes first. Range 500-600000. [live]
                "interval_min_ms": 15000, "interval_max_ms": 25000,
                // Points restored per tick, rolled in [min, max], then raised by up to amount_bonus_max. [live]
                "amount_min": 1, "amount_max": 3, "amount_bonus_max": 2.0,
                // Largest fraction the interval weights can cut from the wait. 0 to 0.9. [live]
                "interval_cut_max": 0.40
            }
        },
        // Per-stat and total stat ceilings. Lowering one locks out characters above it. [live: clients re-sent]
        "stat_caps": { "per_stat": 200, "total": 560 }
    },
    // Where files and sockets live. Read once at boot. [restart]
    "port": 12201
}
```

### 5.2 Real comments versus a `_doc` sibling key

| | real `//` comments | `_doc` / `_note` string keys |
|---|---|---|
| lives beside the key it describes | yes, one line each | a sibling key per entry, or one `_doc` object per block, far from the value |
| survives strict tools | no: PowerShell 5.1 and Python `json.load` fail (both run, section 5); a `ConvertTo-Json` or `json.dump` rewrite erases them | yes, they are data |
| pollutes the data | no | yes: every parser sees the keys, so unknown-key warnings must exempt them and `merge_patch` merges them; the combat unknown-key check (`combat_config.cpp:119-173`) would flag each one |
| can comment a value out for an experiment | yes | no |
| diff and review noise | one line per key | one extra key per entry |
| needs code | tolerant readers in 4 places (table above) and a decision on generation | exemptions in every unknown-key check |

Real comments are preferable: the user asked for them, the loader already accepts them, they leave the data model alone, and the
tolerant-reader cost is bounded (four call sites, all reading only the `database` block). `_doc` keys are the fallback only if
a strict-JSON tool is introduced that cannot be taught to strip comments.

### 5.3 How the commented file comes into being

| approach | how | trade-off |
|---|---|---|
| **A. generated from the code's key table** (4.4 item 2) | the first-run writer emits the defaults WITH the table's description, unit, range and reload tag, via a small custom emitter (nlohmann `dump` cannot write comments) | one source for default, description and reload class, so the comment can never disagree with the validator or the diff; costs the emitter (my estimate: about 100 lines) and the table |
| **B. tracked commented template** | `stage/server/worldserver.template.json` (comments included) deployed when the live file is missing; the server writes nothing | simplest to author; a second copy of every default that can drift, so it needs a self-test comparing it with `default_config()` (the combat round-trip is the precedent, `combat_config.cpp:496-535`) |
| **C. hand-commented live file only** | comment `bin/server/worldserver.json` by hand; nothing generated | fastest; every fresh checkout or first run is uncommented again |

Recommendation: A for the long run, B as the bridge (it also fixes 2.5: the template lists every key, so the live file is no
longer a partial view), and a loader rule that the live file may be a delta (`merge_patch` already makes a short file legal).
Because `config.cpp` merges defaults under the file, comments in the live file are never read back or rewritten by the server.

## 6. Risks and validation

A bad value that the current parsers accept (or throw on), and the validation a live swap needs BEFORE it replaces the
running copy. The rule for all groups: validate the whole candidate; on any fault keep the running config and log the key.

| group | bad value | what it does | validation before a swap |
|---|---|---|---|
| combat swing and damage | `attack_swing_ms` 0 or negative; `hand.base_damage` negative; `min` above `max` | swing floor vanishes (`:2482`); negative damage heals; inverted range returns `min` (`rng.h:25-27`) | `attack_swing_ms` 100-5000; `min >= 0`, `max >= min`; flat bonuses 0 or more |
| defense | `defense.k` 0 or negative; `cap` outside 0-1 | k 0 gives mitigation 1 then the cap; negative k exceeds 1 or divides by zero (`:3464`); `cap` is already clamped | `k >= 1`; keep the clamp |
| STR bonus | negative `str_damage_bonus_max` | damage falls with STR | 0 or more |
| pools | all terms zero, or a 0 weight map | max HP 1 (the `max(1, ...)` floor, `combat_config.cpp:209`); on a live swap every player drops to 1 hp | at least one positive term; warn when a pool's value at stat 10 falls below, say, half of its old value |
| hunger | `hunger_max` 0 or negative | `max_hunger * percent` is 0 everywhere; vitals divide in the client (`in_game_screen.cpp:10164` guards 0) | `>= 1` |
| regen | `interval_max_ms <= 0` | regeneration stops for that pool (`:12085`); `interval_min_ms` 0 floors to 0.5 s (`:318`) | `500 <= min <= max`; `amount_min >= 1`, `amount_max >= min`; `0 <= cut <= 0.9`; shares sum 1.0 (already warned) |
| stat caps | `per_stat` or `total` below what existing characters hold; `total < per_stat` | `world_enter_response` rejects the character with `server_error` (`:722-733`): they cannot log in | refuse to LOWER a cap below the highest stored stat unless forced; `total >= 7 x 10 + 10` |
| experience | `max_level` below online levels; huge `exponent` | bar sits full, no advance; table clamped by `leveling.h:12-14` | rebuild the table off to the side, check `bracket(level)` for online players, warn on a lowered cap |
| criminal and PvP | window negative | refused already; `0` disables exemptions (`:3519`) | keep |
| spells | summon dials | validated already (`combat_config.cpp:371-483`) | reuse as is |
| ground_items | `per_tile_max <= 0`; `lifetime_ms <= 0`; `inventory_item_max <= 0` | no drop is ever placed (`:3101`); items despawn on the next sweep; nobody can pick anything up but currency (`:3298`) | `per_tile_max >= 1`, `lifetime_ms >= 1000`, `owner_protect_ms >= 0`, `inventory_item_max >= 1` |
| sky | zero or negative intervals, `day_percent` 0 | already refused or normalized (`sky_service.cpp:44-63,94-124`); a non-number weight throws | wrap the parse; reuse the rules |
| chat_log | wrong type | the whole block silently becomes defaults (`chat_log.cpp:298-302`), which could re-enable a disabled log | keep the running block on error |
| process keys | any change | ignored with one warning (restart class) | list of restart keys from the key table |
| proposed creature dials | `attack_min_seconds` 0 or negative; `attack_variance_ms` above the delay; `wander_stay_chance` outside 0-1; `activation_view_percent` below 100 | creatures attack every tick; negative rest; creatures wake only after they are visible (a pop-in the user fixed on 2026-09-30) | `attack_min_seconds >= 0.1`; variance 0..2000; chance 0-1; `>= 100`; `sleep_grace_seconds >= 0` |
| proposed wear and revive | `weapon_wear_per_hit` negative; `revive_hp_fraction` outside (0, 1] | gear repairs itself; over-max HP | `>= 0`; (0, 1] |
| proposed shop | `buyback_markup < 1`; `repair_rate < 0` | selling and re-buying earns gold; negative repair cost | `markup >= 1.0`, `rate >= 0`; push to clients BEFORE accepting a transaction at the new price |
| proposed chat | `rate_period_seconds <= 0` | division by zero in the bucket (`:10831`) | `> 0`; `rate_burst >= 1` |

Cross-cutting: type checks per key (a string where a number is expected), unknown-key warnings in every block (2.8), refuse
whole on any error, one atomic swap, and a log of the effective diff. Also never reload the `database` block (the file holds
credentials; TEST and PROD builds refuse them in the file, `database_config.cpp:155-185`).

## 7. Recommended first batch and open questions

### 7.1 First batch

Everything below is server-only and live, so it needs no client change. Items 1-4 are the mechanism; keys 5-18 ride it. The 59
existing live keys reload with the mechanism at no extra cost, and the 25 care keys follow in batch 2 with the client push.

| # | item | why first |
|---|---|---|
| 1 | candidate loader (never defaults on error), `parse_world_config`, per-key type checks, whole-candidate validation (section 6 ranges) | without it a live reload is unsafe (2.7) |
| 2 | the key table (default, unit, range, reload class, description); unknown-key warnings in every block | one source for validation, the diff and the comments (4.4, 5.3) |
| 3 | trigger: mtime poll plus debounce plus hash (4.3 A2 or A), tick-boundary swap, per-key diff log | the user's "settings should trigger a hot reload" |
| 4 | comment convention, a tolerant reader for the four tool call sites, a commented template (5.1-5.3), and reconciling the live file with the defaults (2.5, 2.6) | the user's request for comments; makes the file a full view |
| 5-6 | `creatures.attack_min_seconds`, `creatures.attack_variance_ms` | the two biggest hidden creature-DPS dials (3.1) |
| 7 | `creatures.wander_stay_chance` | feel of idle creatures |
| 8 | `creatures.sleep_grace_seconds` | HB-0248 follow-up, one constant |
| 9 | `creatures.activation_view_percent` | the radius under evaluation in HB-0248; already a mutable member (`world_runtime.h:2324`) |
| 10 | `creatures.respawn_jitter_ms` | spawn rhythm |
| 11 | `players.arrival_grace_seconds` | HB-0151 value, measured, now tunable |
| 12-13 | `combat.durability.weapon_wear_per_hit`, `armor_wear_per_hit` | gear economy, with no client mirror |
| 14 | `combat.death.revive_hp_fraction` | the only death rule that exists, hardcoded to full |
| 15 | `experience.creature_defense_softness` | shapes every kill reward |
| 16 | `experience.level_up_full_heal` | a design switch, one line |
| 17-18 | `chat.rate_period_seconds`, `chat.rate_burst` | operational throttle |

Batch 2 (with one client push and the HB-0253 spells reload): the 25 care keys, `shop.buyback_markup`, `shop.repair_rate`,
the cast-range floor and the beat fallback. Batch 3 (low, optional): the spell-success formula, save
cycle, decision interval, buy-back pool size, composed speed floor.

### 7.2 Open questions for the user

1. **Trigger and cadence.** A2 (own 2-5 s mtime poll), A (the 60 s check shared with HB-0253), or A plus an admin command later?
   Balancing wants seconds; HB-0253's consistency wants one timer.
2. **Global rate dials** (`creatures.damage_scale`, `hp_scale`, `respawn_scale`): wanted? They are new behaviour. And do they
   apply to live creatures or to new spawns only (HB-0253 rule: new spawns only unless a re-roll is asked for)?
3. **Lowering a stat cap or the max level below what characters hold.** Refuse the reload, warn and keep the old value, or allow
   it (and accept that over-cap characters cannot enter, `world_runtime.cpp:722-733`)?
4. **`experience.points_per_level` is retroactive at next login** (`:738-745`). Intended, or should a change apply only to levels
   gained afterwards?
5. **Comments.** Real `//` comments with tolerant readers (recommended), or `_doc` keys? Approach A, B or C for the template?
   Should the live `bin/server/worldserver.json` become a short delta file over a full commented template (which also ends the
   hidden-keys problem of 2.5)?
6. **Client push.** A new `combat_rules_update` message (also used at enter), or a cache resource built from the file? And is
   there room in `shop_open` / `shop_state` for the shop rates (not determined; not read)?
7. **Home maps in config.** Faction revive maps and the start map are code constants; a config key naming a map collides with
   the "int keys except localization" rule, so it would be a map id. Put them in config, or leave them in `hb_world`/code?
8. **Missing rules (3.8).** Which of hit/crit rolls, death penalty, loot and gold, hunger drain and buy-back expiry should be
   built before their keys exist? Until then `creatures.gold_*`, `regen_*` and `base_crit_*` are authored and ignored
   (retire-what-is-unused rule: delete them or build the rule).
9. **The live file's dev values** (dash 5, critical 10, summon radius 2, bag 1000, MP regen) are tracked. Keep them tracked, or
   move local tweaks out of the committed file?
10. **Which sanctioned "care" behaviours** you accept for new-only values (ground lifetime, summon lifetime, criminal window):
    log "applies to new items only" and move on, or sweep existing ones to the new value?

## Discrepancies noticed on the way

- The comments claim `parse_combat_config` and `parse_sky_config` "never throw" (`combat_config.h:157-158`,
  `sky_service.h:49`); `json::value()` throws on a wrong-typed value (2.7). Not fixed here (audit is read-only).
- `app.cpp:44-148` carries comments describing each key that never reach the generated file (`config.cpp:14-15`).
- The survey's line numbers for `world_runtime.h` constants (`:241-242` for the creature attack pair) are one line off against
  HEAD (`:242-243`); this document uses HEAD.
- `world_runtime.cpp`, `world_runtime.h`, `app.cpp` and the service files carry uncommitted HB-0253 work (and an untracked
  `content_reload.h/.cpp`) that was changing while this audit ran; every cite here is HEAD 76e1ad3.
