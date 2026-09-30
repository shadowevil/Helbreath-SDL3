# Moving the world server's database work off the game loop - design

Status: P0-P5 BUILT 2026-09-29 (results under their phases); nothing left in this plan (`database::select` and `reference_sweep.cpp` are gone, MySQL P5/P6). User decisions in sect. 7. Follows the MySQL switch
(`mysql_transition.md` P4); the user, on the P4 perf gate: "Then we should probably move it off of the game loop".

Server agent, 2026-09-29. Design only: nothing in the tree was changed. Line numbers are from the working
tree at `e001eb1` + the uncommitted P4 diff. Measurements were taken on this machine against MySQL 8.4.8 at
127.0.0.1:3306 (the dev server), read-only on the live schemas, plus one throwaway `hb_verify_dbofft_*` set
(PM-approved) that is dropped.

Contents: 1 measurements - 2 inventory - 3 classification - 4 architecture - 5 contract items -
6 phased plan - 7 risks and questions.

---

## 1. Measurements

### 1.1 The server's durability settings (read, not changed)

| variable | value | what it means per autocommit write |
|---|---|---|
| `log_bin` | ON, `binlog_format` ROW | a write that changes a row is written to the binlog |
| `sync_binlog` | 1 | ...and the binlog is fsynced at every commit |
| `innodb_flush_log_at_trx_commit` | 1 | the redo log is fsynced at every commit |
| `binlog_group_commit_sync_delay` | 0 | no deliberate grouping; one single-threaded writer never groups anyway |
| `innodb_flush_method` | unbuffered (Windows), `innodb_use_fdatasync` ON | |
| `transaction_isolation` | REPEATABLE-READ | |
| `innodb_buffer_pool_size` | 128 MB | |

Average fsync cost over the server's life (`performance_schema.file_summary_by_event_name`, COUNT_MISC /
SUM_TIMER_MISC): **redo log 454 us, binlog 484 us**. So a row-changing autocommit write pays about
**0.94 ms of fsync alone** on the durable configuration. These settings stay (the brief); the design must win
without them.

### 1.2 THE CAVEAT on every verify and load number: `sql_log_bin = 0`

Every session on an `hb_verify_*` schema runs `SET SESSION sql_log_bin = 0` (`connection.cpp` `options_for`,
user decision Q7). So `load_measure`, `world_boot_verify` and my throwaway pair **never pay the binlog fsync**.
The p4 load results (`results-p4_mysql-*.txt`) are therefore an UNDER-estimate of production, which pays
both fsyncs: redo-only in the verify runs, redo + binlog on the dev pair and on any real server. Every
verify-run number below is labelled "redo-only"; the binlog half is measured read-only on the dev pair.

### 1.3 Every facade call is three wire commands (plan R2, the statement-cache lever)

`database::insert/update/remove/select/count` each call `connection::prepare()` afresh and drop the statement
at scope end: `COM_STMT_PREPARE` (round trip) + `COM_STMT_EXECUTE` (round trip) + `COM_STMT_CLOSE` (no
reply). Measured on the dev world's own MySQL thread (`events_statements_summary_by_thread_by_event_name`,
thread 69890, 13:43 -> 14:01):

| command | count | server avg | server max |
|---|---|---|---|
| `statement/com/Execute` | 31,648 | 361 us | 32.3 ms |
| `statement/com/Prepare` | 31,652 | 99 us | 2.4 ms |
| `statement/com/Close stmt` | 31,648 | 12 us | 0.5 ms |

One prepare per execute, exactly. The server-side prepare alone is ~27% of the server-side execute time
before the extra round trip is counted. Harness numbers for the lever are in 1.6 (G vs A, H vs B).

### 1.4 The dev world, read-only (Debug, binlog ON), idle with no players

Two `performance_schema` samplers polled the dev world's thread every ~47 ms (Execute / Prepare counts and
server time, its transaction count, and the global binlog and redo fsync counters): 168 s from 14:04:37 and
84 s from 14:10:55 (the second placed over the 14:11:31 world save). The binlog counter is attributable to the
dev pair alone, since verify sessions do not binlog. What the bursts are:

| burst | cadence | statements | server exec + prep | binlog fsyncs | tick cost (world log / sampler wall) |
|---|---|---|---|---|---|
| sky checkpoint (`sky_service::save`) | 30 s | 80-84 UPDATE, autocommit | 48-88 ms + 5-12 ms | **46-49** (one per row that changed) | **65-146 ms** hitch, every 30 s |
| cache recheck, heaviest resource (`spells`: 5 SELECTs) | once per 5 s sweep | 5 SELECT | 1.2-2.0 ms + ~1 ms | 0 | **50-112 ms** hitch (50-60 ms on a quiet box, 70-112 ms while the Debug load run shared the CPU) |
| cache recheck, the other 11 resources | 5/12 s each | 1-3 SELECT | < 1 ms | 0 | < 50 ms, no warning |
| world save (`save_all_creatures`, 240 s) | 240 s | **4,711** UPDATE, autocommit | 418 ms + 311 ms | **0** (no creature moved - every UPDATE was a no-op) | **1,789 ms stall, and the hitch warning never sees it** (below) |
| cold boot `spawn_npcs` | boot | 4,684 INSERT, autocommit | - | ~1 per insert | 7.7 s (13:43:24.009 listening -> 13:43:31.726 population) = **1.65 ms per insert** |

Readings:

- **fsync-per-autocommit: CONFIRMED.** Every autocommit statement counts as one read-write transaction on the
  thread (1,135 statements, 1,135 transactions in sample 1). A row-changing autocommit UPDATE paid one binlog
  fsync each (sky: 46-49 fsyncs for the 46-49 rows that moved; the ~34 others wrote identical values - the
  44 building maps inherit their weather - and paid none). The 4,711 no-op creature UPDATEs paid 0 binlog
  fsyncs and 31 redo fsyncs (background). SELECTs pay none. Redo-side confirmation is in 1.6 (A: 1,246 redo
  fsyncs for 1,000 autocommit inserts).
