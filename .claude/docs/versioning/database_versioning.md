# database versioning

*Kept whole (assessed 2026-10-20, HB-0705): one continuous argument (layers, the two numbers, bring-up, change, migrate) that each later section presupposes, read start to finish when touching schema versioning. Contents: The three layers, Two numbers, How a schema is brought up, Changing the schema, Authoring a data migration, The retired `schema_migrations` table, Upgrading an old-shape database, Verifying, History.*

How the versioning standard reaches the databases, and how a database's shape is versioned at all.
The release rules ([`release_versioning.md`](release_versioning.md)) and Build ID rules
([`build_id.md`](build_id.md)) are unchanged here - this page says how a database records which of
them produced its current shape.

Applies to all three databases: `world`, `player` and `gamedata`, which are the MySQL 8.4 schemas
`hb_world`, `hb_player` and `hb_gamedata`. They version independently.

*Rewritten 2026-09-29 for the MySQL switch (plan P4; `.claude/design/plans/mysql_transition.md`). The
SQLite era - a versioned `.sql` runner, then a code-first model over three `.db` files - is history and
is kept as history at the bottom. Code citations are function names, with `(file:line as of 2026-09-29)`
only as a navigation snapshot - see `.claude/docs/documentation_standards.md` sect. 9.*

## The three layers

A schema's content comes from three places, and only one of them is a versioned chain:

| Layer | Where | Runs at boot? | Recorded in |
| --- | --- | --- | --- |
| **Schema** | the C++ models, `src/schema/models/{world,gamedata,player}_model.cpp` (+ `models.h`) | yes - built and healed by Schemata through `hb_schema` | `__schemata_meta` (a fingerprint of the model) |
| **Legacy chain** | `stage/server/db/<db>/NNNN_*.sql` - 118 world, 13 player, 8 gamedata (139 files) | **no - frozen** | nothing - its `schema_migrations` table was retired (HB-0227, below) |
| **Data migrations** | `stage/server/db/<db>/data/NNNN_*.sql` - seed content, backfills, renames | yes, from the newest `-- baseline` file onward | Schemata's `__schemata_migrations`, in each schema |

- **The schema is code.** The model is the only statement of what the three schemas hold; it is edited
  by hand. `hb_schema` (`src/schema/`, embedded in both servers) hands the matching model to
  `schemata::ensure_schema`, which builds what is missing and widens what has moved. Tables are created
  at `utf8mb4_0900_bin`, and the keys between the three schemas are real foreign keys
  (`references_in` in the models).
- **The legacy `NNNN` chain is history.** It is never replayed, edited, renumbered or deleted, and
  **nothing is appended to it any more**. Nothing reads it at run time. Two static checks keep it honest,
  `db_migrate_verify.py` step 1 (numbering from `0001`, no duplicate number, a `-- release:` header on
  every file, and a sha256 of every file against `src/tools/scripts/db_legacy_chain.sha256`, which catches
  an edited, added or deleted file by name) and `world_boot_verify.py`'s header re-lint.
- **Data migrations** hold only what a schema differ cannot work out - seed content, backfills.
  Today only `world` ships any: `0001` to `0006_seed_world_content.sql` (all superseded; 0005 corrected 10 teleport
  destinations and btfield's start point, HB-0152, and 0006 stated the object catalog `gameobjects` +
  `gameobject_spawns`, HB-0321), `0007` (before_schema: empties the old placements so the table can be reshaped),
  `0008_seed_world_content.sql`, the current baseline (2026-10-03, MySQL merge form), and the files after it, which
  run on top of it: `0009_mailbox_interactions.sql` and `0010` to `0013_object_footprints.sql` (the blocked tiles
  of every object type). `player/data/` and
  `gamedata/data/` hold only a README, since `hb_player` and `hb_gamedata` start empty and are
  throwaway. `stage/server/db/world/data/README.md` is the authoring guide for the seed. The proof that
  a live `hb_world` still equals the seed:
  `python src/tools/scripts/extract_world_seed.py --hash --mysql hb_world --config bin/server/worldserver.json`.

## Two numbers, still - but neither is a schema `NNNN` any more

The old split was a schema version (`NNNN`, the position in the chain) against a release version.
The chain no longer moves, so:

| | Where it comes from | What it means |
| --- | --- | --- |
| **Schema identity** | the model's fingerprint, kept by Schemata in `__schemata_meta` | which model the schema was last aligned to. There is no schema version NUMBER. Removing a model line only another dialect used still changes it (Schemata R44): one full read of the live schema and a re-record on the next boot, 0 DDL (measured in P6 on copies of the live schemas) |
| **Release version** | the `-- release:` line in a data migration | the SIGNIFICANCE of the change - which hand-assigned **SQL** release it shipped in |

