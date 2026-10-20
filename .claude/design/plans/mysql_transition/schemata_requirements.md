# Schemata requirements for the Helbreath MySQL move

Written 2026-09-29 for the Schemata agent (upstream `C:\Users\ShadowEvil\source\entityframeworkcpp`, read at
`656d641` = v0.1.0-rc.6). Context: `../mysql_transition.md` sect. 2.4-2.6 and 4. Helbreath moves three SQLite
files (world, player, gamedata) to three schemas on ONE MySQL 8.4 server, so that references between them
become real foreign keys. The user decided (2026-09-29) to keep three schemas and add cross-schema keys to
Schemata. R1-R9 are that feature and are **blocking**; R10-R14 are the other gaps the plan found, in priority
order, each with the workaround Helbreath uses until it lands.

**Status (2026-09-29, rc.8 `8f169a9` vendored):** R1-R9 shipped in rc.7; R10-R14 shipped in rc.8, and rc.8's R12
also answers R23 (its `validate(mysql)` caught `ck_aspects_not_own_parent` naming an AUTO_INCREMENT `id`). OPEN:
R15-R22 and R24 - of those, **R16, R17 and R19 gate phase P4**; R14's addendum (`schema_exists`) is still open, since
`ensure_database` creates a schema but does not answer whether one exists. **rc.10 (`1da362e`) then shipped R15-R24 and the addendum; R25 (below, P4) is open.**

Target: MySQL 8.0+ (we run 8.4). MariaDB and SQLite support for cross-schema keys are NOT required (R8).

## Where it stands in rc.6 (why it cannot be done today)

- `ForeignKey` (`include/schemata/model/model.h:174`) has no schema; `referenced_table` is one name, and
  `belongs_to` resolves only against entities of the SAME `Model`.
- DDL (`src/sql/ddl.cpp:662`, `:775`) quotes `referenced_table` as ONE identifier, so `player.characters`
  would become the single name `` `player.characters` ``.
- The reader (`src/schema/reader.cpp:1856`) reads `REFERENCED_TABLE_NAME` scoped to `DATABASE()`, never
  `REFERENCED_TABLE_SCHEMA`.
- The differ (`src/schema/differ.cpp:675`, `diff_foreign_keys`) compares table names only, and proposes
  dropping a live key that is not in the model - destructive, so a key we added by hand refuses the boot.
- The fingerprint (`src/model/model.cpp:342`) hashes `referenced_table` only.

## The feature: a foreign key into another schema

**R1 - Declaration.** A key on an entity in one `Model` can reference a table in another schema, named by a
LOGICAL schema alias chosen by the model (e.g. `"world"`), plus the table and its columns. Both forms we need:
- a single column: `player.player_items.item_id -> world.items(id)`
- a composite: `gamedata.buyback_history(character_id, account_id) -> player.characters(id, account_id)`

Each takes ON DELETE / ON UPDATE as same-schema keys do (we use NO ACTION and CASCADE). The key name stays
model-chosen or generated as today (`generated_identifier(..., Dialect::mysql)`), unique per schema.
Typed declaration against the other model's entity (a `belongs_to` across models) is welcome but not
required; alias + table + columns is enough.

**R2 - Binding at run time.** The alias maps to a PHYSICAL schema name supplied when the schema is ensured
(e.g. a `DiffOptions` / context field `schema_bindings = {{"world", "hb_dev_world"}, ...}`), NOT in the model.
Our physical names differ per environment and per verify run (`hb_dev_world`, `hb_test_world`,
`hbv_<run>_world`). An alias with no binding is an error from `validate()` / `ensure_schema()` naming the
alias - never silently treated as the current schema.

**R3 - Fingerprint.** The model fingerprint hashes the alias (and table/columns/actions), never the physical
name, so the same model fingerprints identically in every environment and every test run.

**R4 - DDL.** MySQL emits ``REFERENCES `<physical>`.`<table>` (<cols>)`` with both parts quoted separately,
in CREATE TABLE and in ALTER TABLE ADD CONSTRAINT, with the referential actions as today.

**R5 - Reader.** The MySQL reader returns, for each key, the referenced schema as well
(`REFERENCED_TABLE_SCHEMA`), mapped back to its alias through the R2 binding. A key into the current schema
reads exactly as today. A key into a schema that has no binding is still reported (so the differ can see it).

**R6 - Differ.** A live cross-schema key that matches the model (alias, table, columns, actions) is equal:
no operation. A mismatch is drop + add, as for a same-schema key. A live cross-schema key not in the model is
proposed for drop as today. Re-running `ensure_schema` on an unchanged model and database is a no-op.

**R7 - Validation and order.**
- The referenced columns must be the referenced table's primary key or a unique index (MySQL requires an
  index; ours: `characters` gains `UNIQUE (id, account_id)` for the composite). When the referenced model is
  available (e.g. passed alongside the binding), check the table/columns exist and the column types match
  (BIGINT to BIGINT, same signedness); otherwise leave it to the server.
- We ensure in dependency order - world, then player, then gamedata - and drop in reverse. If the referenced
  table does not exist yet, the error names the schema alias, physical name and table ("ensure 'world' first"),
  not a bare ER 1824/1215.
- A destructive diff that would drop or rewrite a table another schema references (ER 3730) reports which
  foreign key in which schema blocks it.

**R8 - Dialects.** Only MySQL must support it. For SQLite and MariaDB, `validate()` must refuse a
cross-schema key with a clear message (SQLite cannot enforce a key across attached databases). Helbreath
declares these keys only after it has moved to MySQL.

**R9 - Tests and delivery.** Integration tests on MySQL 8.0+:
- two schemas, a single-column and a composite cross key, NO ACTION and CASCADE, create then re-ensure (no-op);
- the same model bound to two different physical names: equal fingerprint, no diff;
- the reader round trip reports schema + alias; a hand-added unmodelled cross key is proposed for drop;
- CASCADE deletes across schemas and NO ACTION refuses (a behaviour check, not just DDL);
- the missing-referenced-table and blocked-drop messages of R7.

Then a tagged rc with a changelog entry and a short API example. Helbreath vendors it (plan P2).

## The other gaps (not blocking; workaround in brackets)

**R10 - Atomic data-only migrations on MySQL (plan G2, high).** `migrate()` runs each statement in
autocommit and records progress per statement (`migrate.cpp`), so a seed that fails at statement 150 of 260
leaves the world schema half-written. Ask: a migration containing only DML runs inside one transaction, with
its progress row committed in the same transaction (auto-detected, or an opt-in header). [Our seeds are
written idempotent, so a resumed run converges.]

**R11 - Connection options (plan G4, medium).** `MySqlOptions` needs: client flags (at least
`CLIENT_FOUND_ROWS`, so an UPDATE reports matched rows, not changed rows), connect/read/write timeouts, SSL
mode, session init statements (e.g. `SET SESSION lock_wait_timeout = ...`), and reconnect or a documented
ping-then-reconnect. [Our facade pings after idle, reconnects, and sets the session timeout itself.]

