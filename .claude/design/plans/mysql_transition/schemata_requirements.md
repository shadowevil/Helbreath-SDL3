# Schemata requirements for the Helbreath MySQL move

Written 2026-09-29 for the Schemata agent (upstream `C:\Users\ShadowEvil\source\entityframeworkcpp`, read at
`656d641` = v0.1.0-rc.6). Context: `../mysql_transition.md` sect. 2.4-2.6 and 4. Helbreath moves three SQLite
files (world, player, gamedata) to three schemas on ONE MySQL 8.4 server, so that references between them
become real foreign keys. The user decided (2026-09-29) to keep three schemas and add cross-schema keys to
Schemata. R1-R9 are that feature and are **blocking**; R10-R14 are the other gaps the plan found, in priority
order, each with the workaround Helbreath uses until it lands.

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