The `NNNN` prefix on a **data** migration is now only its ordering key and its unique id (the
filename stem). Release versions repeat freely: a release usually ships several changes.

## How a schema is brought up

The two servers each OWN some schemas and WAIT for the others, so a cold start runs across two
processes (`ensure_world_side` and `ensure_login_side`, `src/schema/schema.h`):

- **The world server** ensures `hb_world`, waits for the login server's `hb_player`, then ensures
  `hb_gamedata`. Under `--self-test` it ensures `hb_world` alone and waits for nothing.
- **The login server** waits for the world server's `hb_world`, ensures `hb_player`, then waits for
  `hb_gamedata`. It never runs the schema pass or a migration on a schema it does not own.
- Cold-start order is therefore world -> player -> gamedata (the keys point that way). Every wait is
  bounded by `database.ready_wait_seconds` (default 300 - it must outlast a cold world seed) and logged by
  schema name; a wait that runs out refuses to start. A server listens only when every schema it reads is
  ready. So the two servers start TOGETHER: "world first, then login once it listens" deadlocks.
- A waiter looks at a schema with `probe` (`src/schema/schema.h`; `look_at` in `ensure.h`): `absent`, `building` (no
  stamp or fingerprint yet), `fingerprint_mismatch`, `migrations_pending`, `wrong_environment` (fatal, never
  waited on) or `ready`.
- **The link check.** The login <-> world connection exchanges a hash of the built `hb_schema.lib`
  (`interserver_hello` / `interserver_hello_response`, `0x0105` / `0x0106`) and refuses a mismatch. Debug and
  Release hash differently by design, so the two servers must be the same configuration. Each server logs
  `hb_schema <hash>` at startup.
- The MySQL server, credentials and schema names come from the `database` block of the server json
  (`database_config.h`). DEV names `root` / `root`; TEST and PROD read `HB_DB_USER` / `HB_DB_PASSWORD` only
  and refuse `root`. The names are the live `hb_<kind>` in every channel - or, in a DEV verify run,
  `hb_verify_<tag>_<stamp>_<kind>` - and the CHANNEL is told apart by the `database_environment` stamp
  table, not by the name.

For a schema it owns, `ensure_owned` does, in order:

1. **Create** the schema if absent (`schema created (utf8mb4_0900_bin)`).
2. **Stamp check**, before any write: a schema stamped for another channel is refused, and so is a
   schema that has tables and no stamp (never adopted; drop it if it is this server's to rebuild). An
   empty schema is built as new.
3. **Data migrations, `-- phase: before_schema`** - carry existing rows into the shape the model is about
   to take. On a brand-new schema they are recorded without running. They run BEFORE the schema pass, so
   before any `__pd_` copy (step 4): rows one of them rewrites or deletes are not in the copy. A boot that
   will run a row-rewriting `before_schema` migration should first take a snapshot with
   `python src/tools/scripts/db_snapshot.py save --label <name> --schemas <schema...>` (HB-0324).
4. **Schema pass** (`schemata::ensure_schema`): additive and widening changes are applied; anything that
   could lose a row or a column is **refused by name** and the boot fails, unless the DEV opt-in is on. With
   the opt-in (an existing schema only) the live schema is read whatever the fingerprint says and, if any
   change is destructive, Schemata copies the schema inside its lock before the first of them (below). When
   the recorded fingerprint already matches (no opt-in), the live schema is not even read. Logs
   `schema matches the model` or `schema brought in line with the model - N statement(s) applied`.
5. **Stamp** the schema for this build's channel (`stamped for the DEV channel`), once, when it has none.
6. **Data migrations, after the schema pass** (the default phase) - seeds and backfills.

It ends with `ready (DEV, model <fingerprint>, N data migration(s) recorded)`. Any failure logs and
returns false; a server must not run on a schema that could not be brought into line.

## Changing the schema

Edit the **model**. Nothing else is versioned. A change is one of:

- **Additive or widening** (a new table or column, a wider type) - applied on the next ordinary boot.
- **Destructive** (a column dropped, a constraint the rows might violate) - refused by name on an
  ordinary boot. It is applied only under `--allow-destructive-schema`, which:
  - is honoured **only on a DEV build** - on any other channel it is refused outright;
  - is per server, for the schemas that server owns: `worldserver --allow-destructive-schema` for
    `hb_world` and `hb_gamedata`, `loginserver --allow-destructive-schema` for `hb_player`;
  - copies the schema, rows and all, to `<schema>__pd_<UTC yyyymmdd>t<hhmmss>z` (Schemata's `copy_schema`
    through `DiffOptions::backup_schema`, taken inside the ensure lock from one consistent snapshot, so the
    copy keeps the old shape and carries no foreign keys), then logs its name and each destructive
    operation it applied. The copy is taken AFTER the `before_schema` data migrations (step 3 above), so it
    is the way back for the schema's shape and for rows those migrations did not touch - not for rows they
    rewrote or deleted; take a `db_snapshot.py` snapshot first for those. The server never deletes it; the
    verify scripts' stale sweep does, once it is older than 48 h (`db_schemas.py` `remove_stale_live_copies`,
    user rule 2026-10-07);
  - is a per-launch opt-in for the moment a model change needs one, never a setting to leave on.

