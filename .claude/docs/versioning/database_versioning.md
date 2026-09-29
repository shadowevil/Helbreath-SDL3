# database versioning

How the versioning standard reaches the databases, and how a database's shape is versioned at all.
The release rules ([`release_versioning.md`](release_versioning.md)) and Build ID rules
([`build_id.md`](build_id.md)) are unchanged here - this page says how a database records which of
them produced its current shape.

Applies to all three databases: `world`, `player` and `gamedata`. They version independently.

*Rewritten 2026-09-29 to match the code-first system (the versioned-`.sql` migration runner is
retired). Code citations are function names, with `(file:line as of 2026-09-29)` only as a
navigation snapshot - see `.claude/docs/documentation_standards.md` sect. 9. **Expect this page to
change again**: `.claude/design/plans/mysql_transition.md` moves the databases off SQLite.*

## The three layers

A database's content now comes from three places, and only one of them is a versioned chain:

| Layer | Where | Runs at boot? | Recorded in |
| --- | --- | --- | --- |
| **Schema** | the C++ models, `src/shared/db/models/{world,gamedata,player}_model.cpp` | yes - built and healed by Schemata | `__schemata_meta` (a fingerprint of the model) |
| **Legacy chain** | `stage/server/db/<db>/NNNN_*.sql` - 118 world, 13 player, 8 gamedata (139 files) | **no - frozen** | `schema_migrations` (see below) |
| **Data migrations** | `stage/server/db/<db>/data/NNNN_*.sql` - seed content, backfills, renames | yes, from the newest `-- baseline` file onward | Schemata's `__schemata_migrations` (+ a byte-checksum cache, `data_migration_checksums`) |

- **The schema is code.** The model is the only statement of what the three files hold; it is
  edited by hand. `database::open` hands the matching model to `schemata::ensure_schema`, which
  builds what is missing and widens what has moved (models.h header comment; `database::open`,
  database.cpp:812 as of 2026-09-29).
- **The legacy `NNNN` chain is history.** It is never replayed, edited, renumbered or deleted, and
  **nothing is appended to it any more** (database.h, `migration_table`; schemas.h,
  `migrations_dir`). Nothing reads it at run time. The only thing that keeps it honest is the static
  lint in `src/tools/scripts/db_migrate_verify.ps1` step 1 and `world_boot_verify.ps1` step 4:
  unbroken numbering from `0001`, no duplicate number, a `-- release:` header on every file.
- **Data migrations** hold only what a schema differ cannot work out - seed content, backfills.
  Today only `world` ships any (`0001_seed_world_content.sql`, and `0002_seed_world_content.sql`,
  the current baseline); `player/data/` and `gamedata/data/` hold only a README.
  `stage/server/db/world/data/README.md` is the authoring guide for the seed.

## Two numbers, still - but neither is a schema `NNNN` any more

The old split was a schema version (`NNNN`, the position in the chain) against a release version.
The chain no longer moves, so:

| | Where it comes from | What it means |
| --- | --- | --- |
| **Schema identity** | the model's fingerprint, kept by Schemata in `__schemata_meta` | which model the file was last aligned to. There is no schema version NUMBER |
| **Legacy baseline** | `legacy_schema_baseline(kind)`, schemas.cpp:41 as of 2026-09-29 - world 118, gamedata 8, player 13 | FROZEN. The last number of the retired chain; the version a model-built database claims to reproduce |
| **Release version** | the `-- release:` line in a migration file | the SIGNIFICANCE of the change - which hand-assigned **SQL** release it shipped in |

The `NNNN` prefix on a **data** migration is now only its ordering key and its unique id (the
filename stem). Release versions repeat freely: a release usually ships several changes.

## How a database is opened

`database::open(path, kind, data_migrations_dir, policy)` (database.cpp:812 as of 2026-09-29). Who
opens what:

- **The world server is the authority for all three databases** and passes each its `data/`
  directory (`migrations_dir(assets_dir, key)`; server/app.cpp).
- **The login server is player.db's second authority** (same call, default policy) and opens
  `world.db` and `gamedata.db` as a **consumer** with an empty migrations path - which runs **neither the schema pass
  nor any migration**, so a reader can never race the owner or heal a schema behind its back.
  It logs `open (consumer; no schema pass, no migrations)`.
- A **named directory that does not exist** is a deployment fault: the schema pass still runs (the
  model is compiled in, not deployed), and the missing data migrations are a warning
  (`apply_data_migrations`, database.cpp:909 as of 2026-09-29).

For an authority the order is:

1. **Plan** (`plan_schema_pass`, database.cpp:613). Reads the live schema only when it has to -
   always under the destructive opt-in, otherwise only while `schema_migrations` still holds text
   timestamps. An ordinary boot reads nothing here and keeps Schemata's fingerprint fast path.