**R12 - Validation of MySQL-only CHECK rules (plan G3, low).** `validate()` for `Dialect::mysql` should refuse
a CHECK naming an AUTO_INCREMENT column (ER 3818) and a CHECK naming a column whose foreign key has a
referential action (ER 3823), instead of failing at CREATE TABLE. [Fixed in our models.]

**R13 - A public statement splitter (plan G5, low).** `split_script(text, Dialect)` from the existing
tokenizer (`src/sql/tokens.cpp`): quotes, backticks, `--` / `#` / `/* */` comments, backslash escapes.
[We keep a small splitter of our own.]

**R14 - Schema creation with a default collation (plan G6, low).** A way to create the schema if absent and
state its default collation (ours: `utf8mb4_0900_bin`), or a model-level schema default collation. [Our facade
runs `CREATE DATABASE IF NOT EXISTS ... COLLATE utf8mb4_0900_bin` before `ensure_schema`.]

## Added 2026-09-29, after the first contract draft (P1)

**R15 - Adding a NOT NULL column to an existing table (medium).** For a NOT NULL column with no default added
to an existing table, the differ emits `ALTER TABLE ... ADD COLUMN ... NOT NULL` (measured on rc.5 SQLite:
"Cannot add a NOT NULL column with default value NULL", refused whether or not the table has rows). It
surfaces mid-`ensure_schema` at execute time, not at diff time. Ask: report it at diff time as "needs a
DEFAULT or a backfill", or take the table-rebuild path where that works (an empty table). [We add such
columns offline, nullable, fill them, then let the rebuild tighten them.]

**R16 - Reshaping a table whose rows must survive (medium, needed before MySQL).** Replacing a column by a
new one computed from existing rows (our case: `map_name` TEXT -> `map_id` INTEGER NOT NULL, filled by a join
to another table) has no supported path: the schema pass either refuses it as destructive or fails on R15,
and our data migrations run after the schema pass. On SQLite we carry the rows offline with a script before
boot; on MySQL there is no offline file to carry. Ask: a documented expand-backfill-contract step inside
`ensure_schema` - add the new column nullable, run a model-declared backfill statement, then apply NOT NULL /
the key and drop the old column - atomic where the engine allows, refused by name if the backfill leaves a
NULL. If the intended answer is instead "run a pre-schema data migration", say so and we will change our
open order to match.

## Added 2026-09-29, from the workaround audit