- **The world save is the biggest single stall and is invisible.** `run()` calls `save_all_players()` +
  `save_all_creatures()` AFTER `service_clients()` (world_runtime.cpp:11558-11563), and the hitch warning is
  computed inside `service_clients()` against the tick's start - so a save's cost lands between two ticks and
  is measured by nothing. With NO players and NO creature movement it still stalls 1.8 s every 240 s in Debug
  (0.38 ms per no-op UPDATE: 0.16 ms server, the rest round trips and client). When creatures have moved,
  every UPDATE changes a row and pays both fsyncs: at the cold-boot rate of 1.65 ms per row-changing write
  that is an ESTIMATED **~7.7 s every 4 minutes** on a durable server (not measured: no creature moved in any run here).
- **The cache recheck hitch is client CPU, not MySQL.** The spells resource's five SELECTs cost 1-2 ms on the
  server; the other ~50-110 ms is the Debug build materialising rows into `std::map<std::string, value>`,
  re-serialising and hashing on the loop thread. It also re-reads the same 448-row `localization` table
  seven times per sweep (once per `loc_*` resource, `cache_service.cpp:71`, filtered by namespace in C++):
  234 of those reads in 168 s.

### 1.5 Throwaway pair, cold boot (redo-only), Debug and Release

My own pair on the one approved `hb_verify_dbofft_<stamp>_*` set (ports 18187/18287/18387), a cold boot per
configuration, no players. The Release world save was caught by a third sampler on that world's MySQL thread.

| what | Debug | Release | ratio | reading (`performance_measurement.md` table) |
|---|---|---|---|---|
| cold `spawn_npcs`, 4,684 autocommit INSERTs | 5.16 s (1.10 ms each) | 4.29 s (0.92 ms each) | 1.2 | I/O-bound: structural fix pays in both |
| sky checkpoint hitch, every 30 s | 67-83 ms | **56-127 ms** (10 of 10 checkpoints over 50 ms) | ~1 | **THE Release hitch**: consistent with the p4 Release "1-4 hitches" per count (one per 30 s checkpoint; not yet proven against those runs' logs) |
| cache recheck, heaviest resource | 50-58 ms | 0-1 ms | ~50+ | Debug artefact in Release terms; still worth moving (Debug dev pair hitches every 5 s) |
| world save, 4,710 no-op UPDATEs | 1.79 s (dev pair, binlog on) | **1.40 s** (0.30 ms each) | 1.3 | round-trip bound: invisible to the hitch warning in both |

Compared with the dev pair (binlog on): the cold spawn costs 1.65 ms per insert with binlog vs 1.10 without
(Debug), so the binlog fsync adds ~0.55 ms per row-changing autocommit write - in line with its 484 us average.

Side finding: the Release world ignores `--run-seconds` (app.cpp:372-390 parses it only under
`DEF_CLAUDE_TESTING`), so `Invoke-VerifyServerPair` with a Release pair runs to its 600 s timeout; I stopped my
two Release processes by PID.

### 1.6 Batching harness (redo-only), one throwaway schema

`mysql.exe` (Release client library) on `hb_verify_dbofft_<stamp>_gamedata`, `sql_log_bin = 0`, a
`spawned_creatures`-shaped table (11 BIGINT columns). "prepared-3" is PREPARE + EXECUTE + DEALLOCATE per
statement - three round trips, the facade's shape. Redo fsyncs are the global counter (a few background ones
included).

| run | shape | wall | per row | redo fsyncs |
|---|---|---|---|---|
| A | 1,000 INSERT, autocommit, 1 round trip each | 811 ms | 0.81 ms | 1,246 |
| G | 1,000 INSERT, autocommit, prepared-3 | 934 ms | 0.93 ms | 1,281 |
| B | 1,000 INSERT in ONE transaction | 100 ms | 0.10 ms | 57 |
| H | 1,000 INSERT in one transaction, prepared-3 | 236 ms | 0.24 ms | 23 |
| C | 1,000 rows as 10 x 100-row INSERT, one transaction | 25 ms | 0.025 ms | 4 |
| D | 80 UPDATE autocommit (the sky shape) | 57 ms | 0.71 ms | 114 |
| E | 80 UPDATE in one transaction | 10 ms | 0.13 ms | 2 |
| F | 4,684 UPDATE in one transaction, prepared-3 (the world-save shape) | 1,627 ms | 0.35 ms | 168 |
| I | 4,684 rows as 10 multi-row upserts (<= 500), one transaction | 89 ms | 0.019 ms | 23 |

What each lever is worth (redo-only; production adds ~0.48 ms of binlog fsync per commit on top):

- **One transaction instead of autocommit: 4-8x** (A -> B, D -> E) - it turns N fsync pairs into one.
- **A statement cache (1 round trip instead of 3): ~2.4x inside a transaction** (H 0.24 -> B 0.10 ms). Useless
  alone against autocommit (G 0.93 vs A 0.81: the fsync dominates).
- **Multi-row statements: another 4-18x** (B -> C, F -> I). The world save drops from ~1.6 s (F) to ~0.09 s (I)
  of worker time; the cold boot's 4,684 inserts from 7.7 s to well under 0.1 s.
- None of these makes a synchronous call on the tick free: even batched and cached, the tick would still wait
  on a TCP round trip and a commit it does not need to wait for. Hence the worker (sect. 4); the levers above
  decide how much worker time a flush takes, not whether the tick waits.