In DEV, dropping a schema is also a valid rebuild: the servers recreate it from the model, and only
`hb_world`'s rows matter, which come back from the seed.

A model change to a table a seed fills also touches the seed - the full change-set order is in
`stage/server/db/world/data/README.md`, "Changing the shape of a seeded table".

## Authoring a data migration

Files live at `stage/server/db/<database>/data/NNNN_<snake_case_description>.sql`, `NNNN` being the
next unused number for that database. Every file declares its release in its leading comment block:

```sql
-- release: 0.1.2-alpha
-- <why this change exists>
UPDATE creatures SET ...;
```

- The release string is `sql_release` as currently assigned in `src/shared/util/version.h` - the
  SQL component's own version, not the client's or the server's, which move independently
  ([`release_versioning.md`](release_versioning.md)). It is not a Build ID: a Build ID names a
  source state, not a release, and never appears in tracked source.
- The header is read from the leading comment block - the first line that is neither blank nor a `--`
  comment ends the search (Schemata's `list_migration_directory`, called by `collect_data_migrations` in
  `src/schema/data_migrations.cpp`). Three lines mean something:
  `-- release: <version>`, `-- baseline` and a phase line. **The phase lines are `-- phase: before_schema` and
  `-- phase: after_columns`** (Schemata rc.23, HB-0624: runs after new columns exist and before their held-back
  checks and foreign keys, so a backfill can set rows first) - `-- phase: any` is an error that aborts the boot
  (`collect_data_migrations`), as is any value Schemata does not know - and a file without one runs after the
  schema pass. A hot content reload applies only after-schema files; the other phases wait for a restart.
- **Every row a migration inserts into an auto-numbered table states its id explicitly** (user rule,
  2026-10-20: "Should be a standard", HB-0639). Never rely on the `AUTO_INCREMENT` counter: a counter
  already advanced on one database (a used-then-deleted id) gives that row a different id there, and the
  content hash drifts from the migration's header. Pick the next unused id from the table and write it in
  the `INSERT`. Old migrations are not edited for this.
- A missing or empty release declaration is a **warning** (`declares no "-- release:" header`), and the
  migration is recorded as `unspecified`. It is not fatal: a comment line is not a reason to refuse
  to start a server.
- A file whose stem has no four-digit `NNNN_` prefix is skipped with a warning; a missing `data/`
  directory is a warning and no migrations. A file is data statements only, which MySQL runs as one
  transaction.
- A line reading exactly `-- baseline` in the leading block makes the file a **baseline**: it carries
  the whole of its schema's content. `collect_data_migrations` hands Schemata **only the newest baseline
  and whatever follows it**; older files stay on disk untouched and are never run. A fresh schema runs
  the newest baseline alone; one that already ran older files runs the baseline next. `0004` is a
  baseline in the MERGE form - it states the whole content and removes the rows it does not state, rather
  than emptying tables first, because `hb_player` and `hb_gamedata` point at that content through real keys.
- What has to run is decided before any file is split into statements: each migration carries a
  `content_hash` of its file and a `load_statements` callback, and one recorded as applied with the very
  bytes it still has is not split and not handed over. A file changed between the hashing and the run
  is refused rather than run.
- **History is Schemata's.** Each schema's `__schemata_migrations` records, per migration, its id (the
  file stem), `applied_at`, the `content_hash` as the checksum, the statements recorded and whether it is
  complete, the release as its **note** and the SQL component's version string (release plus Build ID) as
  `applied_by`. The release is therefore recorded now (the old upstream gap R20 is closed).

**Data migrations are append-only.** Never edit, renumber or delete a file that already exists - it
may be applied to a live schema. Correct a mistake with a new migration. This is enforced, not
advisory:

- **An edited, already-applied data migration is REFUSED - fatal.** The `content_hash` is over the
  file's raw bytes, so ANY byte change counts - a comment, whitespace, line endings. The refusal logs
  `data migration <id> refused - <reason> (<file path>)` and both checksums, `ensure_owned` returns false,
  and the server does not boot. Nothing has changed, and restoring the original bytes lets the schema
  open again. (Whether a checkout with different line endings trips this on an already-applied file has
  not been measured.)