The user's rule the same day: no workarounds of Schemata gaps in Helbreath ("I don't want us to accept
half-worked solutions"). R10-R16 are therefore no longer "workaround meanwhile": the dependent Helbreath work
waits for them. The audit (33 findings) also found we re-implement things Schemata already ships
(`read_column`, `bind_params`, rc.7's FK naming); those are removed on our side, no ask needed.

**R17 - Migration errors carry their migration (low).** The edited-migration, out-of-order, case-twin and partial
refusals (`migrate.cpp:388-520`) are plain `schema_error` text naming the id. A caller that wants to say which FILE
(or wait, or retry) must parse the text or re-run the comparison itself (F2, `database.cpp:988-1004`). Ask: a
`schema_error` subclass for migration-history refusals with `id()`, `kind()` (changed / out_of_order / case_twin /
partial) and, for changed, `recorded_checksum()` and `current_checksum()`; and an optional `Migration::origin`
string quoted in every message about that migration. Acceptance: a test edits an applied migration and asserts the
type and fields without reading the message; a migration with `origin = "<path>"` names it in the text.

**R18 - A cheap "already applied" check for large migrations (medium).** Measured: 354 ms Debug / 45 ms Release
per boot to split and hash a 2 MB seed just to learn nothing is pending (`models.h`); 2 ms once we cache the file's
bytes ourselves (`worldserver.log`, F1). Ask: `Migration` accepts an optional caller-supplied `content_hash` and an
optional `load_statements` callback in place of `statements`. `migrate()` / `pending_migrations()` compare the
supplied hash to the recorded checksum and never call the callback for a migration that is recorded and unchanged;
a pending one loads once. Without the new fields behaviour is exactly today's. Acceptance: a recorded 2 MB migration
costs one ledger read and zero callback calls; a changed hash is refused like a changed statement, with R17's error;
a resumed partial migration still resumes; the same test on SQLite and MySQL.

**R19 - Target a named schema (medium, required: the move's goal is one connection over the three schemas).** Measured: every reader,
`migrate` and lock query is `DATABASE()`-scoped (F8), so a process holding one connection over three schemas must
`USE` before each management call and any later ledger read is silently the current schema's. Ask:
`DiffOptions::schema`, `MigrateOptions::schema`, and an optional trailing `schema` on `verify_schema`,
`recorded_fingerprint`, `applied_migrations`, `pending_migrations` - a physical name, or an alias from
`schema_bindings` - none of which changes the session's default schema. Acceptance: with the connection's default
schema X, `ensure_schema(..., schema="Y")` builds Y, records `__schemata_meta` in Y, leaves `SELECT DATABASE()`
unchanged; two schemas' ledgers read back independently; an unknown schema is an error naming it.

**R20 - Migration annotation in the ledger (low/medium).** Measured: the history table holds only
`id, applied_at, checksum, steps, complete`; `Migration::description` is not recorded (F9). Our release string and
applying Build ID (which the legacy runner recorded per applied file) have nowhere to go. Ask: `Migration::note`
(short text, stored when the migration is first recorded) and `MigrateOptions::applied_by` (stored on the row),
both returned in `AppliedMigration`. Acceptance: round trip on all three engines; an older ledger without the
columns is upgraded in place like the VARBINARY key was (`migrate.h` `max_migration_id_length`).

**R21 - A stated, tested contract for a list that omits recorded migrations (doc + test, low).** We hand `migrate()`
only the newest `-- baseline` file onward (`database.cpp:459-556`); the live world.db has 0001-0003 recorded and is
given 0003 alone. It works because `migrate.cpp:470-476` checks only the migrations supplied and the out-of-order
rule compares against the recorded highest - neither is written in `migrate.h`. Ask: document both, and add tests:
recorded {0001, 0002} + supplied {0003} applies 0003; fresh + {0003} applies it; recorded 0003 + supplied an edited
0003 is refused; a supplied id below the recorded highest is refused unless `allow_out_of_order`. Acceptance: those
four tests on SQLite and MySQL, and the guarantee stated in `migrate.h`.

**Addendum to R16 (the answer the requirement asked for).** Upstream already prescribes `migrate()` then
`ensure_schema()` (`migrate.h` header, `DESIGN.md` D4). Ours must be schema first for seeds. So the question is how
a pre-schema migration runs on a fresh database, where its tables do not exist. Ask, either: (1) `Migration::phase`
= `before_schema | after_schema`, with a `before_schema` migration recorded as applied-with-zero-steps on an empty
database; or (2) the expand-backfill-contract step inside `ensure_schema` as R16 first stated. Acceptance: the P1
reshape (`map` TEXT to `map_id` INTEGER NOT NULL through a join to `maps`) applies to an old-shape file with no
offline script, and a fresh database builds the new shape with the migration recorded but inert.

**Addendum to R14.** The login server's cold-start wait (plan sect. 5.2) must ask whether a schema exists and is
ensured. Ask for `schema_exists(conn, name)` beside the creation call; `recorded_fingerprint()` +
`Model::fingerprint()` already cover the rest.

**R22 - A cheap "does this table exist" (low).** Measured 2026-09-29 (Debug, populated files): the only rc.5 way to
ask is `read_schema(conn).find(name)`, a full introspection - 15 ms player, 9 ms gamedata, 67 ms world, ~92 ms per
boot - which undoes the fingerprint fast path's point of not reading the live schema on an ordinary boot. We keep a
one-query `sqlite_master` probe until this ships. Ask: `table_exists(connection, name)` (and the schema-qualified
form under R19) answered from the engine catalog in one query. Acceptance: one catalog query on SQLite and MySQL; a
view or a table in another schema is not reported as the table.

## Added 2026-09-29, from P3 (MySQL-ready models on rc.7)

**R23 - `validate(Dialect::mysql)` misses a CHECK on an AUTO_INCREMENT column (medium).** Measured on rc.7 by
putting `aspects.id .rowid().check("id > 0")` and `world_clock_state.id .rowid().check("id = 1")` back into our
models: `Model::validate(Dialect::mysql)` reported only an unrelated unbounded-text index and passed both columns,
yet MySQL 8.4 refuses that CREATE TABLE with ER 3818 ("Check constraint ... refers to an auto-increment column").
So an empty `validate()` does not mean "creates on MySQL". Ask: `validate()` refuses, for the MySQL family, a CHECK
(column or table) naming a column that is the rowid / AUTO_INCREMENT key, and - while there - a CHECK naming a
column whose foreign key has a referential action (ER 3823). Acceptance: both cases refused by `validate(mysql)`
with the column and constraint named; the same model accepted by `validate(sqlite)`; a live CREATE on 8.4 confirms
each refused shape really fails and each accepted one really creates.

**R24 - Retiring a CHECK the model no longer declares (medium).** Measured on backup-API copies of our world.db:
removing `check("id > 0")` from `aspects.id` and `check("id >= 1")` from `item_effects.id` applied 0 statements and
left the content hash unchanged - rc.7's differ (`schema/differ.h`, `diff_schema`) reads a live CHECK the model does
not declare as the application's own and keeps it. So the live file and a fresh build of the same model now differ
(the live file keeps both CHECKs), and a later rebuild of either table would be classed destructive for "losing"
them. There is no model-side way to say a CHECK is gone. Ask: a way to bring a live table to the model's CHECK set -
either the model's CHECKs are authoritative for tables the model owns (an undeclared CHECK is drift to remove, as an
undeclared index is), or an explicit `retired_check(name)` on the entity - applied without a destructive
classification on SQLite (its table rebuild keeps every row) and as `ALTER TABLE ... DROP CHECK` on MySQL.
Acceptance: an existing SQLite table with an undeclared CHECK ends with exactly the model's CHECKs and every row kept;
`verify_schema` reports the undeclared CHECK before it is applied; the MySQL path drops it in place.

## Added 2026-09-29, from P4 (rc.10)

**R25 - `Model::default_collation` is dropped from every table of a model that has a cross-schema key (high for
correctness, not blocking P4).** Measured on MySQL 8.4.8 with rc.10, one model (`default_collation("bin")` ->
`utf8mb4_0900_bin`, one table) ensured three ways:
(A) no bindings -> `CREATE TABLE ... ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_bin`,
`TABLE_COLLATION` `utf8mb4_0900_bin`; (B) `schema_bindings` given, no cross key -> the same, bin;
(C) the table carries a `ForeignKey` with `referenced_schema` set, bindings given -> `... DEFAULT CHARSET=utf8mb4`
with NO `COLLATE=`, `TABLE_COLLATION` `utf8mb4_0900_ai_ci`. In our models it hits EVERY table of player (7) and
gamedata (7) - including tables with no cross key of their own (`accounts`, `world_clock_state`) - while world (no
cross keys) is correctly bin. `verify_schema` reports no drift, since a table default is not compared.
Ask: the model default applies to every table the model creates whatever keys it has; and `verify_schema` reports a
table whose default collation differs from the model's. Also say whether Schemata's own `__schemata_meta` /
`__schemata_migrations` are meant to stay at the server default (they are `ai_ci` in every schema today).
Acceptance: case (C) creates `COLLATE=utf8mb4_0900_bin`; a table created without it is reported by `verify_schema`.
Our side once it ships: player and gamedata are disposable, so they are dropped and rebuilt, no carry.

## Added 2026-09-29, from the db-off-tick work (plans/db_off_tick.md, P1)

**R26 - re-running a prepared statement on MySQL costs a `COM_STMT_RESET` round trip (medium, performance; not
blocking).** `Statement::reset()` calls `mysql_stmt_reset`, which waits for a reply, and `step()` without `reset()`
does not re-execute (it returns false). So a reused statement is Execute + Reset = 2 round trips, the same count as
a fresh one (Prepare + Execute + a no-reply Close); reuse saves only the server-side prepare. Measured (rc.10,
Release, MySQL 8.4.8 on 127.0.0.1, 1,000 ops, two rounds, performance_schema per-thread counters, redo only):
insert in one transaction 0.179/0.195 -> 0.167/0.159 ms per op; select by key 0.205/0.202 -> 0.175/0.144 ms;
autocommit update unchanged (the fsync dominates). Found by reading the driver source; not stated in the headers.
Ask: re-run a prepared statement without `COM_STMT_RESET` when nothing needs it - e.g. `reset()` skips the server
call when no long data was sent and no result is pending (libmysqlclient re-executes a stored-result statement
without a server reset), or a client-only rebind/re-execute.
Acceptance: one Execute per re-run in the performance_schema counters, with no `Reset stmt`.
Our side once it ships: nothing - the facade's statement cache (P1) uses `reset()` and picks it up.
**R27 - a prepared-statement cache in Schemata (medium, performance; the db-off-tick work waits on it rather
than building its own).** Every call prepares, executes and closes a statement (3 wire commands; the dev world
thread ran 31,652 prepares for 31,648 executes). A cache belongs in the library, not in each application: only
Schemata knows when statements die (a reconnect; a `ConnectionPool` return's session reset), and
`max_prepared_stmt_count` is a server-wide limit across every connection a process opens.
Ask: an opt-in per-connection cache keyed by SQL text - bounded by count (least recently used evicted) and by
idle time (a statement unused for N seconds is closed) - emptied on reconnect and on a session reset, and
pool-aware (a `PoolOptions` switch to keep prepared statements across a return, skipping the reset's statement
drop, so pooling and reuse stop being mutually exclusive). With R26, a cached re-run is one round trip.
Acceptance: repeated calls with the same SQL show one Prepare in the performance_schema counters, then only
Executes (plus Reset stmt until R26); entries beyond the bound or idle past N seconds are closed on the server;
a reopened connection re-prepares instead of failing.
Our side once it ships: the facade turns it on; nothing else.
**R28 - multi-row INSERT and upsert statement generation (medium, performance; the db-off-tick work waits on it
rather than building its own).** Schemata's DML (`sql/dml.h` `insert_statement` / `update_statement`) is
entity-typed and single-row; there is no multi-row `VALUES`, no upsert (`INSERT ... AS new ON DUPLICATE KEY
UPDATE` on MySQL, `ON CONFLICT ... DO UPDATE` on SQLite), and no column-list form. Measured (redo only, one
transaction): 1,000 single-row inserts 0.10 ms/row against 25 ms for all 1,000 as multi-row statements; a
4,710-row world-save shape 1,627 ms single-row against 89 ms multi-row upsert.
Ask: (1) multi-row insert and (2) upsert, single-row and multi-row, generated per dialect - for entities and for a
column list plus rows - with the statement split so it stays under 65,535 placeholders and `max_allowed_packet`;
upsert naming the key columns and the columns to update.
Acceptance: N rows go in ceil(N / chunk) statements, each within both limits; an upsert of an existing key updates
the named columns and leaves the others; both dialects produce equivalent results.
Our side once it ships: the facade exposes `insert_many` / `upsert_many` / `upsert` over it (C3/C4 of
`plans/db_off_tick.md`); until then the writer batches single-row statements inside one transaction.

Status 2026-09-29: rc.11 (`fed066f9`) ships R25-R28. R25/R26/R27 are adopted (the facade prepares through
`prepare_cached`, 256 statements, 300 s idle). R28 is shipped but unusable by us until R29. Report:
`schemata_reports/2026-09-29-rc11.md`.

Status 2026-09-30: Schemata released rc.13 (`dd56111`; rc.12 `18797b3` is its upgrade baseline). Its notice lists
R32 (row filters + the COUNT/MAX/ORDER/LIMIT addendum), R33, R34, R38, R39, R40, R41 and R42 as delivered; R44 is
`SCH-0002`, targeted for rc.14 (it moves every fingerprint once). rc.12 (per Schemata, 2026-09-30) shipped R29
(`BulkOptions::schema`), R30 (columns follow `default_collation`; one full read after upgrading), R31, R35 (row
probes classify a new CHECK/FK/collation move), R36 (FK rename in place), R37 and R43 (one read per catalog view, plus
`list_tables`). **Open: only R44.** Not yet vendored: we still run rc.11 (HB-0183; rc.11 -> rc.13 directly is a
tested upgrade path; read both CHANGELOG "Upgrading from" sections). Upgrade notes that bite us: rebuild against the new headers (new
driver virtuals); R39 hashes must match our loader's (`FileHash::fnv1a64` or a `hash_function`) or every recorded
data migration is refused as edited. *(Superseded by the rc.14 status below.)*

**Status 2026-09-30 (later): rc.14 (`dd9de4c`) is vendored (HB-0183), straight from rc.11; nothing is open.** rc.14 adds
R44 (Schemata `SCH-0002`) and SCH-0006 (SQLite only). The only code change it forced on us: `Model::fingerprint()` takes a
`Dialect` (`src/schema/ensure.cpp`, four calls, `native.dialect()`). The recorded fingerprints move once, from rc.12's R30
tag "D3" (we set `default_collation`), NOT from R44 (we map aliases for MySQL only and mark nothing `strict`): world
`a78f6c7cac4c4756` -> `b93b76a5b08f127b`, player `0d1e87134921bacb` -> `9cd227efa55085e6`, gamedata `4118225ac8e985d9` ->
`c0849ae052013874`. Rehearsed on copies of all three dev schemas: the first boot reads each schema once and applies 0
statements; the second takes the fast path; rows and shape unchanged. What we vendor, and what our code uses of it:

| req | delivered | in our code |
| --- | --- | --- |
| R29 bulk writes into a named schema | rc.12 | **not yet** - facade HB-0222, server callers HB-0223 (R28 waited on it) |
| R30 columns follow `default_collation` | rc.12 | automatic (the one-time re-fingerprint above; our columns already match) |
| R31 privilege errors on a statement are `query_error` | rc.12 | automatic (the facade no longer reads a 1044 as a lost connection) |
| R32 reads by name + COUNT/MAX/ORDER/LIMIT | rc.13 | **not yet** - HB-0220 |
| R33 `string_view` cells, streaming rows | rc.13 | **not yet** - HB-0221 |
| R34 writes by name | rc.13 | **not yet** - HB-0219 |
| R35 new CHECK / FK classed by the rows | rc.12 | automatic |
| R36 FK rename in place | rc.12 | automatic; Schemata-named keys (audit A1) **not yet** - HB-0229 |
| R37 CHECK string literals read back | rc.12 | automatic; the waiting `status_effects.display_id` CHECK **not yet** - HB-0230 |
| R38 backup inside the ensure lock | rc.13 | **not yet** - `copy_before_destructive` remains, HB-0225 |
| R39 migrations from a directory | rc.13 | **not yet** - HB-0218 (needs `FileHash::fnv1a64`) |
| R40 `deadlock` type, `retryable()` | rc.13 | **not yet** - still `native_code() == 1213`, HB-0224 |
| R41 `ValidateOptions` | rc.13 | **not yet** - `table_builder` checks remain, HB-0226 |
| R42 `retire_table` | rc.13 | **not yet** - SQLite-era `schema_migrations`, HB-0227 |
| R43 one read per catalog view, `list_tables` | rc.12 | `read_schema` automatic; `count_tables` via `list_tables` **not yet** - HB-0228 |
| R44 fingerprint per dialect | rc.14 | adopted (the `Dialect` argument) |

**R29 - bulk writes must be able to target a schema (high; blocks our use of R28).** rc.11's `insert_rows` /
`upsert_rows` / `insert_many` / `upsert_many` write only into the session's default schema: `bulk.cpp:589` quotes
the table as one identifier. Our facade keeps every session on `information_schema` and qualifies each table.
Measured (MySQL 8.4.8, session default `information_schema`): all six forms fail - inserts with
`connection_error ... Access denied ... to database 'information_schema' (mysql 1044)`, upserts with
`query_error ... SHOW INDEX FROM ...: Unknown table 'SPAWNED_CREATURES' in information_schema (mysql 1109)`. The
only way through is `USE`, which empties the statement cache (3 -> 0).
Ask: a schema target (physical name or binding alias) on the four calls or in `BulkOptions`, with the semantics
R19 gave the schema calls.
Acceptance: an upsert of 4,700 rows into `other_schema.t` from a session defaulted elsewhere succeeds, the
statement cache keeps its entries, and the default schema is unchanged afterwards.
Our side once it ships: the writer's replay rule becomes `upsert_rows` with empty `update_columns`, consecutive
same-table ops become one call, and the boot population and world save become one upsert each (measured on rc.11
with a test-only default schema: 4,700 rows 824 ms row-by-row -> 108 ms `upsert_rows`, Release).

**R30 - a healed table default leaves its columns on the old collation, and nothing reports it (medium).** After
rc.11's `alter_table_collation`, 13 text columns (e.g. `accounts.email`, `password_hash`, `password_salt`,
`schema_migrations.*`) stayed `utf8mb4_0900_ai_ci`, where a fresh build of the same model gives
`utf8mb4_0900_bin`. The healed and the fresh schemas record the same fingerprint and `verify_schema` reports no
drift, so nothing reads them again. We rebuilt hb_player/hb_gamedata instead (disposable data).
Ask: `verify_schema` reports a column whose effective collation differs from what the model gives it (declared,
or inherited from the table default), and `ensure_schema` can bring it in line (an explicit, reported op).
Acceptance: an rc.10-built schema healed by ensure ends with the same column collations as a fresh build.

**R31 - privilege errors on a statement are raised as `connection_error` (medium).** `mysql_driver.cpp:98-110`
maps 1044/1045/1049 to `connection_error` whatever raised them. A 1044 on a `prepare` therefore reads as a lost
connection: our facade reconnects and the persistence worker would retry for ever.
Ask: raise these as `connection_error` only on connect/authentication; on a statement, raise a query error that
keeps the native code.
Acceptance: a `prepare` refused with 1044 raises a non-connection error carrying 1044, and the connection stays
usable.

**R32 - reads by table and column name for a model without C++ entities (low).** The query builder resolves
columns only through member pointers (`model.h:24-53`, `expr.h:88-90`), so our facade writes its own SELECT
text (`database.cpp:294-374`) with equality-only filters.
Ask: the read counterpart of `insert_rows` - named columns, `=`, `<>`, `<`, `<=`, `>`, `>=`, IN, IS NULL,
AND/OR, a `starts_with(column, prefix)` that escapes `%`/`_`, chosen columns, a schema target.
Measured: a prefix read of localization is a PRIMARY range scan of 128 rows vs 448 (0.22 vs 0.37-0.43 ms).

**R33 - string_view text access and a streaming typed read without entities (low).** `get_string` always copies;
reading a row of a model without entities builds a `Value` per cell. Measured: the spells cache slice, 6,631
cells / 271 rows, 50-110 ms client time in Debug.
Ask: a `std::string_view` text accessor valid until the next `step()`, and a per-row callback read with column
positions resolved once per statement.
Our side meanwhile (user ruling 2026-09-29, composition): a column-indexed row type built on
`driver::Statement`.
Addendum (2026-09-29, measured while building that row type): `schemata::Value` exposes its contents only as
`const Storage&` (`core/value.h:53`, rc.11), so every text/blob cell is copied twice - by `get_string` inside
`read_column`, then into the caller's own type. Copying cells out of `Value` is ~5 of 7.4 ms of the spells read
in Debug (~0.4 ms Release); the share due to the second copy is unmeasured. Ask: a way to take a `Value`'s
contents without copying (a move-out accessor or `take() &&`).

Filed 2026-09-29 from the MySQL P5 facade audit (sql, read-only, tree 81ec50b, Schemata rc.11). Report:
`schemata_reports/2026-09-29-p5-audit.md`.

**R34 - UPDATE, DELETE and a key-returning single-row INSERT by table and column name, with a schema target (medium).**
The write half of R32. Measured (read): our facade builds its own `INSERT`, `UPDATE ... SET ... WHERE` and `DELETE ...
WHERE` text for every row write of the three schemas (`database.cpp:204-292`), because rc.11's `sql/dml.h` is
entity-typed and key-addressed, and `insert_rows` (`query/bulk.h`) writes only into the session's default schema (R29)
and never reads a generated key back ("Generated keys are not read back"), where our callers need the new
`characters.id` / `player_items.guid`.
Ask: `update_rows(connection, table, set, where, options)` returning rows MATCHED (as `found_rows` gives it) and
`delete_rows(connection, table, where, options)` returning rows deleted, with `set` as column -> `Value` and `where`
as R32's predicate; and `insert_row(connection, table, columns, values, options)` returning the generated key when the
table has one (`std::optional<std::int64_t>`). `options` carries R29's schema target (physical name or binding alias).
Every name through `quote_identifier`, every value bound.
Acceptance: from a session defaulted to `information_schema`, `update_rows` on `other.t` with a two-column equality
reports 1 matched for a row already holding the values; `delete_rows` removes exactly the matching rows (a cascaded
child row is not counted, and that is documented); `insert_row` into an AUTO_INCREMENT table returns the new id and into
a table without one returns nothing; the statement cache keeps its entries; both dialects.
Our side once it ships: `database::insert/update/remove` become one call each; `join_names` / `qualified` go.

**R32 addendum - the read by name also needs COUNT, MAX, ORDER BY and LIMIT (low).** Our facade reads
`SELECT COUNT(*)` (`database.cpp:429-457`), `SELECT MAX(col)` (`:459-488`, the boot numbering of db_off_tick C6), and
every select `ORDER BY` the model table's primary key with an optional `LIMIT` (`:312-327`; MySQL guarantees no order
without one). Ask: `count_rows(connection, table, where, options)`, `max_of(connection, table, column, where,
options)` (NULL on no row), and in the R32 read an order (default: the model's key, when a `Model` holding the table is
passed) and a limit.

