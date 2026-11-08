## Creatures drop items and gold, every kill counts, spell damage pays experience, Blizzard rains as impacts, and frames run smoother

### SQL

**Added (HB-0887)**
- `hb_player` tables `stack_balances` (one balance per holder per stackable type, holder kinds 1-6 plus world source 7 / sink 8 by reason; CHECK `quantity > 0`, absence = 0; CASCADE key to world `items`), `stack_ledger_types` (the types the ledger covers; `opened_at` NULL = opened by 0009) and `stack_corrections` (one row per mismatch, grace or enforce). Stackable = `affix_id IS NULL AND max_stack <> 1` (gold and `enemy_kill_token` included).
- `flag_events.flag_kind` widened to 1-2 (`retire_check("flag_kind = 1")`); `stack_correction_id` (NO ACTION key, tied to kind 2 by a CHECK).
- `hb_gamedata.ground_items.placed_by_character_id` (SET NULL key, indexed), after `owner_protect_until`.
- `hb_player` data migration `0009_stack_ledger_opening.sql` (0.4.5-alpha): opening balances for bags, storage and letters (letter attachments and `mail_letters.gold` summed per letter and item), then the world's opening source per type. Applied on DEV 2026-11-07 (snapshot `20261107-022142-hb0887-before-boot`): on a copy of the live rows it opened 88 bag balances over 28 types, 1,114,298 units, equal to the live stacks.
- HB-0889: `hb_player.ledger_audits`, one row per item type found out of balance. `ck_ledger_audits_drift` requires `drift = minted - destroyed - held AND drift <> 0`, so a clean audit writes nothing. `item_id` is a CASCADE key to world `items`.
- Schemata vendored at v0.1.0-rc.28 (SCH-0065, `2eea23ee`; additive, both configurations 0 warnings). `database::select_grouped(table, group_columns, aggregates, where)` composes `aggregate_rows` (sum, count, count_all, minimum, maximum); an integer SUM reads as int64, and a failure is told from an empty result by `last_failure()`. Measured at 200k balance rows: the gold per-type read 209 ms, the type list 57 ms, one kind's holders 96 ms.

**Added (HB-0886)**
- `hb_player` tables `account_tokens` (`BINARY(16)`), `connection_ledger` (`BINARY(32)` part digests, an index per strong part and `(account_id, outcome)`), `account_bans` (lifts recorded, never deleted), `banned_machine_parts` (`(part_digest, part_kind)` index); `flag_events.connection_id` in the who group with its key. `table_builder::fixed_length()`.
- Data layer: `greater_than` (with `count`), a filtered `max_of`, and `is_null` updates.
- hb_world `0214_ban_commands.sql` (0.4.5-alpha): chat commands 19 ban, 20 unban, 21 baninfo with their help and reply text; carries the content-hash lines, so `world_boot_verify` step 5 passes again.

**Added (HB-0885)**
- `hb_player` tables `item_provenance` (origin, the one live holder, last toucher), `item_quarantine` (pulled duplicate copies awaiting GM review), `flag_events` (one row per account and character flag; counts read from it).
- `hb_gamedata` `ground_items` and `buyback_history` gain a nullable `item_uid` with an index and a foreign key to `hb_player.item_provenance` (cross-schema keys X27, X28; applied by an ordinary boot, no destructive opt-in).
- `hb_player` data migration `0008_item_provenance_backfill.sql` (0.4.5-alpha): provenance for every whole item already held, origin unknown. Applied on DEV 2026-11-06 (snapshot `20261106-220112-hb0885-before-boot`).