2. **Backup**, only under the opt-in and only if the plan found something destructive
   (`backup_before_destructive_change`, database.cpp:680).
3. **Convert** `schema_migrations.applied_at` from text to Unix seconds (`convert_history_timestamps`,
   database.cpp:715) - idempotent, and skipped when the schema pass is about to refuse, so a refused
   open changes nothing.
4. **Schema pass** (`ensure_model_schema`, database.cpp:732): additive and widening changes are
   applied; anything that could lose a row or a column is **refused by name** and the open fails,
   unless the opt-in is on. Logs `schema brought in line with the model - N statement(s) applied`
   (database.cpp:754) or `schema refused: ...`.
5. **Baseline row** (`record_baseline`, database.cpp:775) - only when the history is empty.
6. **Data migrations** (`apply_data_migrations`, database.cpp:909).

The open ends with `open (model schema, legacy history N row(s), M data migration(s) recorded)`.
Any failure logs and returns `false`; a server must not run on a database whose schema could not be
brought into line.

## Changing the schema

Edit the **model**. Nothing else is versioned. A change is one of:

- **Additive or widening** (a new table or column, a wider type) - applied on the next ordinary boot.
- **Destructive** (a column dropped, a table rebuilt STRICT, a constraint the rows might violate) -
  refused by name on an ordinary boot. It is applied only when the **world server** is launched with
  `worldserver --allow-destructive-schema` (server/app.cpp:347-388 as of 2026-09-29), which:
  - is honoured **only on a DEV build** - on any other channel `open` is refused outright, before the
    file is touched (`database::open`, database.cpp:821);
  - logs every destructive operation it is about to apply, then writes a complete copy
    (`VACUUM INTO`) as `<file>.pre_destructive_<UTC timestamp>.bak` and logs its path. The copy is
    the only way back; nothing deletes it;
  - is a per-launch opt-in for the moment a model change needs one, never a setting to leave on.

  The login server has **no** such flag: a destructive change to `player.db` is applied by booting
  the world server with the flag.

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
- The declaration is read from the leading comment block - the first line that is neither blank nor
  a `--` comment ends the search (`parse_header`, database.cpp:258 as of 2026-09-29).
- A missing or empty declaration is a **warning** (`declares no "-- release:" header`), and the
  migration is recorded as `unspecified`. It is not fatal: a comment line is not a reason to refuse
  to start a server. `build_migration` puts the release into `Migration::description`, but Schemata does
  NOT record that field (its ledger holds `id, applied_at, checksum, steps, complete`; checked on the live
  world.db 2026-09-29), so the release is currently not recorded anywhere - upstream requirement R20.
- A file whose stem has no four-digit `NNNN_` prefix is skipped with a warning. A file with no
  statements is skipped with a warning.
- A line reading exactly `-- baseline` in the leading block makes the file a **baseline**: it carries
  the whole of its database's content, written delete-first. `collect_data_migrations`
  (database.cpp:459) hands the runner **only the newest baseline and whatever follows it**; older
  files stay on disk untouched and are never run. A fresh database runs the newest baseline alone;
  one that already ran older files runs the baseline next, which replaces their rows.
- What has to run is decided before any file is split into statements: a file recorded as applied
  with the very bytes it still has is not split and not handed over (the
  `data_migration_checksums` cache, models.h, `data_migration_checksums_table`). The cache is a
  speed-up and never the guard - deleting every row is safe.

**Data migrations are append-only.** Never edit, renumber or delete a file that already exists - it
may be applied to a live database. Correct a mistake with a new migration. This is enforced, not
advisory:

- **An edited, already-applied data migration is REFUSED - fatal.** Schemata compares the checksum
  of a migration's **statements** against what it recorded and throws when they differ;
  `apply_data_migrations` logs Schemata's own error - `data migrations refused: ...` naming the
  migration id (the file stem) plus the migration directory - `open` returns `false`, and the server
  does not boot (`database::apply_data_migrations`, 2026-09-29). Naming the file path itself is upstream R17. The run is one
  transaction on SQLite, so a refusal changes nothing, and restoring the original bytes lets the
  database open again. An edit that changes only comments or whitespace does not change the
  statements and is accepted, at the cost of one split.
- **Two data migrations sharing an `NNNN` prefix abort the boot** - `collect_data_migrations` logs
  `two data migrations share the version prefix NNNN` and returns `false`. A migration that sorts
  before one already applied is likewise refused by Schemata.
- **Nothing enforces the frozen legacy chain at run time.** An edit to a `NNNN_*.sql` file there is
  caught only by the static lint, and only if it breaks numbering or drops the release header.

## The `schema_migrations` table