**R35 - adding a CHECK (or a key) that every existing row satisfies is not destructive (high for any non-DEV world).**
Measured on a copy of our world schema (10 `npc_offerings` rows, all satisfying the rule): removing one declared CHECK,
clearing the fingerprint (as any model change does) and booting ordinarily: exit 1,
`refusing to apply 1 destructive operation(s) ... - add CHECK (talk_node_id IS NULL OR kind = 1) to 'npc_offerings'`.
`differ.cpp:1200-1206` **(source)** classes a new CHECK destructive unless the table already enforces it ("Rows
already there may break a new rule"). The consequence for us: a new CHECK on a populated table can only be applied
under the DEV-only `allow_destructive` opt-in, so a TEST or PROD world could never take one. The same holds for
`add_foreign_key` (`:1729`, "can fail on existing orphan rows").
Ask: before classifying, ask the table the way `needs_empty_table` already does: `SELECT 1 FROM t WHERE (<expr>) IS
FALSE LIMIT 1` for a CHECK (a CHECK passes on UNKNOWN), an anti-join for a key. No offending row -> additive; offending
rows -> destructive, and the refusal names the count or the first key. The window is safe: MySQL's `ALTER ... ADD`
re-validates, so a row that arrives between the question and the ALTER makes the ALTER fail with the table unchanged.
Acceptance: on MySQL 8.4 a CHECK every row satisfies is applied by a default `ensure_schema`; one row violating it
refuses, naming the row count; the same for a foreign key with and without an orphan.
Our side once it ships: P5's CHECKs need no opt-in boot; nothing to remove.

**R36 - a foreign key that differs from the live one only by name is a rename (low).** Measured on a copy of our player
schema: renaming one composite key to Schemata's own generated name and booting: exit 1, 3 destructive operations -
drop the live key "(not in the model)", drop its InnoDB-made index "(not in the model)", add the model's key. On MySQL
the differ finds a live key by name only (`differ.cpp:1652-1673` **(source)**), although it compares shape everywhere
else (`foreign_key_matches`). It blocks us adopting Schemata's own FK names (W3) on a live schema.
Ask: when no live key has the model's name but one has its exact shape (columns, schema, table, referenced columns,
actions), emit one `ALTER TABLE t DROP FOREIGN KEY old, ADD CONSTRAINT new ...` classified additive (every row
already satisfies the identical rule), and carry the constraint-backed index with it. As the differ already does for a
CHECK "already enforced".
Acceptance: a renamed key is one additive operation; `verify_schema` reports it as a rename; a second ensure is a no-op.