**Added (HB-0883)**
- hb_world `0211_blizzard_impacts.sql` (0.4.5-alpha): Blizzard's damage (o1) and chill (o2) outcomes move from target 5 to the new `impact_line` (6); its aim-3x3 (o3) and aim-tile (o4) outcomes are deleted.
- World model: `spells.impact_lead_ms` INT NOT NULL DEFAULT 0, CHECK >= 0, after `beat_step_ms`. hb_world `0212_blizzard_impact_lead.sql` sets it to 280 for Blizzard (id 7).
- hb_world `0213_blizzard_description.sql` (0.4.5-alpha): `spell.blizzard.description` enUS describes the impacts and splash (user-approved text).

**Added**
- World model (HB-0875): tables `drop_lists` and `drop_list_entries`; creature reward columns `primary_drop_list_id`, `secondary_drop_list_id`, `drop_passes_min/max`, `gold_drop_chance` DECIMAL(5,4), `gold_drop_min/max` and `drops_nothing`. `gold_min` / `gold_max` stay, unread, because the 0110 / 0120 / 0162 / 0201 baselines still write them.
- hb_world `0207_creature_drop_flags.sql` (0.4.5-alpha): `drops_nothing` on creatures 7, 8, 49, 56, 57, 58, 101, 102, 103, guarded by (id, internal_name); `gold_drop_chance` 0.21 elsewhere.
- hb_world `0208_creature_gold_drops.sql` (0.4.5-alpha): gold ranges for 53 creatures, slime 1-4 up to Abaddon about 400-1600 per pass (k = 0.8974).
- hb_world `0209_creature_drop_lists.sql` (0.4.5-alpha): 80 drop lists, 1262 entries, authored from the helbreath.net item-to-creature lists for items we have. Creature parts are in the primary list of the creature that naturally drops them; recipes are secondary drops by their reagents' region at 1-2% per kill, scaled per pass on multi-pass creatures.
- `stage/server/db/dev/affix_drop_test_fixture.sql`: a hand-run DEV fixture that gives hatchet, short sword and rapier affix store 1 and the wooden, leather and targe shields store 2; its revert block sets them back to NULL.
- Per-id changed-checksum accept (HB-0879): `side_options::accept_changed_migrations` (a list of migration ids) maps to Schemata's `MigrateOptions::accept_changed`. It is DEV only (refused by `policy_admitted` elsewhere), and each schema receives only the ids in its own listing. The live `apply_pending_data_migrations` call passes an explicitly empty list.

**Changed**
- Schemata re-vendored from rc.24 to v0.1.0-rc.27 (`030da394`). `MigrateOptions` and `StartupOptions` grew, so everything is rebuilt; rc.25 and rc.26 had no API change. A CHECK on a new column with a numeric default now applies in one ensure (SCH-0058, SCH-0063).

**Changed**
- hb_world `0210_spell_damage_grants_experience.sql` (0.4.5-alpha; HB-0881): `grants_experience` = 1 on every non-field spell damage outcome, Blizzard's included; 0 on the field outcome sets 41-46.

### Server (login/world)