Every database carries this table, declared **once** in the models
(`schema_migrations_table()`, models.h:471 as of 2026-09-29). It is **a historical record, not a live
ledger**: it holds the legacy chain's history and nothing is ever appended to it again. What still
keeps it alive is that a database built from the model has no chain, and several call sites ask "how
far did the legacy chain get".

| Column | Meaning |
| --- | --- |
| `version` | the legacy `NNNN` schema version, primary key |
| `release_version` | the declared release, or `unspecified` (or, on the baseline row, the SQL release current when it was written) |
| `description` | the filename text after `NNNN_`, or `code_first_baseline` on the synthetic row |
| `checksum` | FNV-1a 64, 16 lowercase hex digits, of whatever the row is a record OF: a legacy file's bytes, or on the baseline row the hash of the **model's fingerprint** |
| `applied_at` | **Unix seconds, UTC** (INTEGER). Was `YYYY-MM-DD HH:MM:SS` text; converted on open |
| `applied_by_build` | the SQL component's full version string at write time, e.g. `0.1.2-alpha:DEV.40648+50811` - its Build ID half identifies the source state that ran it |
| `backfilled` | 1 when the row's timestamp and build are not facts about an application |

Two kinds of database, told apart by their rows:

- **Built from the model** (a fresh clone, a wipe, a verify script's throwaway directory) holds
  **exactly one row**: `version` = `legacy_schema_baseline`, `description` = `code_first_baseline`,
  `backfilled` = 1. `record_baseline` writes it, together with `PRAGMA user_version = <baseline>`,
  in one transaction, only when the history is empty, and logs
  `built from the model - recorded legacy schema baseline N`.
- **Built by the old runner** (a dev database that ran the chain) keeps its real rows - 118 world,
  13 player, 8 gamedata - untouched; the baseline is never written over them.

**`PRAGMA user_version` is no longer the schema version and drives nothing.** It sits at the legacy
baseline on a model-built database (and wherever the chain left it on an old one), and nothing
writes it after that. Do not gate behaviour on it or on `migration_history()` for anything added
after the cutover - probe for what you actually need. Dropping `schema_migrations` from a
model-built database is not healed (the fingerprint fast path skips the schema pass, and
`record_baseline` cannot count a missing table), so the boot aborts (`db_migrate_verify.ps1` step 4
comment).

Reading it from code: `database::migration_history()` (database.cpp:1056 as of 2026-09-29) returns
the rows oldest first as `applied_migration` values. Call sites never write to this table. Data
migrations are read back through `schemata::applied_migrations`, not through this table.

**There is no backfill and no checksum-drift check on this table any more.** The old open-time
reconstruction of missing history rows, and the "changed since it was applied" warning, are gone;
the `backfilled` flag now marks the synthetic baseline row (and rows a much older runner
reconstructed).

## Upgrading an old-shape database

A database the old runner built has the chain's schema, text `applied_at` and real history rows.
Under the model it differs destructively, so:

1. **An ordinary boot refuses it by name** - `<db>: schema refused: ... destructive` - and leaves
   the file exactly as it was. The server does not serve.
2. **`worldserver --allow-destructive-schema` upgrades it (DEV only)**: logs the destructive
   operations, backs the file up (`.pre_destructive_<stamp>.bak`), converts the timestamps
   (`schema_migrations timestamps converted to Unix seconds (N row(s))`), brings the schema in line
   with the model, and **keeps the real history rows** rather than replacing them with a baseline row.

## Verifying

`src/tools/scripts/db_migrate_verify.ps1` (Debug only: `--run-seconds` is wrapped in
`DEF_CLAUDE_TESTING`) stands up isolated databases under `build/dbtest`, on ports that miss the dev
pair, and runs seven steps. Every expected value is derived from `stage/server/db/`, never
hardcoded. The header of the script is the freshest precise description of the system.

| Step | Proves |
| --- | --- |
| 1 | static lints of the frozen legacy chain (numbering, headers) and the live data migrations (unique prefix, leading-block headers), all three databases |
| 2 | both servers build |
| 3 | `player.db` built from the model by the **login** server: the baseline log line, one baseline history row, `user_version` at the baseline, the data-migration count derived from the files |
| 4 | an unchanged second boot changes nothing; then an old-shape `player.db` is refused by name on an ordinary boot, and upgraded under `--allow-destructive-schema` - backed up, timestamps converted, real history kept |
| 5 | `world.db` + `gamedata.db` built by the **world** server, which must reach a serving state (`world: game port listening`) with no `[ERROR]` line; the same baseline checks; every data migration from the newest baseline onward applied |
| 6 | an **edited** applied data migration is refused - fatal, naming the file - and restoring it lets the database open again |
| 7 | two data migrations at one prefix abort the boot |

`src/tools/scripts/world_boot_verify.ps1` step 4 repeats the baseline and data-migration-count
checks for all three databases against a world-server boot, and re-lints every release header.