**R37 - a CHECK holding a string literal never reads back as itself on MySQL (high for us; blocks a planned CHECK).**
Measured on MySQL 8.4.8: `ALTER TABLE status_effects ADD CONSTRAINT CK_status_effects_display_id CHECK (display_id IS
NULL OR display_id <> '')` is stored with `CHECK_CLAUSE` = `((\`display_id\` is null) or (\`display_id\` <>
_utf8mb4\'\'))` - the quotes BACKSLASH-escaped (hex `...5F757466386D62345C275C272929`). **(source)** The reader takes
`CHECK_CLAUSE` raw (`reader.cpp:1911-1953`) and `detail::tokenize` (`tokens.cpp`) has no backslash escape: `\` becomes
a symbol, `'\'` a one-character string, so `without_introducers` (`check_expr.cpp:60`) keeps `_utf8mb4` (not followed
by a string) and the normalised rule differs from the model's. So the declared CHECK reads as missing on every schema
read: `verify_schema` reports it for ever, and `ensure_schema` re-proposes the add, which fails - measured, a second
`ADD CONSTRAINT` of the same name is `ERROR 3822 ... Duplicate check constraint name 'CK_status_effects_display_id'` -
on MySQL after the diff's earlier statements have committed. No test covers it: every MySQL CHECK round trip in
`tests/mysql_family_tests.h` uses numbers; `test_check_expr.cpp:86` uses `_utf8mb4'live'` without the backslashes the
server really returns. (The ENUM reader already handles the same escaping, `reader.cpp:144-205`.)
Ask: undo MySQL's backslash escapes in `CHECK_CLAUSE` before tokenizing (or tokenize the MySQL family with backslash
escapes), then drop introducers.
Acceptance: on MySQL 8.4, `x <> ''`, `x IN ('a', 'b')`, `x <> 'it''s'` and `x <> 'a\\b'` each ensure, then verify with
no drift and re-ensure with 0 statements.
Our side meanwhile: the `status_effects.display_id` CHECK (plan sect. 2.7) waits; spelling it without a literal to get
past this would be a workaround.