- **Two data migrations sharing an `NNNN` prefix abort the boot** - `collect_data_migrations` logs
  `two data migrations share the version prefix NNNN` and returns false. A migration that sorts before
  one already applied is likewise refused by Schemata.
- **Nothing enforces the frozen legacy chain at run time.** An edit to a `NNNN_*.sql` file there is
  caught only by the static check, against its stored checksum.

## The retired `schema_migrations` table

Migration history is Schemata's `__schemata_migrations`, read back through
`database::applied_data_migrations()`. The SQLite-era `schema_migrations` table (the legacy chain's number,
plus one synthetic baseline row on a model-built schema) was **retired 2026-09-30 (HB-0227)**: nothing read
it once the chain froze. Every model calls `retire_table("schema_migrations")`, so a DEV
`--allow-destructive-schema` boot drops it after the `__pd_` copy, and an ordinary boot refuses by name while
it is present. A fresh schema never has it, and the verify scripts assert it is absent.

## Upgrading an old-shape database

There is no upgrade path from a SQLite file; the retired files are archived under
`working/reference/historical/databases/` (P6, 2026-09-30). A schema built from an older model is handled
by the schema pass and the destructive opt-in above.

## Verifying

`src/tools/scripts/db_migrate_verify.py` (Debug only: `--run-seconds` is wrapped in
`DEF_CLAUDE_TESTING`) builds three throwaway schemas,
`hb_verify_migrate_<UTC stamp>_{world,player,gamedata}`, runs a real server pair against them on ports that
miss the dev pair, and drops them at the end (and sweeps any `hb_verify_` schema older than 24 hours first).
Every expected value is derived from `stage/server/db/`, never hardcoded. The header of the script is the
freshest precise description of the system.

| Step | Proves |
| --- | --- |
| 1 | static lints of the frozen legacy chain (numbering, headers, the checksum manifest) and the live data migrations (unique prefix, leading-block headers, the only phase line), all three databases |
| 2 | both servers build |
| 3 | a cold pair boot on fresh schemas: both serve with no ERROR, and all three are built from the model - collation, stamp, the retired `schema_migrations` table absent, the data-migration count derived from the files |
| 4 | an unchanged reboot is a no-op: no DDL, no new history row, no fingerprint change |
| 5 | the cross-schema keys: X1-X11 and X13 in `information_schema.REFERENTIAL_CONSTRAINTS` with the agreed ON DELETE and nothing else crossing schemas; one refused orphan insert per schema pair; one cascade |
| 6 | a destructive model drift in `player` is refused by name on an ordinary boot (schema untouched, no copy), and under the DEV opt-in applied after a `__pd_` copy that keeps the old shape and rows; the history is kept |
| 7 | an **edited** applied data migration is refused - fatal, naming it - and restoring the file boots again; a **deleted** applied one is refused by name the same way |
| 8 | two data migrations at one prefix abort the boot |
| 9 | the name guard: a schema name outside the admitted set (the live three, or `hb_verify_*`) is refused before connecting |

`src/tools/scripts/world_boot_verify.py` repeats the retired-table and data-migration-count checks for all
three schemas against a world-server boot, checks the world content hashes to the value its seed states,
and re-lints every release header. The helpers the scripts share are `db_schemas.py` and
`verify_servers.py`; `db_snapshot.py` is the `mysqldump` snapshot tool for hand work.

## History (kept as history)

- Before 2026-09-29 the three databases were SQLite files, `bin/server/data/{player,world,gamedata}.db`. A
  versioned-`.sql` migration runner (`NNNN` chain, `schema_migrations` ledger with backfill and
  checksum-drift checks) was retired for the code-first system earlier the same day: a model handed to
  `schemata::ensure_schema` from `database::open`, `PRAGMA user_version` no longer the schema version,
  `VACUUM INTO ... .pre_destructive_<stamp>.bak` as the destructive opt-in's copy, an edited data migration
  refused on its statements' checksum (so a comment-only edit was accepted), and no record of a migration's
  release (upstream requirement R20).
- The `schema_migrations` table itself (by then only the frozen chain's number and one synthetic baseline
  row) was retired 2026-09-30 (HB-0227); history is `__schemata_migrations` alone.
- The MySQL switch (P4) replaced all of that: `hb_schema` owns the schema work, the stamp and the copy;
  the runtime facade `shared/db` only reads and writes rows; P5 deleted the boot reference sweep and
  `autoincrement()`; P6 (2026-09-30) removed the SQLite backend, libraries and files.