**Added (HB-0887, stackable ledger)**
- Every gain, spend and move of gold or another stackable posts both holders' balances in the move's own atomic unit (one 2-row upsert, a key delete at 0). A per-pass settle compares each touched holder's stack with its balance: grace (default, `ledger.enforce` false, live reload) adopts and records a `stack_corrections` row; enforce sets the stack back and flags it (`flag_kind` 2). The world-entry and inbox loads are checked too.
- A spend the ledger cannot cover is refused before anything changes (repair included) and recorded (check point 4); a giver short of its balance passes on only what it held.
- A refused unit's postings are taken back on the tick and its balances rewritten at once; a refusing database backs off 30 s. A leaving character's balances stay in memory until its last write has landed.
- F1: a script-raised gold pickup is refused (no gold minted). Gold picked back up off your own pile no longer counts toward statistics; ground piles record who placed them.
- Server-wide audit (HB-0889): at boot and every `ledger.audit_minutes` (default 15, live), each type must have minted minus destroyed minus held equal to 0. Each read is one persistence-worker job, never on the tick. A drift writes a `ledger_audits` row and raises sink 15 or source 17, so the next audit reads clean. It never changes a player stack, in grace or enforce. A read that overlapped a refused ledger write is discarded and read again, at most 3 tries per type (and for the type list) per cycle. A refused re-write holds the reads at most 90 s, and a job with no answer is given up after 600 s, so every cycle finishes.
- Orphan sweep (HB-0889), every cycle: balances whose holder is gone (deleted characters, accounts, letters, buy-back rows; ground piles and treasuries checked in memory) are burned to sink 12 holder_gone, with one info line per sweep and no correction row. Loaded holders, and characters whose entry is under way, are left alone. The sweep marks only characters it actually burned from as written, and their write entries are pruned behind the burn (HB-0890), so that table no longer grows by one entry per deleted character.
- No player-forgeable value decides a ledger opening (HB-0893): the boot that changes a type's coverage (joining or made whole) settles every holder of it in one atomic unit with the `stack_ledger_types` change, offline bags, storage, letters, letter gold, buy-back, piles and treasuries included; a no-balance stack at entry, buy-back included, is always a world-entry correction (the row's `last_updated` no longer counts). A refused boot unit falls back to lazy opening for those types only, this run, at WARN. The boot split of a type made whole respects letter capacity (gold counts as one of the 5 slots) and bag capacity; overflow arrives in "Items returned" system letters of at most 5 attachments, one unit each. A per-boot buy-back catch-up was built and dropped in review (a standing hole). DEV measured 0 legacy rows needing a catch-up; 5 legacy buy-back stacks each record one grace correction at their seller's next entry.
- A whole item with no provenance, or extra units on one whole row, is quarantined and its holder flagged kind 1 instead of adopted; a whole ground row with no id is quarantined at boot (HB-0892). Every whole-item creation path writes provenance in the item's own unit (inventory in the contract). Boot reads go through a row source; `self_test_ledger_boot` drives whole boots. Still open: a whole buy-back row with no `item_uid` is adopted at entry (HB-0894, 20 legacy rows).
- Delayed entry (HB-0890): a world entry whose character was written while its preload read was queued (it played and left, or the sweep burned its rows) is read again, up to `preload_rereads_max` (2) times, instead of failing with `server_error`; past the cap it fails as before. A read plus its queue wait was about 30 ms p50 (P4), well inside the login server's 5 s reply window. No protocol change.
- A refused world-entry ledger opening marks the balances it put back as untrusted until the next settle checks them (HB-0890, R10 c). In enforce mode that settle adopts the stack instead of granting a reused id's old balance; a refused settle re-marks only the keys it corrected, and only while the holder keeps the same load generation (a relog in between leaves the fresh bag unmarked), and later drift in the session is enforced as normal.
- Fix (HB-0889): letter, buy-back and ground-pile ids now start past every holder id a balance names. A character or account id handed out again (an AUTO_INCREMENT reset after a table rebuild) no longer inherits the deleted holder's balances: those written more than 10 minutes before the holder's `created_at` are burned to sink 12, at entry and in the sweep. The margin absorbs clock skew between the login and world hosts. Contract `.claude/design/plans/stack_ledger_contract.md` sect. 4.10, which also lists what must close before enforce.
- Self-tests: world self-test (stack ledger: postings, grace and enforce, overdraft, refused unit taken back, entry opening, giver shortfall; audit cases 8-20: totalling, drift both ways, discarded reads, retry caps, timeouts, orphan sweep, id seeding, reused ids, clock skew, no double burn; 21-23: sweep marking and prune, refused opening and its control, preload re-read, cap, cancel and closed link). Live DEV boot: 162 types covered, 28 balances resumed, grace mode, no ERROR.