**R38 - a copy of the schema before a destructive change, inside `ensure_schema`'s lock (medium).** Our DEV opt-in
copies a schema before it lets `allow_destructive` through (`ensure.cpp:208-238`): hand-written `CREATE TABLE ...
LIKE` + `INSERT ... SELECT *` per base table, into `<schema>__pd_<UTC stamp>`. Measured: 4.76 s for our world schema
(30 tables, 50,794 rows in the largest). It is ours only because Schemata has no such step, and ours has three faults
Schemata alone can fix: it runs after a separate `verify_schema` and before `ensure_schema` takes its `GET_LOCK`, so the
diff that was copied for and the diff applied can differ; the tables are copied one statement each, not from one
consistent snapshot; and the copy has no foreign keys (`LIKE` drops them), which is fine for a backup but undocumented.
Ask: `DiffOptions::backup_before_destructive` (a name, or a suffix Schemata stamps) - when the diff about to be applied
holds a destructive operation, copy every base table with its rows into that schema under the same lock, from one
consistent read (`START TRANSACTION WITH CONSISTENT SNAPSHOT`), and return its name in `EnsureResult`; plus the copy on
its own, `copy_schema(connection, from, to)`. A name past 64 characters is refused before anything runs.
Acceptance: an ensure with a destructive diff and the option leaves a copy whose row counts equal the source's at the
moment of the copy, taken under the lock; without a destructive operation nothing is copied.
Our side once it ships: `copy_before_destructive` and the 43-character verify-name budget (`connection.cpp:64-66`) go.

**R39 - data migrations loaded from a directory of `.sql` files (medium).** Measured (read): about 240 of the 321 lines in
`data_migrations.cpp` do what any Schemata user with `.sql` migrations writes again: list `NNNN_<name>.sql`, refuse two
files sharing a prefix, parse a leading comment block (`-- phase: before_schema`, a note line, `-- baseline`), hand over
only the newest baseline onward (the rule `migrate.h` documents - "a project may squash its history into a baseline"
- but does not implement), hash the file's bytes as `content_hash`, and in `load_statements` re-read the file, refuse it
if its bytes changed since they were hashed, and `split_script` it.
Ask: `migrations_from_directory(path, Dialect, DirectoryOptions)` returning `std::vector<Migration>`: file stem = id;
a documented header block, with `-- phase:`, `-- baseline` and a caller-named note directive (ours is `-- release:`);
an unknown `-- phase:` value refused naming the file; `origin` = the path; lazy load with the changed-on-disk refusal.
The content hash must stay compatible with histories recorded under a caller's own hash (ours: FNV-1a 64 of the bytes,
standard offset basis, 16 hex): a selectable hash function, or a move-over like the statements -> `content_hash` one.
Acceptance: pointed at our `stage/server/db/world/data`, the loader yields the same ids, phases, notes and hashes
`collect_data_migrations` does today, and a world schema that recorded `0004_seed_world_content` boots with no change.
Our side once it ships: `collect_data_migrations` becomes one call; the header constants in `data_migrations.h` go.

