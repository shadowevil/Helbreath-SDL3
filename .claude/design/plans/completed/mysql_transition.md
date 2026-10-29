# SQLite -> MySQL 8.4 - plan

**Status: BUILT (all six phases done; P6 2026-09-30) - all six phases are built (P1 integer keys, P2 vendoring, P3 MySQL-ready models, P4 the switch, P5 the workarounds deleted, P6 SQLite discarded 2026-09-30; the P6 gate's `load_measure` was not run - user decision 2026-09-30, the branch ships without it: "We've already seen a lot of performance increases"; wave 5 (HB-0241) finishes the database backlog). Sect. 11 is what the built layer does and why.** Greenlit by the user 2026-09-28 ("lets start the transition
into MySQL", then "Actually just plan it"). Branch: `dev-06-database-tooling`. Sort by the code, not by this
line (`.claude/docs/documentation_standards.md` sect. 7).

_KEPT WHOLE (2026-09-29, ~50 KB; re-measured 2026-10-29: 73,044 bytes): the phases in sect. 8 are built from the mapping in sect. 2, the deletions
in sect. 3 and the upstream gaps in sect. 4, and cite them by number throughout. Split, every question would
span three files. A Contents block stands in for the split._

Read this before touching `src/shared/db/`, a model's references, a data migration, the server configs'
`databases` block, or any verify script's database setup. Citations name the FUNCTION; a line number is a
dated snapshot (`documentation_standards.md` sect. 9).

Contents: 0 measured baseline - 1 goals - 2 schema mapping - 3 what gets deleted - 4 Schemata upgrade and
upstream gaps - 5 the runner under MySQL - 6 config and environments - 7 test and verify - 8 phases -
9 risks and open questions - 10 discrepancies found while planning - 11 as built (what the
db and schema code comments carried)

## 0. Measured baseline (2026-09-29)

- **Server:** MySQL 8.4.8, service `MySQL84`, 127.0.0.1:3306, root/root works. `sql_mode` =
  `ONLY_FULL_GROUP_BY,STRICT_TRANS_TABLES,NO_ZERO_IN_DATE,NO_ZERO_DATE,ERROR_FOR_DIVISION_BY_ZERO,NO_ENGINE_SUBSTITUTION`
  (no `ANSI_QUOTES`, backslash escapes ON). Server collation `utf8mb4_0900_ai_ci`. `lower_case_table_names=1`.
  `innodb_flush_log_at_trx_commit=1`, `log_bin=1`, `sync_binlog=1`, binlog kept 30 days.
  `lock_wait_timeout=31536000` (one year), `wait_timeout=28800`, `max_connections=151`. No user schemas yet.
  `root` also exists at `172.17.%` and `192.168.1.10`.
- **Client libraries on disk:** `C:\Program Files\MySQL\MySQL Server 8.4\lib\{libmysql.lib, libmysql.dll,
  mysqlclient.lib}`, `bin\{libssl-3-x64.dll, libcrypto-3-x64.dll, mysqldump.exe}`. Python: `pymysql` 2.2.8
  installed; `mysql.connector` is not.
- **Live world.db** (`bin/server/data/world.db`, 3.9 MB + WAL): 26 content tables, 53,243 rows, content
  sha256 `32aa56316354c44518ff295ec58adc4c3780f3b8afe2392179aa0a1961cefb48` - **identical to the header of
  the tracked seed `stage/server/db/world/data/0002_seed_world_content.sql`**. The precious data is already
  in a tracked file; the live file adds nothing to it.
- **Live player.db / gamedata.db:** 11 accounts, 14 characters, 72 items, 68 book rows; 4,709 spawned
  creatures, 79 sky rows, 0 ground items, 0 buy-backs. Both disposable (user rule 2026-09-16).
- **Every SQLite-dialect construct in C++ is in `src/shared/db/database.cpp`**; no call site writes SQL.
  The 23 consuming files speak only `insert/update/remove/select/count` + `transaction`.
- **Both servers use the database from ONE thread** (the only `std::thread` is `chat_log`'s compressor).
- **No self-test opens a database.** There is no in-memory SQLite anywhere in `src/`. The only database use
  under `--self-test` is the world boot's dry-run sweep (`server/app.cpp`, after the opens) against whatever
  the config names.
- **Upstream Schemata:** rc.6 = rc.5 + one commit (`d99a8bd`: column-change wording, STRICT bookkeeping
  tables). The MySQL driver (`src/drivers/mysql/mysql_driver.cpp`, 1,215 lines) was already in rc.5; we
  built it OFF (`external/schemata/refresh.md`). Upstream CI runs `mysql:8.4` with `lower_case_table_names=1`.

## 1. Goals and non-goals

Goals:
1. One MySQL 8.4 server, three schemas (world / player / gamedata), **one connection per process**.
2. Every reference between tables is an integer id carrying a **real foreign key**, across schemas too
   (user rules 2026-09-28: int keys except localization; `spells.display_id` stays TEXT).
3. A character delete, a sale, a buy-back, a drop, a pickup and a spell purchase each become **one
   transaction**, however many schemas they touch.
4. Delete what existed only because SQLite files cannot share a key (sect. 3).
5. world.db's rows arrive intact, proven by the content hash; player and gamedata are rebuilt fresh.
6. DEV stood up; TEST and PROD rules implemented and unable to leak (sect. 6).
7. SQLite discarded entirely once merged and verified: no SQLite in `external/`, the facade, or the scripts.

Non-goals:
- No change to the facade's call-site API beyond what one shared connection needs (sect. 5.1). No raw SQL
  at call sites, ever.
- No client work: the client uses no database, and no packet changes (ids are resolved to names server-side,
  as today).
- No connection pool, no second writer thread, no replication. One process, one thread, one connection.
- No MariaDB (12.3 on 3307 is ignored).
- No rewrite of the 139 legacy `.sql` files. They stay frozen history (append-only), never run.
- **No long-lived dual backend, and no temporary one either** (verdict in sect. 8.0).

## 2. Schema mapping

### 2.1 Types

What `table_builder` (`models.h`) declares -> what rc.6 emits on MySQL (`src/sql/ddl.cpp` upstream):

| builder | SQLite today (STRICT) | MySQL | note |
|---|---|---|---|
| `integer()` | INTEGER | BIGINT | signed 64 as today; `check("x >= 0")` stays a CHECK |
| `real()` | REAL | DOUBLE | binary64 both sides; `repr()` literals round-trip |
| `text()` | TEXT | **TEXT unless `max_length` is set** | TEXT cannot be a key, a UNIQUE or indexed without a prefix, and cannot take a DEFAULT (MySQL error 1170 / 1101) |
| `text()` + new `.max_length(n)` | TEXT (STRICT maps a bounded string to TEXT) | VARCHAR(n) | needed on every key / unique / indexed text column |
| `blob()` | BLOB | BLOB | unused today |
| `key().rowid()` | INTEGER PRIMARY KEY | BIGINT AUTO_INCREMENT PRIMARY KEY | |
| `key().autoincrement()` | ... AUTOINCREMENT | AUTO_INCREMENT (counter persisted since 8.0) | builder method deleted (sect. 3) |
| `flag()` | CHECK (x IN (0,1)) | same CHECK (enforced since 8.0.16) | |
| timestamps | INTEGER Unix seconds | BIGINT Unix seconds | no DATETIME/TIMESTAMP anywhere, so `time_zone` never matters |

VARCHAR lengths (measured max today -> proposed, sized from the wire constants where one exists):

| column | max now | VARCHAR | source of the size |
|---|---|---|---|
| `accounts.name`, `characters.name` | 10 | 10 | `account_name_size`, `character_name_size` (`protocol.h`) |
| `accounts.email` | 22 | 50 | `account_email_size` |
| `maps.internal_name` | 10 | 31 | `map_internal_name_size` - 1 (`map_file.h`) |
| `localization.key` / `.locale` | 51 / 4 | 128 / 16 | composite PK; 4 x (128+16) = 576 B, inside InnoDB's 3,072 B key cap |
| `spells.spell_name`, `status_effects.internal_name`, `spell_outcome_sets.internal_name`, `aspects.internal_name`, `npc_*.internal_name`, `archetype_presets.code` | <= 29 | 64 | unique keys |
| `data_migration_checksums.migration_id` | 23 | 128 | PK |

Non-key text (`localization.text` 352 max, `password_hash`, descriptions) stays TEXT.

### 2.2 Collations

Measured on the 8.4.8 server:

| expression | result | reading |
|---|---|---|
| `'ABC' = 'abc' COLLATE utf8mb4_0900_as_ci` | 1 | case-insensitive |
| `'e' = 'e-acute' COLLATE utf8mb4_0900_as_ci` | 0 | accent-SENSITIVE, like NOCASE |
| `'e' = 'e-acute' COLLATE utf8mb4_0900_ai_ci` | 1 | the server default folds accents: wrong for us |
| `'ABC' = 'abc' COLLATE utf8mb4_0900_bin` | 0 | binary, like SQLite BINARY |
| `'a ' = 'a' COLLATE utf8mb4_0900_bin` | 0 | NO PAD, like SQLite |
| `'a ' = 'a' COLLATE utf8mb4_bin` | 1 | PAD SPACE: not SQLite's behaviour, avoid |
| `'ABC' = LOWER('ABC') COLLATE utf8mb4_0900_as_ci` | 1 | a lowercase-only CHECK is VACUOUS under a CI collation |

Decisions:
- **`nocase` alias -> `utf8mb4_0900_as_ci`** on `Dialect::mysql` (`declare_collations`, `models.h`; one more
  `model.collation(...)` line). Difference from SQLite NOCASE: it folds non-ASCII case too. Every nocase
  column holds validated ASCII names, so nothing changes in practice.
- **Every schema is created `utf8mb4_0900_bin` and every model states it** (rc.8, R14): `ensure_database(admin,
  name, "utf8mb4_0900_bin")` creates the schema, and `model.collation("bin", Dialect::mysql, "utf8mb4_0900_bin")
  .default_collation("bin")` makes every table `COLLATE=utf8mb4_0900_bin`. A schema default alone never reached the
  tables (every CREATE TABLE names `DEFAULT CHARSET=utf8mb4`, which takes utf8mb4's own `0900_ai_ci`; upstream found
  this building R14). Left at `0900_ai_ci`, every `x = lower(x)` CHECK would accept uppercase silently and every
  non-nocase unique name would fold accents. Nothing in this project has created a MySQL table yet (no code connects before P4), so none needs fixing.

### 2.3 MySQL rules the current models break

Each fails at CREATE TABLE time on MySQL; none is caught by rc.6's `validate()` except where noted.

| rule | where it bites | fix (ours) |
|---|---|---|
| TEXT in a key / UNIQUE / index needs VARCHAR (validate() DOES catch it) | every text key in 2.1 | `.max_length(n)` |
| a CHECK may not name an AUTO_INCREMENT column (ER 3818) | `aspects.id` `id > 0`, `item_effects.id` `id >= 1`, `world_clock_state.id` `id = 1` (`aspects` and `item_effects` in `world_model.cpp`, `world_clock_state` in `gamedata_model.cpp`) | aspects: `key()` without `rowid()` (ids always written by the seed), which keeps `id > 0` and `ck_aspects_not_own_parent`. item_effects: drop the CHECK (NO seed lint exists, so nothing guards its floor on a fresh build; the live world.db keeps it, R24). rc.8's `validate(mysql)` catches this rule (R12/R23). world_clock_state: `key()` without `rowid()` - it is written explicitly as 1 |
| a CHECK may not name a column whose FK has a referential action (ER 3823) | `ck_ground_items_owner_has_protection` vs a SET NULL owner key | owner key is NO ACTION, cleared explicitly (2.5, Q3) |
| identity on a key that is always written explicitly | `character_position.character_id` (`rowid()`, an FK to characters) | `key()` only |
| InnoDB checks a foreign key per ROW, SQLite per statement | seed `aspects`: rows 1, 2, 3, 4, 6 name parent 19 (measured), so PK order fails | seed writer orders self-referencing rows parents-first (sect. 5.3) |
| a composite FK wants an index with its columns first, in order | `buyback_history` gets `(character_id, account_id)` -> characters, but its index is `(account_id, character_id)` | reorder the index. rc.6 tolerates the index InnoDB would auto-create (`mark_constraint_backed_indexes`), but a declared one is cleaner |
| `KEY` is reserved | `localization.key` - the only one of the 295 model identifiers that is reserved (checked against `information_schema.KEYWORDS`) | the facade quotes every identifier with `schemata::quote_identifier` (public in rc.6). No rename |
| `"x"` is a string literal without ANSI_QUOTES | both seeds quote identifiers with `"` (`extract_world_seed.py`, `quote_identifier`) | seed writer emits backticks |

### 2.4 Three schemas on one server

| schema kind | name | contents | authority |
|---|---|---|---|
| world | `hb_world` | authored content + the seed | world server |
| player | `hb_player` | accounts, characters, belongings | world server (sect. 5.2, Q4) |
| gamedata | `hb_gamedata` | runtime state | world server |

Build and ensure order is fixed by the references: **world, then player, then gamedata**. Drop order is the
reverse (a parent table referenced from another schema cannot be dropped while the key stands, ER 3730).

**This needs a Schemata feature that rc.6 does not have** - a foreign key into another schema (gap G1).
Decided 2026-09-29 (Q1): three schemas, G1 added upstream to the spec in
[`mysql_transition/schemata_requirements.md`](mysql_transition/schemata_requirements.md). The fallback, only
if G1 stalls, is ONE schema per environment holding all three models' tables (every table name is already
unique except the two bookkeeping tables, which would merge).

### 2.5 The int-key conversions (user rule 2026-09-28)

Every text reference becomes an integer id with a foreign key. Measured: every stored map name resolves
(0 orphans in `gameobjects`, `map_teleports.source_map`, `map_teleports.dest_map`), so the mapping is total.

| table.column now | becomes | references | ON DELETE |
|---|---|---|---|
| world `gameobjects.map` | `map_id` | world `maps.id` | CASCADE (as `creature_spawns`, `map_spawn_points`) |
| world `map_teleports.source_map` | `source_map_id` | world `maps.id` | CASCADE |
| world `map_teleports.dest_map` | `dest_map_id` | world `maps.id` | CASCADE |
| player `character_position.map_name` | `map_id` | world `maps.id` (cross) | NO ACTION |
| player `character_spells.internal_spell_name` | `spell_id`, UX `(character_id, spell_id)` | world `spells.id` (cross) | CASCADE (Q3) |
| gamedata `ground_items.map` | `map_id` | world `maps.id` (cross) | CASCADE |
| gamedata `spawned_creatures.map` | DROPPED in P1 (the spawn's map is `creature_spawns.map_id`) | - | - |
| gamedata `sky_state.map` (TEXT PK) | `map_id` PK, no identity | world `maps.id` (cross) | CASCADE |

`internal_name` columns stay as unique lookup names; nothing points at them any more. Call sites touched
(counted 2026-09-29): `map_service.cpp` (objects, teleports), `sky_service.cpp`, `world_runtime.cpp`
(position save/load, ground items, spawns, spell book), `loginserver/accounts.cpp` (create/list characters),
`reference_sweep.cpp`. No packet changes: the server resolves id -> name before anything goes on the wire.

### 2.6 The cross-schema foreign keys

After 2.5, every cross-database reference, with its ON DELETE. The policy keeps what the sweep does today
(`decisions/reference-sweep.md`): player data is never destroyed by a content change; gamedata is
regenerable, so it follows its parent away.

| # | referencing column (schema.table) | referenced | ON DELETE | today's guard it replaces |
|---|---|---|---|---|
| X1 | player.`player_items.item_id` | world.`items(id)` | NO ACTION | sweep REPORT |
| X2 | player.`character_position.map_id` | world.`maps(id)` | NO ACTION | sweep REPORT |
| X3 | player.`character_spells.spell_id` | world.`spells(id)` | CASCADE | sweep REPORT + `load_character_spells` pruning |
| X4 | gamedata.`buyback_history.(character_id, account_id)` | player.`characters(id, account_id)` | CASCADE | two-transaction delete + sweep DELETE |
| X5 | gamedata.`buyback_history.account_id` | player.`accounts(id)` | CASCADE | AUTOINCREMENT guard |
| X6 | gamedata.`buyback_history.item_id` | world.`items(id)` | CASCADE | sweep DELETE |
| X7 | gamedata.`ground_items.item_id` | world.`items(id)` | CASCADE | sweep DELETE |
| X8 | gamedata.`ground_items.map_id` | world.`maps(id)` | CASCADE | sweep DELETE |
| X9 | gamedata.`ground_items.owner_character_id` | player.`characters(id)` | NO ACTION, cleared explicitly in the delete transaction | two-transaction delete + sweep CLEAR OWNER |
| X10 | gamedata.`spawned_creatures.spawn_id` | world.`creature_spawns(id)` | CASCADE | sweep DELETE |
| X11 | gamedata.`spawned_creatures.creature_id` | world.`creatures(id)` | CASCADE | sweep DELETE |
| X12 | RETIRED - P1 dropped `spawned_creatures.map`; the spawn row's map comes through X10 | - | - | - |
| X13 | gamedata.`sky_state.map_id` | world.`maps(id)` | CASCADE | sweep DELETE |

Why X9 is not SET NULL: the row rule `(owner_character_id IS NULL) = (owner_protect_until IS NULL)` names
the column, and MySQL refuses a CHECK on a column whose key has a referential action (ER 3823). SET NULL
would also violate that rule, since it clears the owner and leaves the window. NO ACTION + clearing both
columns in the delete's one transaction keeps the rule and the current behaviour (Q3 offers the other way).

NO ACTION on X1/X2 means **a content change can no longer remove an item or a map a player still holds**.
The database refuses it, where the sweep only reported. That is the point of the move, and it is why the
world seed can no longer be delete-first (sect. 5.3).

Every FK column is already the leftmost column of an index (standard 3), or gains one: `ground_items`,
`spawned_creatures` and `sky_state` get `idx_<table>_<column>` for each new key column.

### 2.7 The world-only rules the sweep checks today

`check_world` (`reference_sweep.cpp`) checks three single-schema rules. Once the sweep is gone, they live here:

| rule | new home |
|---|---|
| `npc_offerings`: the key that matches `kind` is set | CHECKs `ck_npc_offerings_talk_node_on_talk: kind <> 1 OR talk_node_id IS NOT NULL` (and the same for shop/2, spell_shop/5). The FKs are NO ACTION, so ER 3823 does not apply |
| `status_effects.display_id` is NULL, never '' | CHECK `display_id IS NULL OR display_id <> ''`. Landed as `display_id <> ''` on the nullable column (HB-0230, 2026-09-30) - the same rule, since a CHECK passes a NULL |
| `items.effect_id` is 0 or an `item_effects` row | cannot be a CHECK (it spans rows) and 0 is a real state (sql.md). Moves to `item_service::load` as a refusal-to-load warning, the same place a missing definition is already caught |

## 3. What gets deleted once the keys are real

Cited 2026-09-29. **Deleted** means removed in phase P5 (sect. 8) unless it says P4 or P6.

| code | why it existed | after |
|---|---|---|
| `src/server/reference_sweep.h` + `.cpp` (148 + 699 lines), `run_reference_sweep` calls in `server/app.cpp` (dry run under `--self-test`, apply before sockets open; lines 471-484), `self_test_reference_sweep_classifier` (`app.cpp` line 325) | "FKs do not span files" (`reference_sweep.h` line 19) | X1-X13 and 2.7 enforce it at write time. Deleted whole |
| `account_service::delete_character` (`accounts.cpp` line 454): gamedata transaction first, then an unguarded player delete, plus the "FAILED after gamedata cleanup" branch | "the two databases can't share a transaction" (line 458) | one transaction: clear the X9 owner/window, delete the character; X3/X4/X5 and the player cascades do the rest. The `gamedata.db is not open -> refuse` branch goes: there is one connection |
| (P4) `m_gamedata_db` / `m_world_db` as separate handles in `account_service` (`accounts.h` lines 101-103), the login server's three `open` calls (`loginserver/app.cpp` lines 703-727) and their "unavailable" warnings | three files | three schema views on one connection |
| `table_builder::autoincrement()` and its comment (`models.h`, the block before `unique()`); `.autoincrement()` on `accounts.id` and `characters.id` (`player_model.cpp`); the header notes in `player_model.cpp` (lines 14-17) and `gamedata_model.cpp` (lines 13-15) | "a reused id would make a stale reference silently resolve to somebody else's character" | a real key refuses or cascades; `rowid()` (AUTO_INCREMENT) suffices |
| the `schema_kind` note "deliberately NO foreign keys between them" (`schemas.h` lines 13-16) | | rewritten |
| `world_runtime::load_character_spells` orphan pruning (line 5049) | a book row could name a spell that left world.db | X3 CASCADE removes it at the source |
| `handle_shop_buyback` "left for the boot reference sweep" branch (line 9669) | sweep cleans the row later | X6 CASCADE; the "definition failed to load" refusal stays |
| `load_ground_items` "unknown item_id (removed)" (line 2493) | a row could name a vanished item | X7 makes it unreachable. KEEP it anyway: "a definition item_service dropped at load" still exists (`decisions/reference-sweep.md`, G3 note) |

**Becomes one transaction** (no deletion; today they write two files with no transaction at all):
`handle_shop_sell` (line 9601: player item + buy-back row + gold), `handle_shop_buyback` (grant + gold +
remove the row), `handle_drop` / `spawn_ground_item` (2718 / 2639), `handle_pickup` / `take_top_ground_item`
(2779 / 2801). `grant_spell` (5084) already is one, and keeps it.

**Not deleted, although the brief expected it: the async presence query** (`service_delete_requests`,
`loginserver/app.cpp` line 325; `world_link::send_presence_query`). It asks whether the character is IN
PLAY, which is world-server memory, not a database fact. A live session re-saves its character about once a
minute (`environment.md` sect. 5.3), so the check stays. What changes is the delete it gates.

**Deleted in P4 from the facade (`database.cpp`):** `busy_timeout`, `text_timestamp_rows` +
`convert_history_timestamps` + the history half of `plan_schema_pass` (there are no text timestamps on a
MySQL database built fresh), `count("sqlite_master", ...)`, `backup_before_destructive_change`'s `VACUUM
INTO`, `PRAGMA user_version` in `record_baseline`, `SqliteOptions` in `open`, and `split_statements`'
`sqlite3_complete` + the `<sqlite/sqlite3.h>` include. **Deleted in P6:** `external/sqlite/`, `sch_sqlite*.lib`,
`<schemata/sqlite.h>`, every `python sqlite3` in the scripts.

## 4. Schemata upgrade path and upstream gaps

**Superseding note, 2026-09-29 - no workarounds.** The user: "Please make sure we are not doing work-arounds
with the Schemata library. I don't want us to accept half-worked solutions". Every "our workaround" in the
table below and in sect. 5.1-5.6 (idempotent merge seeds, the facade's own splitter, reconnect and session
timeouts, `CREATE DATABASE` in the facade, the 5.4 remove+insert, the FK-name lint) is WITHDRAWN: the phase
that needs it waits for the Schemata release carrying the requirement (R10-R21 in
[`mysql_transition/schemata_requirements.md`](mysql_transition/schemata_requirements.md); audit of 33 findings,
2026-09-29). P4 therefore waits for the rc carrying R10-R14, R16, R17 and R19. Existing code-side workarounds
(the byte-checksum fast path, the `sqlite3_complete` splitter, the pre-schema timestamp conversion) are removed
as each requirement ships; P1's offline `carry_int_keys.py` ran once before this rule and is not reused.

**Path:** rc.5 -> rc.6 (or the first rc that closes G1). Rebuild with `-D SCHEMATA_BUILD_MYSQL=ON
-D MySQLClient_ROOT="C:/Program Files/MySQL/MySQL Server 8.4"` (upstream `HOW_TO_VENDOR.md`), keep
`sch_sqlite` built until P6, and record the pin in `external/schemata/refresh.md`. `sch_mysql` and
`sch_sqlite` may share a binary; only `sch_mysql` + `sch_mariadb` may not. rc.6's own changes are wording and
SQLite bookkeeping STRICT, so rc.6 alone moves no fingerprint on MySQL (a fresh server has none).

**What rc.6 already covers on MySQL (read in the source, 2026-09-29):** DDL diffing with the same
refuse-destructive gate, FK generation and matching (including `mark_constraint_backed_indexes` for InnoDB's
own FK indexes), `GET_LOCK` per schema around `ensure_schema` and `migrate` (`schema_lock.h`), transactions
and savepoints with the server's status flags, prepared statements with bound parameters, `utf8mb4` by
default, collation aliases per dialect, TEXT/VARCHAR/LOB rendering and the LOB-key and LOB-default checks,
64-character name shortening, `is_alive()` via `mysql_ping`, and a connection pool (unused here).

**Gaps. The user owns `source/entityframeworkcpp`: these are REPORTED, never patched from here.**

| # | gap | severity for us | what we do meanwhile |
|---|---|---|---|
| G1 | **No foreign key into another schema.** `ForeignKey` has no schema field (`model.h`); DDL quotes `referenced_table` as ONE identifier (`ddl.cpp`, `quote(fk.referenced_table)`), so `player.characters` becomes one name; the reader scopes every query to `DATABASE()` and reads `REFERENCED_TABLE_NAME` but not `REFERENCED_TABLE_SCHEMA` (`reader.cpp`, `read_mysql_foreign_keys`); a key added outside the model is proposed for DROP as "not in the model" (`differ.cpp`, `diff_foreign_keys`), destructive, so the boot is refused. Suggested shape: a logical schema ALIAS on the key, bound to a physical name at `ensure_schema` time (as collation aliases are), because our schema names differ per environment and per test run (sect. 6, 7) and must not move the model fingerprint | **blocking** for three schemas | nothing that fights the differ. Q1: wait for G1, or go one-schema |
| G2 | **A data migration is not atomic on MySQL.** `migrate()` runs each statement in autocommit and records progress per statement (`migrate.cpp`, "DDL on the MySQL family commits as it goes"), even when every statement is DML. A 260-statement seed that fails at statement 150 leaves world.db half-written. Ask: an opt-in per migration (or DML-only detection) that runs it inside one transaction | high (world is the precious schema) | the seed is written idempotent (sect. 5.3), so a resumed run converges |
| G3 | `validate()` does not refuse, for `Dialect::mysql`, a CHECK naming an AUTO_INCREMENT column (ER 3818) or a column whose FK has a referential action (ER 3823). Both fail at CREATE TABLE instead | low | fixed in our models (2.3) |
| G4 | `MySqlOptions` has no client flags (so no `CLIENT_FOUND_ROWS`: an UPDATE reports CHANGED rows, 0 when the values already match), no connect/read/write timeouts, no SSL mode, no session init statements, no reconnect. The server drops an idle connection after `wait_timeout` (8 h) | medium | the facade pings after idle and reconnects (5.1); it sets `lock_wait_timeout` per session (R5); the one caller that reads `update() == 0` is fixed (5.4) |
| G5 | No public statement splitter. We split with `sqlite3_complete` today; upstream has a tokenizer (`src/sql/tokens.cpp`) but not as API. Ask: `split_script(text, Dialect)` | low | our own small splitter in `shared/db` (quotes, backticks, `--`/`#`/`/* */` comments, backslash escapes; no triggers exist) |
| G6 | Schemata never creates a schema and never states a table collation, so a model cannot say "this schema's default collation is X" | low | the facade creates the schema (`CREATE DATABASE IF NOT EXISTS ... COLLATE utf8mb4_0900_bin`) before `ensure_schema` |

## 5. The migration runner under MySQL

### 5.1 The facade (sql owns `src/shared/db/**`)

- **One connection per process:** a new `hb::shared::db::connection` owns the `schemata::driver::Connection`.
  `database` becomes a VIEW of one schema on it: same `insert/update/remove/select/count` signatures, so the
  23 consuming files do not change their calls. `database::transaction` is taken on the shared connection,
  so one guard spans all three schemas. Nesting is still refused (schemata refuses it).
- **Every identifier quoted, every table qualified:** `` `hb_player`.`characters` `` via
  `schemata::quote_identifier(name, Dialect::mysql)`. Fixes `localization.key`, and lets DML ignore the
  default schema.
- **`attach(kind, schema_name, data_migrations_dir, policy)`** per schema, in order world -> player ->
  gamedata: guard the name (sect. 6) -> `CREATE DATABASE IF NOT EXISTS` with the collation (G6) -> `USE`
  the schema (the reader and `migrate` work on `DATABASE()`) -> `ensure_schema` -> baseline row ->
  data migrations. An empty `data_migrations_dir` still means "consumer: no schema pass, no migrations".
- **Liveness:** before the first statement after N seconds idle (N well under `wait_timeout`), `is_alive()`;
  on false, reconnect with the same settings and re-apply the session settings, logged once at WARNING. Never
  inside an open transaction: there a lost connection is a failed transaction, reported as one.
- **Session settings after connect:** `SET SESSION lock_wait_timeout = <seconds>` (R5). `sql_mode` is left at
  the server's (it already includes `STRICT_TRANS_TABLES`).
- **`read_cell`** keeps dispatching on the model's type; BIGINT/DOUBLE/VARCHAR map as today.
- **`insert`** returns `last_insert_id()`. CORRECTED 2026-09-29 (server inventory): three callers use the
  generated id as a key (`accounts.cpp` 321->353, `world_runtime.cpp` 2926, 10033) - all on AUTO_INCREMENT
  tables, where MySQL's value is the generated one; every other caller tests only `< 0`.
- **Statement cache (recommended, measured first):** the facade prepares a fresh statement per call, which on
  MySQL is 3 round trips (prepare, execute, close). A cache keyed by SQL text brings that to 1. Decided by the
  numbers in P4's load measurement (R2).

### 5.2 Open order and authority

- World server: `connection` -> attach world, player, gamedata (the order the keys demand; today the order is
  player, gamedata, world, `server/app.cpp` lines 390-398).
- SUPERSEDED by Q4 (sect. 9.2): the login server ENSURES `player` and waits for world/gamedata; the world server
  ensures world and gamedata. The original text, kept for the record: **Login server becomes a consumer of all three** (empty migrations dir). Today it is a second authority for
  player.db, safe on SQLite because `ensure_schema` takes `BEGIN IMMEDIATE` (`decisions/server-data.md`). On
  MySQL, `GET_LOCK` would still serialise the two, but player's DDL now names world tables. A login server
  that builds player before the world server has built world fails on the cross-schema key. One authority
  removes the ordering hazard. The login server checks that each schema exists and its fingerprint matches
  (read-only), waits up to a bounded time for the world server, then refuses with a message that names the
  world server. `dev_servers.ps1` already starts the pair under a supervisor. Q4.
- `--allow-destructive-schema` stays DEV-only (the channel check in `database::open` moves to `attach`).

### 5.3 Baselines and data migrations

- `stage/server/db/<kind>/data/NNNN_*.sql`, `-- release:` and `-- baseline` headers, newest-baseline-onward,
  the byte-checksum fast path (`data_migration_checksums`) and schemata's statement checksums: **unchanged**.
- Old SQLite-dialect files (`world/data/0001`, `0002`, and P1's reshaped baseline) stay in the tree and never
  run: a newer baseline supersedes them (`collect_data_migrations`). They are still read and linted each boot,
  as today.
- **The first MySQL baseline is `world/data/<next>_seed_world_content.sql`, written by `extract_world_seed.py`
  in a MERGE form**, because delete-first cannot survive inbound keys: with X1/X2 NO ACTION, `DELETE FROM
  items` fails once a player owns an item. With CASCADE on X3/X6-X13, it would silently wipe spell books and
  gamedata at every new baseline. The form:
  1. parents-first, `INSERT INTO ... VALUES ... AS new ON DUPLICATE KEY UPDATE col = new.col, ...`
     (the 8.0.19+ alias form; `VALUES()` is deprecated);
  2. children-first, `DELETE FROM t WHERE id NOT IN (...)` for the rows the seed no longer states. The lists
     are short where it matters (items 16, maps 79, spells 64, creatures 101, creature_spawns 255). A delete
     blocked by a player's reference fails loudly, which is correct;
  3. `gameobjects` (50,794 rows, referenced by nothing) may stay delete-first + batched inserts, to keep the
     file near today's 2 MB;
  4. a self-referencing table (`aspects`) in topological order (measured: 5 of 9 rows precede their parent);
  5. identifiers in backticks; a backslash in a value refused by the extractor (0 today) rather than
     escaped, so a seed can never depend on `NO_BACKSLASH_ESCAPES`.

  Every statement is idempotent, so a run resumed by G2's per-statement progress converges on the same rows.
- The baseline contract text in `database.h` (`baseline_marker`: "written delete-first") is updated to "states
  the whole content; rows it does not state are removed".

### 5.4 Drift checks

- Model drift: `ensure_schema` with the fingerprint fast path, refuse-destructive by name, DEV opt-in:
  unchanged, now per schema (`__schemata_meta` lives in each schema).
- Data-migration drift: schemata's checksum refusal of an edited applied migration: unchanged.
- `record_verified_migration_bytes` decides insert-vs-update on `update() == 0` (`database.cpp`, line 1040).
  On MySQL without `CLIENT_FOUND_ROWS` a same-value UPDATE reports 0 and the insert then collides. Replace
  with remove + insert inside its existing transaction. CORRECTED 2026-09-29: it is NOT the only reader -
  `world_runtime.cpp` 9942 treats `< 1` as a failed gold debit - so the connection sets `found_rows` (R11) and
  `update()` counts matched rows as SQLite did.
- NEW: an environment stamp per schema (sect. 6) checked on every attach.

### 5.5 The frozen legacy chain, `schema_migrations`, `user_version`

- The 139 chain files stay frozen; `db_migrate_verify`'s static lint of them stays.
- `schema_migrations` stays in each model, and a fresh MySQL schema gets the one synthetic baseline row as
  today (`record_baseline`), so `migration_history()` answers 118 / 13 / 8. The two callers
  (`spell_service.cpp` lines 304 and 914, degraded-schema messages) keep working unchanged.
- `PRAGMA user_version` has no MySQL equivalent and is dropped. Nothing but `record_baseline` writes it and
  nothing in C++ reads it (the verify scripts do; sect. 7).

### 5.6 The DEV destructive opt-in's backup

`VACUUM INTO "<file>.pre_destructive_<UTC>.bak"` becomes a copy of the schema on the same server:
`CREATE DATABASE <schema>__pre_destructive_<UTC>`, then `CREATE TABLE ... LIKE` + `INSERT ... SELECT` per table,
FK checks unaffected (LIKE does not copy foreign keys). The facade logs the name, and nothing drops it. No
external executable in the server. For hand work, a PM tool (`db_snapshot.ps1`, `mysqldump
--single-transaction` into `.claude/.backups/<set>/mysql/`) is the companion to `backup.py`, which is
file-only.

### 5.7 Moving world.db's rows (the one-shot)

1. P1 (on SQLite) reshapes world to int keys through the extractor's adapter and a new SQLite baseline,
   proven by a **round-trip hash**: the new rows mapped back to names hash to `32aa5631...`, the pre-change
   hash.
2. P4: `extract_world_seed.py --db bin/server/data/world.db --out world/data/<next>_...sql` (still reading
   SQLite, writing the MySQL merge form). The world server's first boot on MySQL applies it as the baseline.
3. Proof: `extract_world_seed.py --hash --mysql hb_world` (new MySQL reader: pymysql,
   `START TRANSACTION WITH CONSISTENT SNAPSHOT`, the same `literal()` and `content_hash()`) **must equal**
   `--hash` of the live SQLite file. Same shape both sides after P1, so equality is exact. DOUBLE round trip
   is covered by the same comparison.
4. The SQLite files stay untouched on disk until the user confirms (P6), so the fallback is `git revert` plus
   the same files.

## 6. Config and environments

**Config block** (both servers; replaces `databases` paths in `worldserver.json` / `loginserver.json` and
both `default_config()`s):

```json
"database": {
  "host": "127.0.0.1",
  "port": 3306,
  "user": "root",
  "password": "root",
  "schemas": { "world": "hb_world", "player": "hb_player", "gamedata": "hb_gamedata" }
}
```

- **DEV:** root/root in the tracked `bin/server/*.json` (user decision 2026-09-28; the login pepper is already
  in that file). Q5 asks about a least-privilege user, since root is reachable from `192.168.1.10` and
  `172.17.%`.
- **Schema names carry no channel** (user decision 2026-09-29: `<server>.hb_<kind>.<table>`): every channel
  attaches exactly `hb_world`, `hb_player`, `hb_gamedata`; a DEV build also admits one `hb_verify_*` set
  (sect. 7), which TEST and PROD refuse. DEV, TEST and PROD are kept apart by running on separate MySQL
  servers, and the environment stamp below is the check that refuses a schema of another channel. (Until
  2026-09-29 the names were `hb_dev_*` / `hb_test_*` / `hb_prod_*` and were refused before connecting.)
- **Environment stamp:** each schema carries a one-row table `database_environment (id, channel, created_at)`,
  written when the facade creates the schema and compared on every attach, before any write; a schema
  with no stamp is refused, never adopted. A DEV build never opens a
  schema stamped TEST, whatever it is called.
- **Credentials outside DEV never live in a tracked file.** A TEST or PROD build reads them from the process
  environment (`HB_DB_USER` / `HB_DB_PASSWORD`) and refuses a config that carries a password or names
  `root`. `default_config()` writes the DEV block only on a DEV build; elsewhere it writes host/port/schemas
  and no credentials.
- The destructive opt-in stays DEV-only, unchanged.
- Nothing here is stood up for TEST or PROD; the rules are implemented and enforced, as for the build channel
  (`.claude/docs/versioning/environment_test.md`, `environment_prod.md`).
- Versioning: `sql_release` does not move (a version branch keeps its version); every new data migration
  declares `-- release: <sql_release as assigned>` as today.

## 7. Test and verify strategy

**Isolated per-run schemas instead of isolated files under `build/`:** a verify run uses
`hb_verify_<script>_<UTC yyyymmdd>t<hhmmss>_{world,player,gamedata}` (all lowercase, script tag at most 8
characters, at most 43 characters so the DEV opt-in's `__pd_<stamp>z` copy fits MySQL's 64). It creates them through
the server under test, drops them at the end (gamedata, player, world), and a sweep at the start drops any
`hb_verify_*` schema older than 24 hours left by a crashed run. The DEV guard admits `hb_verify_*`, so scripts never
touch the live `hb_world` / `hb_player` / `hb_gamedata`. A shared helper dot-sourced by the scripts (`src/tools/scripts/db_schemas.ps1`: names,
create-config, drop, query through `mysql.exe --default-character-set=utf8mb4`) replaces each script's own
`Remove-Item build\...` and python sqlite3 blocks. The drop is `DROP DATABASE`, not a file delete, so the
absolute-path delete rule does not apply to it, but only names the script itself generated are dropped.

| script | today | on MySQL |
|---|---|---|
| `db_migrate_verify.ps1` (486 lines, 7 steps) | `build/dbtest` files; python sqlite3 reads `user_version` and history (lines 239, 297, 324); step 4 builds an OLD-shape player.db by replaying the SQLite chain | steps 1, 2, 3, 5, 6, 7 on `hb_verify_` schemas; `user_version` checks dropped; **step 4's old-shape upgrade deleted** (no SQLite chain can reach MySQL); replaced by "a destructive model drift is refused by name; under the DEV opt-in it is applied after a `__pre_destructive_` copy". NEW: X1-X13 present in `information_schema.REFERENTIAL_CONSTRAINTS` with the agreed rules; one refused orphan insert per schema pair; one cascade (delete a character -> its buy-backs gone); the environment guard refuses a non-channel name |
| `world_boot_verify.ps1` | python sqlite3 history check (line 129) | pymysql / `mysql.exe` against `hb_verify_` schemas; world seed content hash equals the seed header's |
| `world_self_test_verify.ps1` | config with `.db` paths | config block only |
| `handoff_verify.ps1` | "migrate once single-threaded so the two servers never race" (lines 84-96) | world server first (sole authority), then login; the one-shot migrate step goes |
| `load_measure.ps1` | the same one-shot; a `database is locked` workaround (line 150) | both go; also the P4 performance gate (R2) |
| `dev_grant_spell.ps1` | python sqlite3, spell BY NAME (lines 37-48) | DELETED at P5 (2026-09-29): the test kit grants spells, and the magic shop grants them in game |
| `extract_world_seed.py` | reads SQLite, writes SQLite dialect | P4: reads SQLite or MySQL (`--mysql <schema>`), writes the merge form; P6: SQLite reader removed |
| `stage/server/db/dev/*_fixture.sql` (4 files, 1,246 lines; `strftime`, `COLLATE NOCASE` TEMP tables, spells by name) | run by hand through python sqlite3 | rewritten for MySQL (`UNIX_TIMESTAMP()`, spell ids) by `sql` in P6; they are not migrations, so rewriting in place is allowed |
| `gen_*_seed.ps1` (5 world generators) | write into the FROZEN chain files (sect. 10) | retired in P6; `extract_world_seed.py` is the only seed path |
| `backup.ps1` | file change sets | unchanged; `db_snapshot.ps1` added for schema snapshots (5.6) |

**Self-tests:** none uses a database (sect. 0), so nothing is ported. `self_test_reference_sweep_classifier`
is deleted with the sweep (P5). The `--self-test` boot still opens the configured schemas and runs the
in-process checks; `world_self_test_verify` gives it `hb_verify_` names.

**Every phase ends with** the build (Debug + Release), the verify scripts that phase touches, and a `test`
agent pass. The test agent reports `verified` / `failed` / `unverified`; the PM checks `git status --short`
for strays and `SHOW DATABASES LIKE 'hbv\_%'` for leftover schemas.

## 8. Phases

### 8.0 Is a temporary dual backend worth it? No.

- One `data/` directory cannot hold two dialects' baselines: once a MySQL-dialect baseline lands, a SQLite
  boot would run it and fail. Dual support means two files per data migration for the whole overlap.
- X1-X13 have no SQLite form, so the sweep, the two-transaction delete and the AUTOINCREMENT guards would
  have to live on in the SQLite path: the very code the move deletes.
- The switch is already confined: the call-site API does not change (5.1), so a dual backend buys no
  incremental migration of callers. What changes is `database.cpp`, two `app.cpp` open blocks, two configs and
  the scripts.
- Rollback without one: `git revert` of the switch plus the untouched `.db` files (5.7).

What IS worth it: land every SQLite-compatible step first (P1 reshape, P3 model fixes), each verified on
SQLite, so the switch (P4) is a pure platform change with an exact hash proof. A read-only SQLite reader
survives in `extract_world_seed.py` until P6. That is tooling, not a backend.

### 8.1 The phases

| phase | owner(s) | contract first | lands on | size |
|---|---|---|---|---|
| P0 decisions | PM + user | - | nothing | S |
| P1 int-key reshape | sql, server | C1 | SQLite | M-L |
| P2 vendoring | PM | - | SQLite (links MySQL, unused) | S-M |
| P3 MySQL-ready models | sql | C2a | SQLite | S |
| P4 the switch | sql, server, PM | C2 | MySQL | L |
| P5 delete the workarounds | server (+ sql for 2.7) | C3 | MySQL | M |
| P6 discard SQLite | PM, sql | - | MySQL | M |

Client: no work in any phase.

**P0 - decisions (PM, user).** The PM raises G1-G6 with the user (owner of the Schemata repo) and gets
answers to Q1-Q10. Agree C1. No code. Verify: the answers are recorded in this file and in
`decisions/server-data.md`. Size S.

**P1 - int-key reshape on SQLite (sql, server).**
- C1 (server <-> sql schema contract, agreed before either writes): the eight columns of 2.5 with type
  BIGINT NOT NULL, the new unique `UX_character_spells_character_id_spell_id`, the new indexes, and the
  world baseline id the server's code requires.
- sql: the models; the extractor's adapter (name -> id) is PM tooling built to sql's spec; a new world baseline
  (SQLite dialect) with the round-trip hash (5.7); player and gamedata rebuilt from the models (disposable).
- server: every call site in 2.5 resolves ids through `map_service` / `spell_service`; the sweep's catalog and
  classifiers switch to ids (it still runs until P5); `accounts.cpp` creates positions with the starting
  map's id.
- Verify: `db_migrate_verify`, `world_boot_verify`, `world_self_test_verify`, `handoff_verify`; round-trip
  hash; test agent in game: log in, walk through a teleport, learn and cast a spell, drop and pick up, the
  sky persists across a restart. Size M-L (about 60 call sites in 6 files).

**P2 - vendoring (PM).** Rebuild Schemata (rc.6, or the rc carrying G1) with `sch_mysql`; vendor Connector/C
headers + import lib under `external/mysql/` (Q6 picks the library); copy `libmysql.dll`,
`libssl-3-x64.dll`, `libcrypto-3-x64.dll` beside `server.exe` / `loginserver.exe` in the build and the `bin/`
deploy; third-party notices (`gen_third_party_notices.py`); `refresh.md` updated. Nothing calls it yet.
Verify: both servers build and start on SQLite exactly as before; a missing DLL is caught by a deploy
check, not at a user's launch. Size S-M.

_DONE 2026-09-29 on rc.7 (`2f62d209`): `external/mysql/` holds the MySQL 8.4.8 client from the local server install
(Oracle ships no standalone Connector/C since 6.1); `sch_mysql[d].lib` linked by both servers through `mysql.props`,
and neither exe imports `libmysql.dll` until something calls it. The DLLs are NOT copied into the shared build
output - the client deploy copies every `*.dll` there into `bin/client` - but by `deploy_assets.ps1 -Side server`,
which throws when one is missing (R10's deploy check) and strips them from a client folder. Notices: the client
notices file stays client-only (its scope note now names the MySQL client as server-only); the servers are not
distributed, so they get no notices file. Pins and hashes: `external/mysql/refresh.md`, `external/schemata/refresh.md`._

**P3 - MySQL-ready models on SQLite (sql).** Everything in 2.1-2.3 that SQLite also accepts: `max_length` on
key text (STRICT SQLite stores it as TEXT), the MySQL collation line beside the SQLite one, CHECKs off the
three identity columns, `character_position` / `world_clock_state` without identity, the buyback index
order, `autoincrement()` still present (removed in P5 with its reason). C2a: the VARCHAR sizes of 2.1, agreed
with server (a name longer than its VARCHAR must be refused before it reaches the database). Verify: every
verify script on SQLite; `validate()` for `Dialect::mysql` passes on all three models (a small
DEF_CLAUDE_TESTING self-test calling `Model::validate(Dialect::mysql)`, no server needed). Size S.

_DONE 2026-09-29: `max_length` on every key text column (sizes per C2a; the fixed wire fields already cap
name 10 / email 50, so no packet change), `nocase` -> `utf8mb4_0900_as_ci`, the identity CHECKs dropped,
`character_position` / `world_clock_state` plain keys, the buyback index reordered. `mysql_model_problems()`
runs in the world self-test. Applied live: world.db 0 statements (hash `43078150...` unchanged), gamedata the
one index rebuilt. SQLite load baseline for the P4 gate: `build/loadtest_results/results-p3_sqlite-{release,debug}.txt`._

**P4 - the switch (sql, server, PM).**
- C2 (both contracts at once): X1-X13 with their ON DELETE; the facade API (`connection`, `attach`, schema
  views, the shared transaction); the config block; the environment stamp table; login-as-consumer (Q4).
- sql: the facade (5.1-5.6, 6), the cross-schema keys in the models (via G1, or the one-schema fallback), the
  MySQL world baseline written by PM tooling to sql's spec, the facade's own `split_script`.
- server: config parsing and the new open order in both `app.cpp`; the login server as consumer with its
  bounded wait; nothing else (the call sites are unchanged by 5.1).
- PM: `db_schemas.ps1`, every script in sect. 7's table except the fixtures, `extract_world_seed.py`
  `--mysql` reader + merge writer, `db_snapshot.ps1`, `bin/server/*.json`, `dev_servers.ps1`.
- Verify: the hash proof (5.7); all verify scripts on `hb_verify_` schemas; the X1-X13 enforcement checks;
  **performance gate:** `load_measure.py` at the counts `network-dual-connection.md` sect. 1 used, Debug AND
  Release (`.claude/docs/performance_measurement.md`), compared with the same run on SQLite at P3. A tick
  hitch from `save_all_players` decides the statement cache and per-player save transactions (R2). The test
  agent does a full session (create account, character, play, delete the character) against `hb_world` / `hb_player` / `hb_gamedata`.
  Size L.

**P5 - delete the workarounds (server; sql for 2.7).** Everything in sect. 3's table; the one-transaction
handlers; 2.7's CHECKs (sql) and the `item_service` effect check (server); `autoincrement()` removed (sql).
C3: the transaction scope of each handler in sect. 3, agreed before server writes. Verify: build; verify
scripts; test agent: delete a character that has buy-backs and an owned ground item (both go / free in one
step); kill the server mid-sale and confirm nothing half-written. PM updates `decisions/reference-sweep.md`
(RETIRED) and `decisions/server-data.md`. Size M (about -900 lines).
Also in P5 (user, 2026-09-29): **the facade audit** - a read-only pass over `src/shared/db/**`, `src/schema/**`
and the db tooling for every place our layer does something Schemata could own (known: the field-map
INSERT/UPDATE/DELETE/SELECT builder, by-name row decoding, the data-migration directory resolution, plus the open
items of the 2026-09-29 33-finding audit). Each finding becomes an R-number and a Schemata report
(`mysql_transition/schemata_reports/`), or is deleted; nothing is kept as our own gap-filler (user rule: "We should
always lean on Schemata to fill gaps, not fill gaps ourselves").
**C3 agreed (PM, 2026-09-29; drafts `working/.claude-working/{server/p5_inventory.md, sql/p5_contract.md,
sql/p5_facade_audit.md}`).** Measured corrections to sect. 3: sell / buy-back / drop / pickup / `grant_spell` (and buy,
repair) are already one atomic worker unit each (db_off_tick P3, 6dce964) and stay worker units; the login server's
separate handles and the `schemas.h` / model header notes went in P4. What is left: delete the sweep
(`reference_sweep.*`, its `app.cpp` call and self-test, dead `offering_reference_column`), then sql retires
`database::select`; `delete_character` is ONE direct transaction on the login server - clear the ground item's owner
AND protection window (X9; owner alone fails 3819, a still-owned item fails the delete with 1451), then delete the
character; X4 and the player cascades remove position, items, spells and buy-backs (sect. 3 named X3/X5 - wrong);
`item_service::load` warns on an unresolved `effect_id` without dropping the item; the dead `is_open()` guards go.
User decisions (2026-09-29): **the three `npc_offerings` CHECKs apply now** through one PM-run DEV world boot with
`--allow-destructive-schema` (R35 makes any new CHECK destructive); the `display_id <> ''` CHECK waits for R37 (a
literal never verifies on MySQL); **`load_character_spells` keeps and warns** on a book row whose spell was skipped
at load, instead of deleting it. `autoincrement()` removal is 0 ops on MySQL. Schemata-named foreign keys (audit A1)
wait for R36 (a rename is destructive on MySQL); `read_schema` for the table count (A2) goes in now. Audit gaps filed
as R34-R42 (`schemata_reports/2026-09-29-p5-audit.md`).

**P6 - discard SQLite (PM, sql).** Once merged and verified, and after the user confirms: remove
`external/sqlite/`, `sch_sqlite*`, the SQLite includes and props; remove the SQLite reader from
`extract_world_seed.py`; sql rewrites the four dev fixtures; (the `gen_*_seed.ps1` scripts were already retired 2026-09-29); rewrite
`environment.md` sect. 5, `database_versioning.md` (already stale, sect. 10), `.claude/agents/sql.md`'s
"three databases stay separate ... guarded" rule; ARCHIVE `bin/server/data/*.db*` and the `.bak` files there
into a verified zip under `working/reference/historical/databases/` (user, 2026-09-29: "archive them instead of
delete"; the P3-rc10 snapshots went to `sqlite_snapshots_2026-09-29.zip` the same way), then remove the originals
(literal absolute paths) and the tracked 0-byte `bin/server/data$d.db`. Gate (user, 2026-09-29): only "once we
confirmed every test passes for MySQL migration" - every verify script, load_measure Debug + Release, and a test
agent session including items, spells and the delete cascade. Verify: a clean build
with no SQLite symbol in either exe (`dumpbin /symbols` or a link without the lib); all verify scripts. Size M.
**P6 BUILT 2026-09-30** (user go-ahead: "Fix these"; ticket HB-0167). The gate's load_measure was not run: the user
put it on hold (2026-09-29). Everything else went as written above:
- **sql:** the backend is gone from `src/shared/db` and `src/schema`; `database_config` silently ignores an old
  `databases` block; the four fixtures are MySQL; `extract_world_seed.py` reads MySQL only and its output is
  byte-identical to `0004`.
- **server:** SQLite-as-current comments corrected.
- **PM:** `external/sqlite/`, `sch_sqlite[d].lib` and `schemata/sqlite.h` deleted, with the props, vcxproj, notices,
  refresh and readme rewired; 19 `bin/server/data*` files archived (`sqlite_final_2026-09-30.zip`, sha256-verified
  per file) and removed; `databases` blocks dropped from both jsons.
- **One deviation, agreed by the PM:** removing `Table::strict` and the `Dialect::sqlite` collation changes all
  three model fingerprints. 0 DDL on copies of the live schemas; new world `a78f6c7cac4c4756` / gamedata
  `4118225ac8e985d9` / player `0d1e87134921bacb`. Schemata gap R44
  (`schemata_reports/2026-09-30-p6-fingerprint.md`); the dev pair re-records on its first boot on the P6 build.
Deferred (user, 2026-09-29, "whatever the most optimized path is"): making the `hb_schema` hash independent of the
checkout path - 6 absolute librarian member names remain after `/experimental:deterministic`; when worktree-parallel
work starts, pick the cheapest QUALITY fix (user: "It needs to be performant and reliable") - relative object paths
to lib.exe, or hashing member contents - judged by: identical hash for identical source in any checkout, a changed
hash for any code change, no measurable build-time cost, and no new moving part that can silently drift.

## 9. Risks and open questions

### 9.1 Risks

| # | risk | mitigation |
|---|---|---|
| R1 | G1 not taken up, or slow: the three-schema design has no way to declare its keys | Q1 fallback: one schema per environment, rc.6 as it is. P1-P3 are useful either way and do not wait |
| R2 | per-statement cost: SQLite was in-process; MySQL is a TCP round trip x3 per facade call (fresh prepare) plus two fsyncs per autocommit write (`flush_log_at_trx_commit=1`, `sync_binlog=1`). `save_all_players` writes per player per save | measure at P4 (Debug + Release); statement cache; one transaction per player save; never raise durability settings to hide it |
| R3 | half-applied world seed (G2) | idempotent merge seed; G2 upstream |
| R4 | idle login server loses its connection after 8 h (`wait_timeout`) | ping-after-idle + reconnect (5.1) |
| R5 | an ALTER waits on a metadata lock for `lock_wait_timeout` = one year if another session holds a transaction on that table | session `lock_wait_timeout` set by the facade; one authority (5.2) |
| R6 | binlog growth: every `hb_verify_` build writes ~2 MB of seed and 50k rows to the binlog, kept 30 days | Q7: `SET SESSION sql_log_bin = 0` for `hb_verify_` builds (root may), or binlog off on the dev server |
| R7 | root/root reachable from the LAN (`root@192.168.1.10`, `root@172.17.%`) with the password in a tracked file | Q5: a least-privilege DEV user limited to `hb_%` / `hb_verify_%` from localhost |
| R8 | client library licence: Oracle's libmysqlclient is GPL-2.0 with the Universal FOSS Exception | Q6: MariaDB Connector/C (LGPL-2.1) also reaches MySQL 8.4 through `sch_mariadb` |
| R9 | NO ACTION on X1/X2 turns a content removal into a refused baseline while players hold the item or stand on the map | intended; a retiring migration first moves the players' rows (authoring rule for sql.md in P6) |
| R10 | a missing `libmysql.dll` / OpenSSL DLL stops the exe before `log::initialize`, so no log line says why | deploy check in P2; `dev_servers.ps1` checks the DLLs before launch |
| R11 | parallel worktrees (planned, memory `pending-workflow-and-layout-change`) share one MySQL server and would share `hb_world` / `hb_player` / `hb_gamedata` | Q8: per-worktree DEV names (`hb_<worktree>_<kind>`) |
| R12 | NOCASE -> `0900_as_ci` folds non-ASCII case too | nocase columns hold validated ASCII names; no measured row differs |
| R13 | the cross-schema FK names must be unique per SCHEMA in MySQL (not per table) | generated names carry the table name (`add_foreign_key`), so they are; the lint checks it |

### 9.2 Open questions for the user

- **Q1 - ANSWERED 2026-09-29:** keep three schemas; G1 goes into Schemata. The user: "Please continue as if
  Schemata has foreign keys, but present me with the requirements you need for it. I will pass it along to
  the Schemata agent". The requirements (G1 as R1-R9, G2-G6 as R10-R14):
  [`mysql_transition/schemata_requirements.md`](mysql_transition/schemata_requirements.md). The one-schema
  fallback is retired unless G1 stalls.
- **Q2 - ANSWERED by rc.8 (R10):** a data-only migration runs as one transaction on MySQL, its history row inside it.
- **Q3 - ANSWERED 2026-09-29: the planned defaults** (X1/X2 NO ACTION, X3 CASCADE, X9 NO ACTION cleared in the delete). ON DELETE, the three judgement calls: (a) an item or map a player holds can no longer be removed
  from world (X1/X2 NO ACTION); (b) removing a spell removes it from every spell book (X3 CASCADE, today's
  runtime pruning), or refuse instead; (c) a deleted character's ground items keep existing and lose their
  owner (X9 NO ACTION + cleared in the delete), or drop the owner/window CHECK and let MySQL SET NULL.
- **Q4 - ANSWERED 2026-09-29:** a dedicated schema-change LIBRARY (`hb_schema`, owned by sql) holds the models,
  bindings, ensure order, data migrations, drift checks and the DEV destructive opt-in; each server calls it for
  ITS side only. The user: "The better option would be to build a library dedicated to schema changes", then
  "the loginserver calls changes to the login side of things. World calls changes to the world side of things".
  So login ensures `player`; world ensures `world` and `gamedata`. Consequence of the keys (X1-X13): player
  references world and gamedata references player, so a cold start is world -> player -> gamedata across the two
  servers - the login server waits for `world` before ensuring `player`, and the world server waits for `player`
  before ensuring `gamedata` (bounded waits, logged by name). NO standalone executable (user, same day: "the tool
  should be a library, not a executable - it must be embedded in both world and loginserver - and version checked
  when socket connected"; "Not a stand alone executable"); verify scripts drive the servers. The version check is
  a HASH OF THE BUILT LIBRARY BINARY (user: "Compute the hash of the built library binary"): `hb_schema`'s
  post-build step hashes its `.lib` into a generated header both servers compile in, and the login<->world link
  refuses on a mismatch, naming both hashes. For identical source to hash identically the library builds
  reproducibly (`/Brepro`, `/pathmap` for source paths, no timestamps); Debug and Release hash differently, so
  both servers must be one configuration - intended, they are built together. Lands with P4.
- **Q5 - ANSWERED 2026-09-29: root/root as decided** (the user chose it over a least-privilege user). Keep root/root for DEV as decided, or a least-privilege `hb_dev` user? Measured: root is also
  reachable from `192.168.1.10` and `172.17.%`.
- **Q6 - ANSWERED 2026-09-29:** Oracle MySQL Connector/C via `sch_mysql`. The user: "I would prefer using
  MySQL through out the project."
- **Q7 - ANSWERED 2026-09-29: skip it for `hb_verify_` runs** (`SET SESSION sql_log_bin = 0` in those sessions; the DEV servers still log). Binary logging on the dev server (on, `sync_binlog=1`, 30-day retention): keep it and skip it for
  verify schemas, or turn it off?
- **Q8 - PM default 2026-09-29: not yet.** No parallel worktrees exist; `hb_world` / `hb_player` / `hb_gamedata` stays one set, and the name guard is written so a per-worktree form such as `hb_<worktree>_<kind>` can be admitted later. Should parallel worktrees get their own DEV schema names?
- **Q9** Reshape the int keys on SQLite first (P1, one more ~2 MB SQLite baseline that never runs on
  MySQL), or fold the reshape into the switch (one step, but no exact hash proof across it)? Recommended:
  first.
- **Q10** When may `bin/server/data/*.db` and the old `.bak` files there be deleted: at P6, or later?

## 10. Discrepancies found while planning (reported, not fixed here)

- `.claude/docs/versioning/database_versioning.md` describes the retired runner: `user_version` "drives
  which migrations are pending", `applied_at` as text, drift as a warning, and `db_migrate_verify` backfill
  checks. The code (`database.cpp`) builds from models, stores Unix seconds, and refuses drift. Rewrite at P6
  at the latest.
- `.claude/docs/environment.md` sect. 4 says seed data is regenerated by the `gen_*.ps1` scripts. The five
  seed generators write into FROZEN chain files (`world/0003`, `0005`, `0007`, `0009`, `0010`). Running one
  would edit an append-only migration. The live seed path is `extract_world_seed.py`.
- `bin/server/data$d.db`: a 0-byte file, dated 2026-09-08, **tracked in git**; looks like an unexpanded
  `$d` in a script path.
- `plans/partial/cleanup_backlog.md` sect. 1 ("URGENT - Blizzard is tuned LIVE ONLY") is resolved: world `0107`
  recorded the live values, and the live world.db hashes equal to the tracked 0002 seed (sect. 0).
- `bin/server/loginserver.json` has no `gamedata` key; the login server falls back to its compiled default
  `data/gamedata.db`. It works only because both defaults agree. The P4 config block removes the fallback.

## 11. As built: what the db and schema code comments carried (filed 2026-09-30, HB-0168 wave 3)

Sect. 2-6 are the plan; this is what the built layer does and why, recovered from the comments cut out of
`src/schema/**` and `src/shared/db/**`. The pipeline order, the data-migration headers and the `schema_migrations`
table are `.claude/docs/versioning/database_versioning.md`; the binding schema standards are
`.claude/agents/sql.md` "Binding rules". Neither is repeated here.

### 11.1 The models (`src/schema/models/`)

- **Generated ONCE from the live dev databases, not from the 139 legacy .sql files**: a chain of ALTERs replayed from
  scratch does not always land on the same bytes the running server has. From then on the model is the source of
  truth and is edited by hand; the .sql files stay as history and are never replayed.
- **A column's type is also read back through the model.** `database::select_rows` reads each cell with
  `schemata::read_column`, which takes the type the MODEL declares, so a column missing from the model cannot be
  read correctly - deliberate pressure, since the model is meant to BE the schema. A column the live schema has and
  the model does not is read as TEXT on purpose: a wrong int64 guess hands back a silent 0 a caller may write
  straight back, where text makes the strict readers throw at the first row; the warning names what to add.
- **`gamedata` ships schema only, no seed.** Every row is produced by a running world (creature instances, the sky,
  the clock, items on the ground, buy-back); a fresh gamedata is empty and the world respawns it from its spawn
  definitions. `player` is never seeded either: a data migration that touches it is a backfill. Only `world` is
  content, and its seed is the data migration.
- **Standards 1-3 are enforced, 4-5 are held by review.** `validate()` refuses no primary key and a nullable PK
  column; `table_builder::take` refuses a nullable `unique()`/`unique_index` column and a foreign-key column that
  leads no index, and runs once the table is complete so declaration order cannot dodge it. Flags carrying
  `IN (0, 1)` and timestamps in Unix seconds are about what a column MEANS, which no builder can see. Why an FK
  column must lead an index: without one every DELETE or key change on the PARENT scans the whole child table -
  quadratic the day somebody deletes a parent's rows in bulk, and invisible until then. The check is on the leading
  column only; InnoDB wants all the key's columns as a prefix and creates one itself, named after the key, when no
  declared index has them.
- **Identity (`rowid()`) only on a LONE integer primary key**: never composite, never TEXT - the engine generates
  neither, and claiming it would make the differ see drift for ever. A key always written explicitly is `key()`
  alone (sect. 2.3, ER 3818).
- **CHECKs.** The model holds every CHECK; a rule added in SQL alone is not part of the schema. An expression is
  compared on normalised tokens, so spacing, quoting and keyword case need not match the stored text. Since rc.4 a
  CHECK is split at its top-level AND on both sides, so an AND-joined model expression equals the same rule stored as
  two CHECKs and the reverse (measured both ways: no drift, 0 applied). BETWEEN, OR and NOT are NOT split:
  `x BETWEEN 0 AND 10` against `x >= 0 AND x <= 10` is a destructive rebuild in both directions, so a rule stored in
  such a shape is declared in that same shape. `flag()` spells `IN (0, 1)` once so no table writes `IN (1, 0)` or
  `BETWEEN 0 AND 1`. A `table_check`'s name is written into a database the model builds and takes no part in matching
  (Schemata recognises the rule by expression). `defaults()` is raw SQL for a FRESH build only: Schemata never diffs a
  default, since engines rewrite them on the way in.
- **Foreign keys.** ON UPDATE is NO ACTION everywhere (not a parameter). On MySQL the key's NAME is part of the key:
  Schemata finds a live key by name, so a rename is a destructive drop + add until R36 makes it a rename (R36 shipped
  in rc.12; we still run rc.11). The builder names a key `FK_<table>_<ref>_<every column>`, the name every live key
  carries; Schemata's own form (rc.7, `FK_<table>_<ref>_<first column>`) differs only on the three composite keys,
  and adopting it waits for R36 (P5 audit A1). A name past 64 characters is shortened by
  `schemata::generated_identifier()` to 55 characters, `_` and eight hex digits of the whole name's hash, so two long
  names sharing a start still differ; a composite key is the likeliest to pass 64.
  - `references_composite` is a different NAME, not an overload of `references`: both would take four arguments that
    convert from a braced list or a literal, and MSVC refuses `references({"a", "b"}, ...)` as ambiguous (C2668).
  - A composite key to `characters(id, account_id)` needs the parent to hold a unique key over exactly those columns
    (`unique_index`) or MySQL refuses to create it. MATCH SIMPLE: a child row with NULL in ANY column is not checked
    at all, which is what lets `player_items` keep account storage as `character_id` NULL.
  - A cross-schema key names the referenced schema by ALIAS, the referenced kind's `database_key` ("world" or
    "player"), never a physical name, so the model fingerprints the same in the live `hb_*` schemas and in every
    `hb_verify_*` run. The referenced columns must be the other table's primary key or a unique index over exactly
    them; `ensure.cpp` binds the other model, so that is checked before the server is asked.
  - A composite UNIQUE matches an existing constraint over the same columns IN THE SAME ORDER; one the model builds
    is named in Schemata's `UX_<table>_<column>...` form.
- **Unset is NULL, retired sentinels included**: `characters.cur_hp/cur_mp/cur_sp` NULL = "not stored yet" (a
  character never saved enters at full, derived from its stats; was -1); `status_effects.display_id` NULL = no
  display look (was `''`; its `display_id IS NULL OR display_id <> ''` CHECK waits for R37).
- **World's CHECKs are authoring guards** the seed must satisfy: a lowercase-only key, a 0/1 flag, a non-negative
  count, a reference that belongs to one kind of row. The legacy chain's CHECKs (spell-era migrations, 0055 onward)
  all survived into the model, joined by the 2026-09-16 standards' `IN (0, 1)` on every unguarded flag and the kind
  guards on `npc_offerings` and `spell_outcomes`; none floors an identity column (ER 3818). `spell_outcomes`
  references belong to the kinds that read them, one direction only ("NULL on every other kind", as
  `npc_offerings`): `item_id` to create_item (8), `status_effect_id` to apply_status / remove_status (6 / 7),
  `creature_id` to summon (9), `field_outcome_set_id` to place_field (12).

### 11.2 The connection and the facade (`src/shared/db/`)

- **A session defaults to `information_schema`**: read-only and there before any schema of ours, so every statement
  names its schema and an unqualified one fails loudly instead of writing somewhere. It is also why a kept prepared
  statement can never run against the wrong schema.
  Reconsidered 2026-10-18 (a home schema per view, one session each): no direct performance gain expected (not
  measured), more sessions and split statement caches; the user kept the current layout ("We can leave it as is for
  now"). Schemata APIs that emit unqualified names are covered by schema-target requests instead (R29, R49).
- **The statement cache is bounded** because `max_prepared_stmt_count` (16382 by default) is shared by every (2026-10-01, rc.16, HB-0257: 352 statements = 128 kept row counts + 4 varying write shapes x 24 chunk statements + 128 own texts; idle limit 4 h, since at 300 s a sky row count's statement was closed before the count recurred. Each new varying-count write shape adds 24 places - `connection.h`, `external/schemata/refresh.md`.)
  connection to the server: a few connections per process at this bound stay far inside it, and a shape past it is
  simply prepared again (R27, rc.11: 256 statements, 300 s idle).
- **The schema name is `[a-z0-9_]` only** because `lower_case_table_names = 1` folds a schema name, so a capital would
  be stored as something other than what the config says. TEST and PROD refuse `root` and missing credentials in the
  facade as well as in the config parser (defence in depth).
- **Failure keeps the old contract.** Schemata reports failure by throwing; every `database` method catches at that
  boundary and keeps the `bool` / `-1` / empty contract the call sites were written against. `last_failure()` says
  WHY, set by every call that fails and cleared by the next call on that connection (db_off_tick C5). The
  transaction's fate is Schemata's own verdict (`transaction_loss`), never guessed here; a deadlock (1213) is told
  apart by its native code because Schemata raises it as a plain `query_error`; "refused before sending" (inside a
  transaction the server already ended, or a misuse) is the transaction's recorded loss. A guard's destructor has no
  caller to hand a bool to: a lost connection is reopened by the next call, what already failed (a commit in doubt)
  stays the recorded failure, and the destructor's is recorded only when nothing else was.
- **One transaction guard per connection, spanning all three schemas** (player + gamedata in one transaction, C7). A
  second guard on any view of the same connection is a nested begin, refused and logged; another connection's guard
  is independent; destruction without `commit()` rolls back. **A BEGIN that failed refuses the rest**: until the guard
  goes every call on its connection returns -1 / empty with "the transaction never began: ...", never autocommit,
  where the guard could not roll it back; `commit()` is then false.
- **Call sites never write SQL.** Every statement is built in `database` with bound parameters; names come from code,
  never user input, and are quoted anyway, so a field map is not an injection surface. A view is one schema on one
  thread's connection and is constructed only by `connection::attach` (hb_schema calls it once the schema is ready).
- **Reads.** `select_rows` returns rows ORDERED BY the model table's primary key in declaration order (MySQL
  guarantees no order without one); with a column list, column i of the set IS `columns[i]`, with an empty list
  (SELECT *) resolve each column by name once before the loop; empty on none or on failure - the log says which, and
  call sites do not branch on it. `insert` returns the generated id ONLY for an AUTO_INCREMENT key: after an insert
  that writes its key, or into a table without one, the value is unspecified - test only for -1. `max(column)` is 0
  for an empty table (every key it serves starts at 1) and -1 on failure; it serves a server that numbers new rows
  from MAX + 1 at boot (db_off_tick Q5, one writer per table).
- **Content is read tolerant, character data strict** (`cell_readers.h`): CONTENT (the hb_world loaders, `cache_service`)
  reads a missing column or a NULL as the type's zero; the player and runtime paths use `row_view`'s strict readers,
  which throw where a tolerant one would hand back a zero that becomes a stat written straight back to `hb_player` on
  the next save. Pick the side by what the table holds and do not convert a call site without saying why.
  Whether the split is right is still open (`plans/partial/cleanup_backlog.md` 2b).
- **`hb_schema` owns shape, the facade owns rows.** The DEV destructive opt-in's copy is backup policy, not schema
  management: raw SQL, and only there (`ensure.cpp`, C2 Q5). `attach_ensured` is the second connection's entry (the
  world server's persistence worker): it attaches world, player and gamedata WITHOUT ensuring or migrating, after
  read-only checks that each exists, is stamped for this channel and records this build's model fingerprint - nothing
  is created, migrated or written.