---

## 2. Inventory - every database call the world server makes

Frequency classes: **tick** (every sim tick), **periodic** (a timer), **message** (a client or login-link
message), **boot**, **rare**. R = read, W = write. All `world_runtime.cpp` unless named.

### 2.1 Boot (before the loop, single-threaded - stays where it is)

| where | table(s) | R/W | note |
|---|---|---|---|
| `map_service.cpp:51,90,240,268`, `creature_service.cpp:23,61,102`, `item_service.cpp:29,68,83`, `dialogue_service.cpp:41,60,70,79`, `shop_service.cpp:22,35`, `spell_service.cpp:271,383,453,741,882,993,1106`, `spell_shop_service.cpp:24,33,43` | hb_world catalog | R | ~1.5 s total in the dev log |
| `reference_sweep.cpp:175-404` | all three | R + one gamedata txn (381) | 35.7 ms |
| `sky_service.cpp:141,152,160,184` | world_clock_state, sky_state | R, W on a cold schema (up to 80 INSERT) | 200 ms cold |
| `cache_service.cpp:831` (`load`) | hb_world | R | 270 ms |
| `10499` spawn_npcs | spawned_creatures | R | 0.4 s for 4,709 rows (load run log) |
| `10566 -> 10794` persist_new_creature | spawned_creatures | **W x4,684 autocommit** | **7.7 s cold**, after both listeners bind |
| `2568, 2579, 2605, 2620` load_ground_items | ground_items | R + fix-up W | rare fix-ups |

### 2.2 Periodic (the loop)

| where | table | R/W | cadence | measured |
|---|---|---|---|---|
| `11496 -> 11389` recheck_cache -> `cache_service.cpp:881` | hb_world (1-5 tables per resource) | R | one resource per 5/12 s | 50-112 ms hitch per sweep (Debug), client CPU |
| `11540 -> sky_service.cpp:389,392` | world_clock_state + 79 sky_state | W x80 autocommit | 30 s | 65-146 ms hitch (Debug, binlog) |
| `11561 -> 1972 -> 1918,1931,1960` save_all_players | character_position, characters x2 | W x3 per player, autocommit | 240 s | 3 fsync pairs per player; not in the hitch warning |
| `11562 -> 10817` save_all_creatures | spawned_creatures | W x4,684 autocommit | 240 s | 1.8 s Debug / 1.4 s Release idle (est. ~7.7 s moved); not in the hitch warning |
| `11482 -> 3067` despawn_ground_items | ground_items | W (DELETE) per expired item | 1 s check | per item |
| `11466 -> 4807` reap_dead_creatures | spawned_creatures | W (DELETE) per reaped corpse | every tick | per kill |
| `respawn_creatures -> 10681 -> 10794` | spawned_creatures | W (INSERT) per respawn | 0.5 s check | per kill |

### 2.3 Per message

| handler (entry) | where | table | R/W | note |
|---|---|---|---|---|
| login link `preload_request` -> `handle_preload` | 183, 205 | characters, character_position | R x2 | answer to the login link |
| `world_enter_request` -> `handle_world_enter` | 498, 614, (645, 656 fix-ups), `672 -> 5136`, (5152) | characters, player_items, character_spells | R x3 (+ rare W) | enter latency |
| disconnect | `811 -> save_player` | character_position, characters x2 | W x3 | |
| warp | `1835 -> save_player` | same | W x3 | every map change |
| pvp brand / death | `3276`, `4036 -> save_player` | same | W x3 | |
| allocate stats | `4002 -> 1960` | characters | W | |
| inventory move | `2021` | player_items | W | every drag |
| equip / unequip | `2240, 2265, 2290` | player_items | W x1-2 | |
| use item | `2343 -> 2405, 2411/2420/2429` | player_items | **R** + W | a SELECT on the message path (usage_count) |
| **melee hit** (player attacks) | `3710 -> 10133 -> 10175 (+10186 on break)` | player_items | W per landed hit | combat-rate |
| **creature hits player** | `3761 -> 10163 -> 10175` | player_items | W per creature swing that lands | combat-rate, per NPC |
| spell durability outcome | `7565 -> wear_item` | player_items | W | |
| drop | `2850 -> 2704/2710`, `2841 -> 2774` | player_items, ground_items | W x2 | |
| pickup | `2880 -> 2977 (INSERT, guid used), 3008, 3037` | player_items, ground_items | W, **needs the generated guid** | |
| Create Food / spell pickup | `6806 -> 2774`, `6837 -> take_top_ground_item` | ground_items, player_items | W | |
| create-item outcome | `7625 -> grant_item 10071/10084` | player_items | W, **guid** | |
| shop open / state | `9445, 9498 -> 9456` | buyback_history | **R** | per shop view refresh |
| shop buy | `9666 grant_item` + `spend_gold 9990/9992` | player_items | W, **guid**; not transacted today | |
| shop sell | `9720 -> 2704/2710`, **9723 R (pool size)**, 9732 INSERT, `9740 grant_gold -> grant_item`, `send_shop_state` R | player_items, buyback_history | R x2 + W | not transacted today |
| shop buy-back | **9756 R**, `9796 grant_item`, `spend_gold`, 9811 DELETE, R | buyback_history, player_items | R + W | not transacted today |
| shop repair | `9833` + `spend_gold` | player_items | W | |
| learn spell | `9612 -> grant_spell 5179-5200` | player_items + character_spells | **one transaction** (gold debit + INSERT) | the only atomic unit on the tick today |

Not database: `chat_log` (a file, flushed ~1 s, never fsynced).

### 2.4 The login server