**R40 - a deadlock gets a type of its own (low).** Our retry policy has to know the engine's number: `connection.cpp:83-85,
109-113` treats `database_error::native_code() == 1213` as retryable, because `core/error.h` keeps a deadlock a plain
`query_error` ("It always takes the transaction with it") while a lock-wait timeout is `lock_timeout`.
Ask: `class deadlock : public query_error` raised for MySQL/MariaDB 1213 (and SQLite's nearest, if any), or a
`database_error::retryable()` that says "unchanged, this may succeed" for both.
Acceptance: a forced InnoDB deadlock raises the type, native code 1213, and `transaction_loss()` = `rolled_back`.

**R41 - opt-in validation: a nullable unique column, and a foreign key no declared index leads (low).** Our model
builder refuses both itself (`models.h:406-495`), because `Model::validate` refuses a missing or nullable primary key
but not a nullable UNIQUE column (legal SQL: any number of NULLs pass it) nor a key whose leading column leads no index
the model declares (InnoDB then makes one silently, named after the key, which the model never mentions).
Ask: `ValidateOptions { bool unique_columns_not_null; bool foreign_keys_indexed; }` (both off by default), each problem
naming table, column and key.
Acceptance: each rule on refuses its case on every dialect and passes the same model without it.
Our side once it ships: the two checks in `table_builder::take()` go.

**R42 - retiring a table the model no longer declares (low).** `DiffOptions::drop_extra_tables` is all or nothing (
`differ.h:176-188`, off by default because "a database routinely holds tables that are none of Schemata's business"),
and there is no per-table retirement like `retire_check`. We want to retire one table from all three schemas (the
SQLite-era `schema_migrations`, finding D1); on `hb_world`, whose rows must survive, that leaves only a hand `DROP`.
Ask: `Model::retire_table(name)` - dropped when present, classified destructive as a drop is, reported by
`verify_schema` while present; hashed like a retired CHECK.
Acceptance: a retired table is dropped by an opted-in ensure and nothing else is proposed; a model that never had it
is unaffected.

**R43 - `read_schema` on MySQL spends ~100 ms where raw MySQL needs ~13 ms, and there is no cheap table list
(medium, performance).** **(source)** `read_mysql` (`src/schema/reader.cpp:2044-2073`, rc.11) lists the tables,
then for EVERY table runs its own `information_schema` query for columns (`:1657`), indexes (`STATISTICS`,
`:1811`), foreign keys (`KEY_COLUMN_USAGE` + `REFERENTIAL_CONSTRAINTS`, `:1860`) and CHECKs (`CHECK_CONSTRAINTS`
JOINed to `TABLE_CONSTRAINTS`, `:1917-1944`), each prepared uncached, plus one inbound-key query: 114 statements
for our 28-table world schema. Measured through Schemata: `read_schema(hb_world copy)` 117-128 ms Debug / 90-99 ms
Release.
**Raw MySQL, the same reads (MySQL 8.4.8, one session, server time per block, 3-5 runs, `hb_world`, 28 tables, 114
CHECKs):**

| read | per table (Schemata's shape, 28 x) | once for the schema |
| --- | --- | --- |
| tables list | - | 0.8-1.0 ms |
| columns | 18.6-20.1 ms | 4.0-4.7 ms |
| indexes (`STATISTICS`) | 14.1-15.9 ms | 1.3-1.4 ms |
| foreign keys (`KEY_COLUMN_USAGE` JOIN `REFERENTIAL_CONSTRAINTS`) | 20.0-24.8 ms | 2.0-2.4 ms |
| CHECKs, `CHECK_CONSTRAINTS` JOIN `TABLE_CONSTRAINTS` | 20.9-21.9 ms | **88-121 ms** (every join form tried: plain, filtered on both sides, derived tables) |
| CHECKs, the two views read SEPARATELY and matched by name client-side | - | 0.9-1.9 + 1.3-2.0 ms |
| inbound cross-schema keys | - | 1.5-1.7 ms |

So the floor for a full snapshot is about 13 ms (one pass per view, CHECKs unjoined), against ~80 ms for the same
queries per table and ~100 ms through `read_schema`. Two findings: the per-table loop costs ~6x over one pass per
view, and MySQL's data dictionary cannot join `CHECK_CONSTRAINTS` to `TABLE_CONSTRAINTS` cheaply at schema scope -
a naive "one pass" that keeps that join is SLOWER than today (96-131 ms measured).
Ask: (1) read each view once per schema (`WHERE TABLE_SCHEMA = DATABASE()`, ordered by table) and group
client-side; (2) read CHECKs as two unjoined queries (`TABLE_CONSTRAINTS` where `CONSTRAINT_TYPE = 'CHECK'` for the
table, `CHECK_CONSTRAINTS` for the clause) matched by constraint name - never a server-side join of the two;
(3) a cheap inventory call, `list_tables(connection, schema)` (names only, one statement, ~1 ms).
Acceptance: `read_schema` on our 28-table schema issues a constant number of statements, returns a snapshot
identical to today's, and takes within ~2x of the raw floor (under ~30 ms Release); `list_tables` is one statement
and agrees with `read_schema(...).tables` on names.
Our side once it ships: `count_tables` (`src/schema/ensure.cpp`) uses `list_tables`; every live read
(`ensure_schema` past the fingerprint fast path, `verify_schema`) gets ~8x faster with no change on our side.

## Added 2026-09-30, from P6 (discard SQLite)

**R44 - `Model::fingerprint()` hashes lines the target dialect never emits (low, correctness of an identity).**
Schemata's own documentation (`model/model.h`) says the fingerprint "excludes anything that does not reach the
database", but on MySQL it includes `Table::strict` (documented as "Nothing on the MySQL family") and collation
mappings declared for other dialects (`Dialect::sqlite`). Measured on `v0.1.0-rc.11` in our P6 (2026-09-30), from
the live world fingerprint `71341c2d1ca4adf8`: removing `strict` alone gave `a78f6c7c...`, and removing the SQLite
collation mapping alone gave `ec0c49c5...`. Either removal changed all three schemas' fingerprints (world, gamedata,
player), although each emits 0 DDL on MySQL; this was proven on copies of the live schemas, 0 statements each. Cost
per affected schema on the next boot: one full live-schema read plus a `__schemata_meta` rewrite, about 0.3 s extra
on world here (0.64 s against 0.35 s to world ready). Only the documentation was read, not the source.
Ask: the fingerprint covers only what the target dialect emits, so adding or removing a line that affects only
another dialect leaves it unchanged. Acceptance: a model differing only in `strict` or in another dialect's
collation mapping fingerprints identically on MySQL, and any change that alters MySQL DDL still changes it.
Our side: nothing to change; we took the one-time re-record in P6 (new fingerprints world `a78f6c7cac4c4756`,
gamedata `4118225ac8e985d9`, player `0d1e87134921bacb`).
Filed: Schemata `SCH-0002` (2026-09-30), `C:\Users\ShadowEvil\source\entityframeworkcpp\.claude\tickets\SCH-0002.json`.
Delivered: rc.14 (`dd9de4c`), vendored 2026-09-30 (HB-0183). `Model::fingerprint(Dialect)`; our fingerprints moved once on
that upgrade for rc.12's R30, not for R44 (see the rc.14 status above).

## Added 2026-10-14, from HB-0569 (appearance_colors.blend_mode)

**R45 - a backfill step between adding a column and adding its checks (medium, blocks a wanted default).**
`ensure_schema` adds a new column, its DEFAULT and every table/column CHECK in one pass, and data migrations run only
before the pass (`before_schema`, cannot see the column) or after it (cannot run before the checks). So a column whose
default must differ from what rows already stored should take cannot be introduced. Case: `appearance_colors.blend_mode`
(0 = add/subtract, 1 = luminance recolour). The wanted default is 0, but every existing row (and the 0076 baseline's
inserts, which omit the column) is a recolour row, and `ck_appearance_colors_character_mode` (`usage NOT IN (1,2,3) OR
blend_mode = 1`) rejects any usage 1-3 row that takes 0. Measured by design (not run): with DEFAULT 0 the pass adds the
column as 0 for all 41 rows and the check fails the add; no hook exists in between. Source of `ensure_schema` was not read;
the contract is from the vendored README ("a backfill is invisible to [the differ]"; migrations are separate).
Ask: a migration phase (e.g. `-- phase: after_columns`) that runs after new columns exist and before new checks and
foreign keys are added, so a backfill UPDATE can set the rows before the constraints apply. Acceptance: a model adding
a column with DEFAULT 0 plus a CHECK that existing rows violate applies cleanly when that phase's file sets the rows first.
Our side: ships DEFAULT 1 now (HB-0569, world 0078); switch the DEFAULT to 0 in a later migration once R45 ships and the
release is out.
Status: shipped in rc.21 as SCH-0044 (`-- phase: after_columns`, run by `migrate_and_ensure`). HB-0569 took DEFAULT 0
through world baseline 0079 instead (the column already existed); adopting the phase needs R46.

**R46 - a caller step inside `migrate_and_ensure` (medium, blocks adopting after_columns). Shipped in v0.1.0-rc.22 (453e58e) as SCH-0046: `StartupOptions{migrate, schema, before_seed}` passed to `migrate_and_ensure`; not yet vendored.**
Our startup (`src/schema/ensure.cpp`) writes the environment stamp between the schema pass and the seed, and every seed
write is gated on it, so it cannot call `migrate_and_ensure()`, which offers no caller step. We keep our own phased order
and our loader refuses `-- phase: after_columns` until then. Ask: a hook (e.g. `MigrateAndEnsureOptions::before_seed`)
run once after the schema and after_columns passes and before after_schema, or a stepwise startup object. Acceptance:
ensure.cpp becomes one `migrate_and_ensure()` call with the stamp in the hook, and after_columns files run.

## Added 2026-10-15, from HB-0562 (logistics.chat_messages retention)

**R47 - a delete with a row limit (low, blocks the chat table's 7-day purge). Shipped in v0.1.0-rc.23 (3e898d7) as SCH-0048: `delete_rows(..., filter, DeleteLimit{n, order})`; adoption HB-0624.**
`hb_logistics.chat_messages` keeps delivered chat for 7 days, and the world server should delete expired rows in
batches (`sent_at < cutoff`, a few thousand rows per statement, repeated) so one purge never holds a long lock on a busy
table. `schemata::where::lt` expresses the range, but `delete_rows` / `delete_rows_sql(dialect, schema, table, filter)`
takes no limit or order and `Query::remove()` refuses `take()` (vendored 0.1.0-rc.20, `a57b643`, read by the sql agent,
not run). Ask: a limited delete, e.g. `delete_rows(..., filter, limit)` (MySQL `DELETE ... ORDER BY ... LIMIT n`), that
returns the rows removed. Acceptance: deleting 10,000 expired rows with limit 1,000 takes 10 calls and returns
1,000 each time, then 0. Our side: the server's `purge_old_chat_messages` is a single call site that logs one warning
at boot until this ships; rows accumulate past 7 days meanwhile (user accepted the trade, 2026-10-15). Our facade's
`where` is equality-only too, so adopting needs a facade range form once R47 ships.

## Added 2026-10-16, from HB-0563 (friend and ignore lists)

**R48 - a joined select or an IN-list filter (low, costs up to 100 reads per world entry). Join half shipped in v0.1.0-rc.23 (3e898d7) as SCH-0049: `join<A,B>` / `left_join<A,B>`; adoption HB-0624.**
The world preload reads a character's `hb_player.character_friends` and `character_ignores` rows, then needs each
listed character's name. Our facade (`hb::shared::db::database`: `select_rows` / `for_each_row` / `count`) takes an
equality-only `where` on one table, so `read_social_list` (`src/server/persistence_character.cpp`) does one
primary-key read per row: up to 50 + 50 extra statements per world entry on the persistence writer thread. Ask: either a
joined select (`character_friends JOIN characters ON other_character_id = characters.id`, filtered on `character_id`)
or a filter with an IN list (`characters.id IN (...)`). Acceptance: a full 50-friend list resolves its names in one
statement. Our side: the facade needs the matching form once it ships; until then the per-row reads stay (no raw SQL).
**Correction, 2026-10-16 (sql agent, HB-0605):** the vendored rc.20 already has the IN list,
`schemata::where::in(column, values)` (`external/schemata/include/schemata/query/rows.h`; read in the header, not yet
run). So the IN-list half of R48 needs only a facade form on our side, not a Schemata release, and R48 should not be
sent for it. The joined-select half stays open and is optional once the IN list is used.

## Added 2026-10-18, from HB-0624 (adopting rc.23)

**R49 - a name-based, schema-targeted join (low-medium, blocks adopting SCH-0049). Filed as SCH-0051 (2026-10-18).**

Shipped in v0.1.0-rc.24 (SCH-0051, `ea70255a`), vendored 2026-10-18 under HB-0635; facade `database::select_rows(const join_spec&, const where&, int)`.
rc.23's `JoinQuery<A,B>` (`include/schemata/query/join.h`, `src/query/join.cpp`, read by the sql agent) resolves its
tables through `model.find<A>()` and builds ON/WHERE from member pointers; our models are built at run time
(`table_builder` -> `model.add_table`) with no entity types, so `find<A>()` throws. It also has no schema target
(`append_from` quotes the bare table), and our sessions stay on `information_schema`. Ask: a join in the rows API by
table and column name (`JoinSpec` with a schema/target per side, inner or left, ON column pairs, a `RowFilter` naming
`table.column`). Acceptance: `hb_player.character_friends JOIN hb_player.characters` filtered on `character_id` returns
a 50-row list with names in one statement from a session defaulted to `information_schema`, the statement cache keeps
its entries, and a left join keeps unmatched left rows. Our side meanwhile: the names are read with one `where::in`
read (shipped since rc.20), not a workaround.