**Added (HB-0886, connection ledger and bans)**
- The login server keeps a connection ledger: one row per login and world entry (account, character, IP from the accepted socket, build, the 8 salted machine parts, the account-machine id, outcome, machine flag, matched ban). A per-account 128-bit token, minted once, never leaves the server; the account-machine id is HMAC(token, the strong parts).
- Bans: temporary (account, `ends_at`), permanent, and account + machine (always permanent; snapshots the account's machines into `banned_machine_parts`). A login matching 2 or more strong parts of a banned machine is refused; 1 strong part or the full generic set flags it. Fail-closed: a ban read failure refuses with `server_error` and writes no row (user ruling). Banned accounts are also refused character create, delete and password change.
- A ledger row admits exactly one world entry: the account's latest admitted login, same IP, within 30 minutes (`ledger_entry_window_seconds`), spent with an `IS NULL` guarded update; the machine is re-matched at entry.
- GM `/ban <player> [--hours N | --days N] [--machine] <reason>`, `/unban <player> [note]`, `/baninfo <player>` (role 50). The chat-command parser takes `--` flags before a trailing free-text reason (existing commands unchanged); the audit row commits in the ban's transaction. A ban closes the account's world sessions and drops pending entries; preloads and claims are refused until unban or expiry.
- `flag_events.connection_id` records the session of every HB-0885 flag. `machine_salt` lives in `loginserver.local.json` (generated on first run only when no machine history exists; otherwise boot is refused without it).
- `login_request` carries a v1 machine profile (8-16 parts read, first 8 kept, `remaining()` guarded); `login_response` returns `ledger_id`; new refusal codes login 5-7, enter-game 10-11; trailing fields read by result.
- Self-tests: world 4039/4039, login startup 115/115, access 139/139; live DEV check: login, re-entry, a 1-hour ban refused with the suspension text, `/baninfo`, `/unban`, no ERROR and no hardware value or salt in any log.

**Added (HB-0885, whole-item fingerprints)**
- A whole item (`max_stack` 1 or affixed) keeps one id for life: drop, pickup, sale, buy-back and mail no longer re-number it; a whole row is always one unit (legacy multi-unit rows split at boot and entry, extra units minted fresh). The id counter seeds from `player_items`, `item_provenance` and `item_quarantine`.
- `item_provenance` written on 12 creation origins (GM origin_ref = the `chat_command_log` id); 8 hand-offs move its holder in the same atomic unit, guarded on the expected holder. A refused hand-off or an entry duplicate freezes the id and reads every copy: two or more live copies are all quarantined (silent) with a `flag_events` row per holder; one copy is repaired, unflagged. Frozen ids are skipped by crafting inputs, GM `/removeitem` and pool eviction.
- Refused drop, pickup, sale and buy-back undo memory to match the database, gold and pool included. A sale's gold is held (visible, unspendable) until its write lands, so a refused sale always takes it back, offline included (parked with the mail bag).
- 8 destruction paths: equipment keeps provenance as holder 5, anything else deletes it, guarded so a quarantined id is never overwritten. The login character delete settles provenance in its transaction and keeps any id still named by ground, buy-back or quarantine.
- Whole creature drops never lose units on a full tile (a tile without room takes none; the walk moves on).
- World self-test 4028/4028 (16 + 11 new provenance checks); `handoff_verify` pass; R2 proven on real MySQL via the test-only login flag `--self-test-delete-character` (DEF_CLAUDE_TESTING).

**Added (HB-0883)**
- New outcome target `impact_line` (6, `src/shared/game/spell.h`). Behaviour stays `ice_linear`, so Earth Shock Wave and Bloody Shock Wave are unchanged. `collect_line_tiles`' walk was moved, unchanged, into `line_step_tile`.
- `roll_impact_points` rolls one impact list per cast from a dedicated `m_impact_roll`:
  - **Corridor:** one impact per step from `line_start_tiles` to `line_length_tiles`, on the step tile or the minor-axis neighbour nearer the aim (random on a tie), so the band is 3 wide on a straight cast and 2 wide on an angled one.
  - **Zone:** one of the four 2x2 squares holding the aim, then 4 picks with repeats.
  - Off-map impacts are dropped. The list is in the resolve log.
- The damage row (radius 1, splash 50%) and the chill row both read the list. Impacts spend `max_hits_per_target_total` (3); splash never does and is never capped. A past-cap impact still applies the chill row; the `chilled` policy decides whether it takes.
- Aimed more than 3 tiles away, the caster is never hit; within 3 they are fair game, subject to safe mode.
- One `spell_cast_resolved` (0x00BC) beat per impact, layout unchanged, `target_id` = the tile's occupant. Corridor step s lands at `impact_lead_ms + s * beat_step_ms`, zone pick i at `impact_lead_ms + (reach + 1 + i) * beat_step_ms`; the damage takes the same time.
- The loader refuses an unknown outcome target, and multi-strike on `impact_line`.
- New self-test `world_runtime_self_test_impacts.cpp`: band, sides, zone, cap, splash, caster, safe mode, off-map, lead and loader refusals.

**Added (HB-0879)**
- World server flag `--accept-changed-migration <id>` (repeatable, DEV only). A missing id, or one that starts with `--`, is a fatal usage error.

**Added (HB-0875)**
- Drop catalogue (`drop_lists.{h,cpp}`, loaded with content and on a content reload, lists also by name) and `roll_creature_drops` (`world_runtime_drops.cpp`). Each pass rolls primary, secondary and gold. Entries roll rarest first, each against its own chance; ties go to the higher `items.value`, then id; 1.0 entries form one pool rolled last. Drops are placed on the 1999 clockwise spiral (`ITEMSPREAD_FIEXD_COORD`); the cursor advances only when something lands, tiles are tested with `is_passable`, and loot is open. A stack above `max_stack` lands as full stacks plus the remainder.
- Only a kill that resolves to a player drops (`source.player`, else `find_session(source.id)`); summon, dummy and status-tick kills drop nothing.
- Secondary drops land as one batch 1-2 s after death on the same spiral, with blocked tiles rechecked at landing. The corpse is not reaped until they land. If the killer leaves first, they still land; if the map unloads or the server stops in between, they are lost.
- Config `combat.drops.gold_chance_multiplier`, `item_chance_multiplier`, `spiral_ring_limit` (4), `secondary_delay_min_ms` (1000), `secondary_delay_max_ms` (2000), all live. `bin/server/worldserver.json` regenerated.
- Drops use their own `m_drop_roll`, so they never shift the replay seeds. A grant's copies are capped at the spiral's tile count. A lost drop logs a warning.
- Self-tests: a statistical check of 100,000 seeded rolls per list against each entry's rarest-first effective chance (|z| < 4), gold rate and spread, stack splitting, the 9-pass spiral layout, the delay range, and the corpse held past its linger until the secondary lands.

**Changed**
- Kill statistics (HB-0880): every kill a player makes counts once in `creature_kills` and `kills_by_creature`, including status-tick, splash, field and no-experience spell kills. The count moved from `credit_creature_kill` into the damage funnel's kill block; summoned creatures do not count.
- Spell experience (HB-0881): `spell_outcomes.grants_experience` alone decides whether the caster is credited, splash included. The `takes_full_payload` gate and the function are removed. Field ticks pay nothing because migration 0210 sets their flag to 0. A self-test kills a 1-hp victim with every Blizzard damage outcome, direct and splashed, and checks that each pays.

**Fixed**
- A creature that is already dead ignores further health deltas, and the death path finds the creature again by id before rolling drops, so no reference is read after the hooks.

### Client

**Added (HB-0883)**
- New opt-in per-beat `splash` block in `spell_player` (its own falling and impact layers, `count` 1-8 per tile on `tiles` (1-8, default 8) distinct neighbours picked at random per beat, `jitter_ms` after the beat lands, silent, fired only from `cast_beat`). Blizzard authors it with its main shot's `ice_shard_a/b/c` falling layers and impact art (count 1 on `tiles` 4, jitter 30-220 ms), after the user's hand test turned down the small `burst_white` shards. No bake.
- `effects.hba` `data/spells.json`: Blizzard drops `count`, `jitter_ms`, `end_burst` and `spread.path_width`, so each shard lands at its server beat time.
- `shot_timing` journal row reports `reachable` / `on_deadline` (DEF_CLAUDE_TESTING).

**Fixed (HB-0883)**
- A falling shot on a server beat now lands ON the beat (launch at max(0, beat - fall)) instead of one fall later. A beat set whose earliest beat is under one fall is held back as a whole so its spacing survives. Affects Blizzard, Ice Strike, Mass Ice Strike and Meteor Strike.
- Measured on a 14-impact Blizzard with 224 splash shots: Release 60.0 fps, `work` p99 3.5 ms; Debug 57.4 fps, `work` p99 22.8 ms (the resolve frame's journaling). No instance cap.

**Added (HB-0886)**
- `machine_identity` (`engine\platform\machine_identity`, per-OS files): reads 8 hardware parts once per process (system UUID, boot disk serial, PCI NIC permanent MAC, OS install id, primary monitor EDID serial, CPU model, sorted GPU vendor:device ids, RAM rounded up to a GiB), drops placeholders, keeps only digests; links `iphlpapi`, `setupapi`, `dxgi`.
- Every world entry logs in again first and sends the fresh `ledger_id`. Refusals show suspended (end in local time), banned, computer not identified, server error, or signed in elsewhere (`lang.json` keys in `general.hba`). Chat autocomplete offers no flags once a free-text reason starts.

**Changed (HB-0884, frame time; every item pixel-identical, 0 px on a frozen-frame old/new A/B)**
- Water: the world-layer copy and the water pass cover only the box around the drawn water chunks (rounded out 1 px), not the whole target; the shader already returned the scene on dry texels. A scaled world keeps the full pass.
- Spell layers still waiting out their `start_delay` no longer enter `build_draw_items`, the spell light gather or `draw_layer_lights` (depth-lit scope included); their shadow claims are kept. `has_shadow_casters` reads a per-light flag list built after shadows resolve instead of scanning every item.
- The late and over-expose layers skip their composites when nothing drew into them (`note_layer_draw()` at every renderer draw and `clear()`).
- Grass: one chunk lookup per chunk span; the run scan is cached and rebuilt only when the tile rect, the chunk set (a counter bumped by upload, evict and drop) or the rect's root flags change.
- Grass High: the blade shader skips the back layer wherever the front blade covers the pixel fully (same bits); the per-frame layer clears run as one render pass instead of four; the ground-level depth cut after the grass opens only when rain splashes or tap rings will draw. Release p50 at Elvine noon 1.93 -> 1.79 ms, Debug 5.72 -> 5.51 ms, same session, within the window spread and CPU-bound there, so the GPU saving is unverified. Open grass 0 px against the old build at noon and at night.
- Grass press map: High and Standard grass read body and object presses from a persistent GPU press map (sparse 32x32 pages, one per tile something may press; page index in `tile_flags` bits 8+), made by a new `press` compute entry only for pages whose pressers or tile-press weights changed, each page testing only the bodies that reach it. `prepare` reads strength, body strength and push from it; the per-tile press lists, `pressing_tile(s)`, `max_pressers_per_tile` and the dead `own_side` term are removed. The 16-bodies-per-tile cap is gone (user decision); otherwise bit-identical (in-frame comparator: 1.06G blade comparisons, 0 mismatches, crowd, walk, scroll and forced tile presses). A fresh map is read as unpressed until filled; the dispatch is two-dimensional past 65535 jobs; `flags_at` is bounded at the rect's bottom row. Shape cells are cached on `grass_presses::shapes_version()`. New frame marks `grass_press_pages` / `grass_press_us`; the bridge grass state shows `press_pages` / `press_jobs`. Measured Debug, same session over RDP: render_grass p50 2.0-3.2 -> 0.70 ms standing, 1.6-2.0 -> 0.76-0.82 ms walking; Release 0.31-0.39 -> 0.20-0.27 ms.
- Body press area (user spec): the contact is the silhouette's bottom half when its box is at least as tall as wide, its bottom third when wider (slimes, crawlers); lying bodies keep the whole body. Full press on those px, a smooth falloff to nothing 6 px out on every side, replacing `press_reach_scale` and `press_front_px` for bodies. Objects unchanged (`object_press_scale` 1.5). `under_feet` covers the pressed area plus about 1 px. Debug press cost unchanged (59.9 -> 58.4 us per frame, local GPU).
- `effect_player`: heterogeneous `string_hash` lookup, so the art cache no longer allocates per lit draw; `weight_total` is a constant.
- Measured, Debug, pinned, 1920x1080: Elvine night 6.11 -> 5.88 ms, water noon 3.40 -> 3.25 ms, Blizzard peak 5.35 -> 5.09 ms. Release (instrumented, cross-session against the pre-change baseline): idle p50 flat (Elvine 1.75 vs 1.74, water 1.49 vs 1.46); Release in town is GPU-bound.

**Added (HB-0884)**
- Debug-only (`DEF_CLAUDE_TESTING`) Settings > Debug "Press map overlay" (`grass_press_overlay.{h,cpp}`): an async readback of the press map drawn over the world; orange a body press, blue an object or tile press, brightness the strength, white ticks the push. `lang.json` `settings.row_debug_press_overlay` + `settings.hint_debug_press_overlay` in `general.hba`.
- Graphics setting `no_effect_light_pools` (default off; `graphics_settings`, `settings_catalog`, a checkbox under Light tone; `lang.json` `settings.row_no_effect_light_pools` + tooltip in `general.hba`). On: the effect, spell and ability-aura light gathers and the `draw_layer_lights` spill and core draws are skipped, with their shadows; effect art still draws into the light layer. Off is pixel-identical. Measured at a night Blizzard: Debug -20%, Release -14% (mean 2.28 -> 1.97 ms, 3 casts per arm), over the user's 10% keep bar.

### Project

**Added**
- `gen_creature_tier_migration.py --gold / --gold-out`: generates the gold ranges (slime 1-4 base, Abaddon 1600 top) and refuses to overwrite an existing migration.
- `dev_servers.py --accept-changed-migration ID` (repeatable): passed to the world server's first start only.
- `db_migrate_verify.py`: cross-schema keys X27, X28 (HB-0885), the missing X29 (`special_ability_timers.character_id`, HB-0868), X30-X32 (HB-0887: `stack_balances` and `stack_ledger_types` to world `items`, `ground_items.placed_by_character_id` to `characters`), and X33 (HB-0889: `ledger_audits.item_id` to world `items`). Step 10 dumps with `--hex-blob`, so HB-0886's BINARY columns no longer break the UTF-8 rewrite of the live copies.
- `handoff_verify.py`, `world_boot_verify.py`, `load_measure.py`, `db_migrate_verify.py`: the login config carries a test `machine_salt` (HB-0886).
- Plans `.claude/design/plans/stack_ledger_contract.md` + `stack_ledger_schema_review.md` (HB-0887); Schemata requirement R52 (runtime aggregates) with its report, shipped as rc.28 and vendored (`external/schemata/refresh.md`).
- Plans `.claude/design/plans/creature_drops.md` and `.claude/design/plans/blizzard_impacts.md` (HB-0883, the Blizzard rework spec). `effects/schema.md` documents the `splash` block and the beat-arrival rule for falling shots.
- `environment/5.2-database-contents-and-rebuild.md`: how to accept a changed migration checksum for one DEV boot, and the per-id route, and the CHECK-on-a-new-column rule as of rc.27.