`accounts.cpp` 104-515: per request (create account, login, character list with doll gear and map names,
create character in one transaction, change password, delete character = gamedata txn then player DELETE),
all on the login loop; `app.cpp:884-889` a cache recheck of the char-select resources on the same 5 s sweep.
The login loop has no hitch instrument, so its cost is unmeasured.

---

## 3. Classification

**(a) Fire-and-forget writes - defer and batch.** The tick's memory is already the truth; the row is a copy.
sky save; save_all_creatures (+ dirty tracking: only creatures moved or hurt since the last save);
persist_new_creature (boot bulk and respawn; the guid is the server's own counter already, 10652);
reap/despawn DELETEs; save_player / persist_stats (one unit per player); inventory move, equip, unequip;
wear_item (made a dirty-item snapshot: flushed on a short timer, on save_player and on disconnect, not per
hit); ground item INSERT/DELETE (`instance_id` is the server's counter, 2749); consume_item_usage's writes;
shop repair; spell book orphan DELETE; enter fix-ups (645, 656).

**(b) Writes whose result the tick needs now.** Only two tables hand back a generated key the tick USES:
`player_items.guid` (pickup 2977, grant_item 10084; the guid goes on the wire and into the session) and
`buyback_history.id` (not used at insert, but the next shop view reads it back and puts it on the wire).
`character_spells.id` (5186) is only tested for `< 0`, so it is really (a)/(d).
Proposal: **the server allocates these ids itself from reserved blocks**, exactly as it already does for
creature guids and ground instance ids, so the tick never waits:
- the worker reserves a block (e.g. 1,024 ids) per sequence in one short transaction on an allocator row,
  and refills in the background when the tick's current block is half used (the tick never blocks: two blocks
  are kept in hand);
- every INSERT then carries its key explicitly, which also makes it IDEMPOTENT (sect. 4.6) - the property the
  crash/replay design needs anyway;
- rejected alternatives: async completion (the item exists in the session with no guid while the client can
  already act on it - every handler would need a "pending" state); `MAX(guid)+1` at boot (breaks the day a
  second writer - the login server's starting kit, a second world - inserts; kept as the fallback if the user
  rules out an allocator table).
The generated `AUTO_INCREMENT` on those columns stays harmless (an explicit larger value moves the counter).

**(c) Reads on the tick.**
- `handle_preload` (183, 205) and `handle_world_enter` (498, 614, 5136): move into ONE worker job at preload
  time that loads the whole character (row, position, items with usage_count, spell book, buy-back pool) into
  the pending reservation; the preload_response goes to the login link from the job's completion. The world
  enter then does no database read at all. Latency added to a login: one queue hop (normally < 5 ms); the
  login link's 5 s request timeout (`timing.h:18`) is the bound.
- `consume_item_usage` SELECT (2405): keep `usage_count` in the session's item (server-side only, no wire
  change), loaded with the character.
- buy-back reads (9456, 9723, 9756): a per-character buy-back pool in memory, loaded with the character,
  ids from a reserved block; writes go write-behind.
- cache recheck: a worker job builds the resource's bytes and hash off the loop and posts the result; the tick
  only swaps the entry and pushes the update. Cheaper change detection is phase 5 (a change-mark probe, one
  small SELECT per sweep, full rebuild only of what moved) and needs sql (sect. 5, C8).

**(d) Multi-statement units that must stay atomic** - enqueued as ONE unit, run as one transaction on the
worker, never split across flushes: learn spell (debit + book row; today's transaction, 5179); shop buy
(debit + grants); shop sell (stack change + buy-back row + gold grant); buy-back (grant + debit + row delete);
repair (durability + debit); pickup (mint + merges + ground delete); drop (stack change + ground row);
save_player (position + characters). Several of these are NOT transacted today (`spend_gold` 9941 says so);
the unit model fixes that for free. Trades between players do not exist yet; when they do, both sides are one
unit. Character delete stays on the login server (sect. 4.9).

---

## 4. Architecture

### 4.1 Shape

```
 tick thread (world loop)                         persistence worker thread
 ------------------------                         -------------------------
 mutate memory (authoritative)                    own hb::shared::db::connection + its three views
 build write units / read jobs                    loop: wait (cv) until work or linger elapsed
 push to a per-tick local list                    take everything queued (one lock, swap)
 once per loop pass: one lock, append ->  queue   group consecutive write units into one
                                                  transaction (<= max_ops_per_transaction),
 once per loop pass: one lock, swap  <- results   atomic units never split; run read jobs in order
 apply completions (preload answers,              post completions (job results, block refills,
 cache swaps, id blocks, failures)                failures) to the results queue
```

- **One worker, one connection, FIFO.** One thread gives a total order over everything the tick enqueued:
  per-entity ordering is free, and a read job enqueued after a write sees that write (4.5). A pool buys
  nothing here - the tick produces far less than one connection can commit once batched (1.6: ~0.02-0.1 ms
  per row in a transaction) - and would cost the ordering guarantee.
- **The tick never blocks on the database.** Enqueue is an append to a local vector plus one mutex hop per
  loop pass. No handler waits for a result: results come back as completions applied at a fixed point of
  `run()` (before `service_clients`).
- **Where it lives:** `src/server/persistence/` (server-owned): `persistence_worker` (thread + queues),
  `write_unit` (a list of facade operations - table, `fields`, `where` - plus an optional completion tag and an
  `atomic` flag), `read_job` (a callable run on the worker with the worker's views, returning a result
  object; it never touches tick state), `id_blocks` (the tick-side allocator fed by the worker).
- **Writes are data, not closures.** A unit carries values copied at enqueue time (the facade's `fields` /
  `where` maps are already value types), so the worker never reads tick memory.

### 4.2 Batching and flush

- The worker wakes on the first enqueue, then LINGERS up to `flush_linger` (proposal 20 ms) or until
  `max_ops_per_transaction` (proposal 500) is queued, then commits one transaction. At a 20 Hz tick that is
  about one commit per tick in the busiest case: ~2 fsyncs per 50 ms instead of 2 per statement.
- Snapshot writers (creatures, players, sky, durability) enqueue their CURRENT image on their timer rather
  than a statement per event, so repeated changes to one row coalesce in memory before they are ever queued.
  No coalescing inside the queue (it would have to reason about ordering between units; not worth it).
- Multi-row statements where the facade offers them (C3): the world save and the boot creature insert become
  a handful of statements.

### 4.3 Back-pressure

- Tracked: queue depth (ops), bytes, age of the oldest unit, last commit time. Logged every 60 s when
  non-empty and at WARNING past thresholds.
- Past a soft limit (proposal: oldest unit older than 5 s, or 50,000 ops) the world refuses NEW preloads
  (`preload_result::server_error`, no wire change) so no new player joins a world that cannot save him.
- The tick never blocks and the queue never drops a write. Memory is the only cost (~200 B per op; 50,000 ops
  = ~10 MB). What to do past a hard limit during a long outage is a user decision (Q3).

### 4.4 MySQL loss

- The facade already reopens a lost connection (at most every 5 s) and fails a transaction that loses it.
  The worker keeps the failed batch at the HEAD of its queue and retries it whole after the reopen, with the
  same 5 s cadence; nothing behind it runs first, so order holds.
- A COMMIT that fails on a lost connection "may or may not have landed" (`connection.cpp` commit comment).
  The retry replays it, so every operation must be IDEMPOTENT (4.6).
- A logical refusal (constraint, foreign key - "a write the keys refuse comes back as a database error"):
  roll back, re-run that batch one unit per transaction to isolate the bad unit, log it at ERROR with its
  full content, drop it, and mark the owning entity for a full re-snapshot at its next save. With validated
  plans and server-allocated ids this is a bug path, not a gameplay path.
- Deadlock / lock-wait timeout: retry the batch (only the login server's delete can contend today).

### 4.5 Consistency: memory is the truth, the database is write-behind

- The tick's memory is authoritative for everything it has loaded: sessions, inventories, creatures, ground
  items, sky, id counters. Nothing on the tick reads the database after boot (sect. 3c removes the last ones).
- Anything that must see the database as the tick left it runs as a job in the SAME FIFO:
  - **preload** of a character that just logged out: the logout's save units were enqueued first, so the
    job's reads see them;
  - **presence (character delete)**: the world answers `character_presence_request` with `absent` only from a
    BARRIER job's completion, i.e. after every unit enqueued before the query has committed. The login server
    then deletes a character with nothing of it still in flight (today a queued write landing after the
    delete would hit the cross-schema keys);
  - **shutdown**: a final barrier (4.8).
- The login server reads `hb_player` on its own connection (character list, map name). It can see a save up to
  one flush behind (~20 ms plus backlog) - the same class of staleness as today's 240 s position save, only
  smaller.

### 4.6 Idempotent operations (the rule that makes replay safe)

- INSERTs carry their key (server ids, 3b) and are written as insert-or-overwrite (`upsert`), so a replay of a
  landed insert is a no-op.
- UPDATEs write absolute values (`quantity = 7`), never increments. Today's call sites already do.
- DELETEs are by key.
- This is also what lets the commit-unknown case be retried without a read-back.

### 4.7 Crash window (kill -9, power loss)

- Lost: whatever is still in the queue plus the in-flight transaction. Bounded by `flush_linger` + one commit
  + backlog - normally under ~50 ms of enqueued work; a unit is all-or-nothing, so a crash never half-applies a
  purchase.
- Snapshot data keeps its existing windows: creature and player position state up to their save period
  (240 s today), sky up to 30 s, item durability up to its dirty-flush period.
- What a crash CAN now do that it cannot today: undo an acknowledged item/gold change made in the last ~50 ms
  (today each such write is durable before the handler returns). No duplication is possible: every unit is
  atomic and ids are never reused. If that window is unacceptable for money, those units can reply to the
  client from their completion (after commit) instead of at once: a few ms of latency on shop and spell
  actions only (Q2).
- An optional local journal (append + batched fsync per flush, replayed at boot) would close the window
  entirely; it costs an fsync per flush on local disk. Not proposed unless Q2 asks for it.

### 4.8 Boot and shutdown

- Boot: the catalog loads, the reference sweep and the spawned_creatures read stay synchronous (they complete
  before the world serves and are cheap). The worker starts after `connection::open` + hb_schema, before
  `run()`. `spawn_npcs` then enqueues its fresh rows as a bulk unit instead of 4,684 autocommit inserts: the
  world serves ~7.7 s sooner (Debug) and the rows land in well under a second of worker time (1.6 C/I). A crash
  before they land only means the next boot rolls those creatures fresh - creatures are regenerable.
- Shutdown (`run()` end, 11580-11584): enqueue the final player/creature/sky snapshots, enqueue a barrier,
  stop accepting, join the worker with a bound (proposal 60 s, logged); if MySQL is unreachable then, log the
  count of undelivered ops at ERROR (Q3/Q4 decide whether they are journalled).

### 4.9 The login server

- Its database work is per request and the requester waits for the answer anyway (login, character list,
  create, delete); PBKDF2 dominates a login. General write-behind would buy nothing there.
- Its one periodic job, the char-select cache recheck (`app.cpp:884-889`), is the same shared
  `cache_service` code as the world's, so it moves to a job the same way once the rebuild is split out of the
  loop thread (phase 5). Until then a login loop hitch warning (phase 0) gives it a number.
- Character delete keeps its shape and gains nothing new from login except that the world's presence reply
  is now a barrier (4.5).

---

## 5. Contract impact

### 5.1 Wire (client <-> server): none

No message changes size, field or meaning. Timing only: a preload answer and a world enter may arrive a few
ms later; if Q2 chooses "reply after commit" for money actions, those notices arrive a flush later. The client
agent has nothing to match.

### 5.2 Login link (server <-> server, both ours): none

`preload_response` and `character_presence` keep their shapes; the world answers them from completions.

### 5.3 server <-> sql: items for the sql agent to answer

| # | item | why | numbers |
|---|---|---|---|
| C1 | **More than one `connection` per process**, each owned by ONE thread (a debug-build assert on the owning thread id), with its own views. Today the class comment says "one connection, not a pool" and hb_schema is the only thing that attaches views. Need an "attach the three views WITHOUT ensure" entry point (the main connection already ensured them), same models, same guards (name, credentials, environment stamp check). | the worker's connection | - |
| C2 | **Statement cache per connection** (plan R2): prepared statements kept by SQL text, `reset()` between uses, dropped on reopen; bounded (e.g. 128 entries, LRU) under `max_prepared_stmt_count` 16,382. | 3 wire commands -> 1 | H 0.24 -> B 0.10 ms per statement in a transaction; server prepare avg 99 us |
| C3 | **Multi-row write calls**: `insert_many(table, columns, rows)` and `upsert_many(table, key columns, columns, rows)` (`INSERT ... AS new ON DUPLICATE KEY UPDATE`), chunked by the facade under `max_allowed_packet`. | boot bulk insert, world save, sky | B -> C 4x; F -> I 18x |
| C4 | **`upsert(table, fields, key)`** single-row form, for idempotent replays (4.6). | replay safety | - |
| C5 | **Typed failure**, not just -1/empty: at least `connection_lost`, `commit_unknown`, `refused` (constraint / FK), `retryable` (deadlock, lock wait). Schemata already knows `TransactionEnding`. | the worker's retry policy (4.4) | - |
| C6 | **An id allocator** per sequence (`player_items`, `buyback_history`): a table of (sequence, next_id) in the owning schema, or the sql agent's preferred shape; and the facade call that reserves a block atomically (`reserve_ids(sequence, count) -> first`). Alternative if refused: a `max(table, column)` read for a boot-time counter (single-writer only). | 3b | - |
| C7 | Confirmation that a transaction on one connection spanning `hb_player` + `hb_gamedata` stays legal on the worker's connection (it is today on the shared one). | shop sell / buy-back units | - |
| C8 | (phase 5) **Content change marks for `hb_world`**: something cheap to poll that moves when a catalog table's rows change - a per-table revision row maintained by the tools that write hb_world (or triggers), or read access to `information_schema.TABLES.UPDATE_TIME` with `information_schema_stats_expiry = 0` on that session (volatile across a MySQL restart, so only a hint). Also optional: a `localization` read filtered by namespace (a `LIKE 'spell.%'` or a namespace column) so seven resources stop reading all 448 rows each. | cache recheck | 234 full localization reads in 168 s |
| C9 | (optional) a row reader that is not `std::map<std::string, value>` per row (column-indexed), for the catalog/cache reads. | the Debug recheck cost is mostly this | spells resource: 1-2 ms MySQL, 50-110 ms client (Debug) |

No new column is needed for phases 1-2. Phase 3 needs C6 (a new table or the fallback). No migration is
required by this design until C6/C8 are agreed.

---

## 6. Phased plan

Every phase is measured with `load_measure.ps1` in **Debug AND Release** (`performance_measurement.md`)
against `build/loadtest_results/results-p3_sqlite-*.txt` (the SQLite baseline: Release 0 hitches) and
`results-p4_mysql-*.txt` (Release 1-4 hitches per count; 100 walking CPU 51.8%, 250 walking p99 13.5 ms; Debug
13-858 hitches). Remember 1.2: those runs are redo-only; the dev pair's log is the binlog-on check.

**P0 - measure what is invisible (server, small).** Time `save_all_players` / `save_all_creatures` and log a
world-save line with its duration and statement count; add a login loop hitch warning with its phases.
No behaviour change. Verify: the dev log shows the save stall (expect ~1.8 s idle Debug); load_measure
unchanged.

**P1 - facade (sql: C1, C2, C3, C5; server: nothing).** Second connection + attach-without-ensure, thread
ownership, statement cache, `insert_many` / `upsert_many`, typed failures. Verify (sql): `db_migrate_verify`,
`world_self_test_verify`; load_measure should already fall a little from C2 alone (fewer round trips).

**P2 - the smallest slice that removes the measured hitches (server).** The worker, the queues, completions,
back-pressure metrics, shutdown drain. Moved onto it: sky save (one unit per checkpoint), save_all_creatures
(dirty creatures only, `upsert_many`), persist_new_creature (boot bulk + respawn), reap/despawn DELETEs, and
the cache recheck as a read job (rebuild off-thread, swap on the tick). All fire-and-forget or read-only with
no consistency coupling (spawned_creatures is only read at boot). Verify:
- dev log: zero `cache recheck` and `sky` hitches; the P0 world-save line shows ~0 ms on the tick;
- boot: `world: creature population` within ~0.5 s of listening (was 7.7 s);
- load_measure Debug + Release: Release hitches back to 0 (the p3 figure); 100 walking CPU back toward 44%;
  250 walking p99 back toward 9.8 ms;
- kill -9 the pair mid-run, restart: creatures resume; at most the last linger's respawns re-roll.

P2 result (2026-09-29): built; flat `src/server/persistence_*` files, not a folder (the physical-folder rule is
undecided). Met: 0 Release hitches at 5-500 bots, 0 Debug hitches at 5-100; no hitch lines on the dev pair; 100
walking CPU 33.6% (p4 51.8%); kill -9 resumes 4,690 of 4,709; the test agent saw 40/40/39 moved creatures queued
and the rows match the client's last positions. Missed or partial: Debug cold boot 0.62-0.74 s (Release 51 ms);
250 walking p99 20.6 ms on the first run, 7.4 / 8.7 on reruns (noisy at ~95% CPU); 500 walking Release worse than
p4 (91.8 / 301 ms vs 71.1 / 182, core saturated, probe floor 11.2 vs 6.9 ms) - rerun; the save line is 8-25 ms on
the tick, all player writes (P3). Deviations: replay safety is key check + 1062 (no upsert until R28); a refused
statement is acted on directly, not bisected; the cache job captures `this` for its tick completion only - review
against R5; a failed preload read answers `server_error`. HP-only creature changes are unverified live.

**P3 - player writes write-behind (server; sql C4, C6).** save_player/persist_stats as one unit; inventory
move/equip/unequip; durability as a dirty-item snapshot; drops, pickups and grants with server-allocated
guids; consume_item_usage from memory; gold debit + spell/shop units atomic; the presence barrier. Verify:
`handoff_verify`; test agent full session (create, play, fight until an item breaks, shop buy/sell/buy-back/
repair, learn a spell, relog, delete); crash test: kill -9 during shop spam, restart, compare gold and items
with the last acknowledged state (no duplicates, loss inside the window); load_measure plus a per-message
write load (suggestion for the PM: a load_probe phase that sends inventory moves, since walking writes
nothing).

P3 result (2026-09-29): built (`src/server/persistence_player.*`); every player write is an atomic worker unit,
shop gold + item in one; ids from MAX+1 (`row_id_sequence`); durability a 5 s dirty snapshot; usage counts and
the buy-back pool in memory from world enter (pulled from P4); preload/presence barriers behind the character's
queued writes. Crash tests (own pair, raw-wire shop spam, seeded fixture gold): kill -9 at ~230/s matched ack
3311/3340 exactly (98.5 ms lost), at ~310/s matched 10330/10340 (29.5 ms); no duplicate ids, restart numbered
MAX+1. Loss window measured - see sect. 7 "Loss window". Load p4off_p3 is slower than p4off_p2 (Debug 100 walk
p50 658 vs 45 ms; Release 100 walk CPU 45.6 vs 33.6%) but the probe floor also doubled and the probe was rebuilt
between the runs. A same-session Debug A/B (one saved probe, 0 contention) then showed the unchanged P2 binary
just as slow (100 walk 636 vs P3 731 ms; 250 walk 899 vs 896), so the shift is the machine, not P3; on this
hybrid-core laptop a pegged Debug world is very sensitive to CPU speed, so only same-session A/Bs compare.
No Release A/B (no saved P2 Release pair); one unexplained 100-bot idle hitch burst in ab_p3. Fixed on the
way: a second enter of an in-world character (item duplication) is refused; repair no longer reads a removed
item. Live client checklist (test agent, 2026-09-29, PM-seeded kit rows 900001-900006 with the user's OK): all
8 items verified - breaks survive relog, shop buy/sell/buy-back/repair and a relog 121 ms after a buy match the
DB with no duplicate guids, spell learn charged once, drop/pickup/merge/use persist, delete after logout never
refused, a second login of an in-world character refused, periodic saves 0.3-14 ms on the tick, MAX+1 at boot.

**P4 - reads off the tick (server).** Async preload that loads the whole character into the reservation; the
world enter reads nothing; buy-back pool in memory. Verify: `handoff_verify`; load_measure LOGIN phase time
at 100/250/500; test agent relog and shop view.

P4 result (2026-09-29): built. The preload is one job on the WRITER (its FIFO makes the read its own barrier
behind the character's queued writes; the reader would need a second hop and can sit behind the recheck) that
loads the whole character into `stored_character`; the claim carries it and the enter reads nothing.
`world_runtime`/`sky_service` hold no database handle, so a tick read is impossible by construction; every
remaining read is boot-time. Preload read p50 3.5 ms Debug / 1.8 ms Release; queue wait p50 ~28 ms (the
linger). Same-session A/B, LOGIN phase: Release flat (100: 30.2 -> 30.1 s; 250: 57.2 -> 58.1 s); Debug 250
80.9 -> 57.1 s, one run, not attributed. No Schemata gap (C9 not needed: rows parse on the worker). The
writer now runs a read at its queue head without lingering (~20 ms off each login). Live (test agent, seeded kit):
all 7 checks verified - relogs match the DB (preload read 2.6-4.0 ms), sell -> relog 0.32 s later keeps the
buy-back row newest first, worn durability and a spell learned 0.23 s before logout survive, 7 rapid relogs
without duplicates, second login and delete-in-world and delete-while-entering refused.

**P5 - cheaper change detection (sql C8/C9; server).** Recheck only resources whose tables moved; one
localization read per sweep; the login server's recheck as a job.
**Revised by the user (2026-09-29)** after the sql design (checksum per table via a new Schemata call R29,
~3 ms per probe): "cache update is very seldom going to happen, and if it needs to happen on demand it will be
an admin command to update everyones cache. So cache only needs to be checked efficiently every 60 seconds or
so 'maybe'". So P5 is: the recheck interval goes 5 s -> ~60 s (named constant); an admin-triggered refresh
rebuilds and pushes every resource at once; one localization read per sweep for all `loc_*` resources; the
login server's recheck on its own reader. The admin trigger waits: "There is no admin command system yet. And
won't be for a good minute" (user) - P5 only leaves a single rebuild-everything function for it to call. No change marks, no trigger/revision table, and R29 is not filed.
Row reader (C9): the user ruled a column-indexed row type in our facade on Schemata's `driver::Statement` is
composition, OK to build (sql) - it replaces the per-row `std::map<std::string, value>`. Verify: each sweep
logs its reader time; an hb_world edit reaches a connected client within about 60 s.
**Result (2026-09-29, server).** Built as revised. World sweep 16 statements / 448 localization rows, 11.6 ms
Release / 146-174 ms Debug on the reader (was 264 statements and 37,632 rows a minute on the 5 s slices); login
2 statements on its own reader, 2.0 ms Release. An `hb_world` edit of `localization` and `items` reached an
in-world probe 58.5 s (Debug) / 58.8 s (Release) later. The login server swaps without pushing (char-select has
no `cache_update` handler), so a char-select client sees the change at its next sync. Fixed on the way: a
rebuild whose earlier SELECT failed could push an empty blob. Verified live the same evening (test, 5/5).
Row reader (C9) built (sql): `row_set` / `database::select_rows` beside the old `select`; the spells read 43.5 ->
8.0 ms Debug, 3.6 -> 1.25 ms Release, single-row reads unchanged. All server/login callers moved (server,
same night): resource hashes byte-identical, the world sweep ~110 -> ~35 ms Debug. `database::select` was left
only for `reference_sweep.cpp`, and sql retired it when MySQL P5 deleted that file (neither exists now).

---

## 7. Risks and open questions

Risks (one line each):

- R1 A crash can undo an item/gold change acknowledged in the last ~50 ms (today every such write is durable before the reply); duplication stays impossible (atomic units, never-reused ids).
- R2 A long MySQL outage grows the queue in memory while players keep playing; everything is saved only if MySQL returns before the process dies.
- R3 A logical write refusal becomes an asynchronous ERROR line instead of a failed handler; memory and database can drift until the entity's next full snapshot.
- R4 Replays depend on every op being idempotent; one increment-style UPDATE added later would double-apply on a commit-unknown retry.
- R5 Two threads now touch the persistence code; a read job that captures tick state by reference is a data race - review rule: jobs capture values only.
- R6 A second MySQL connection per world (and later per login) counts against `max_connections` (151) - irrelevant now, relevant for many worlds.
- R7 The verify/load numbers never include the binlog fsync (1.2); a phase can look finished in load_measure and still hitch on a durable server.
- R8 The world save stall (measured 1.8 s Debug / 1.4 s Release with idle creatures, est. ~7.7 s with moved ones, every 240 s) exists TODAY and no instrument shows it; until P0/P2 land, players on the dev pair get it every four minutes.

User decisions (2026-09-29):

- Q1/Q2 **Accept the ~50 ms crash window** for acknowledged item and gold changes (duplication stays impossible). No commit-before-reply, no local journal.
- Q3/Q4 **Keep running** through a MySQL outage in memory, refusing only new logins; at shutdown with MySQL unreachable the unsaved queue is logged and lost (no recovery file).
- Q5 **`MAX(id)+1` at boot** for `player_items` and `buyback_history` ids - a single writer per table is assumed. No allocator table and no migration (C6 takes its fallback form). If a second world server is ever added, the tables gain a server-name column - a new column, not part of the id - rather than reserving id blocks (user: "it would need changed to specify a server name instead of a block"; "server name would be a new column not part of the id").
- Q6 **Dirty creatures only, every 240 s**, bulk and off the loop.
- Q7 (PM default, the design's proposal) the login server moves only its cache recheck; no full worker.
- C1 (user, 2026-09-29): **two owned connections, no pool** - the tick thread and the worker each keep one connection for life, kept alive with Schemata's documented single-connection pattern (`is_alive()` ping, then reopen with the same options; `mysql.h`), so each keeps its statement cache. `ConnectionPool` is for connections shared between threads (user: "ConnectionPool just allows for multiple threads to write concurrently"), and its return path resets the session, dropping prepared statements.
- C2 (user, 2026-09-29): the statement cache is Schemata's - requirement R27 (bounded, idle expiry, reset-aware), with R26 (no `COM_STMT_RESET` round trip); the facade builds none.
- C3/C4 (user, 2026-09-29): multi-row insert and upsert are Schemata's - requirement R28; until it ships the worker groups single-row statements in one transaction (the measured 4-8x), and the multi-row 4-18x waits.
- Loss window (user, 2026-09-29, on the P3 measurement: default 20 ms linger / 500 cap gave p50 53 / p99 166 / max 241 ms at ~250-300 actions/s, over Q1's ~50 ms): build the linger measured from the OLDEST queued unit (not restarted per batch) with a 100-statement cap, measure it beside linger 0 / cap 100, then the user picks the default. Measured (Debug, ~300 shop actions/s,
the recheck on its own reader): per-batch 20/500 p50 44 / p99 68 ms; oldest-unit 20/100 p50 29 / p99 48 ms at
~1.5x the transactions; 0/100 p50 4 / p99 17 ms at ~10x. **Picked (user, 2026-09-29): oldest-unit 20 ms / cap
100.** Remaining tail: MySQL-side COMMIT stalls of 50-190 ms, and no binlog fsync in the runs (R7).
- Cache recheck (user, 2026-09-29): the recheck read gets its OWN reader connection, a third per world, so it never queues behind writes (every 160-240 ms max above was a 50-110 ms Debug recheck read on the FIFO worker). This widens C1's "two owned connections" to three; R6 (`max_connections`) notes the cost. Why the reader may sit outside the write order: nothing in this process writes `hb_world` after boot (only the boot loaders and this reader touch it; grep 2026-09-30), and a read waits for nothing, so it has no linger. A runtime writer of `hb_world` would have to revisit that.
