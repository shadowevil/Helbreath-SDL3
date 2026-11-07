# refreshing the vendored schemata archives

Schemata is OURS but lives in its own repository and builds with CMake, which this solution does
not use. So it is vendored the way `hba` is: built once, out of tree, and the resulting static
archives and headers are copied in and tracked. Nothing here is edited by hand.

This file exists because the same pattern in `external/hba` has no such note - how those archives
were produced is not written down anywhere in this repo. Do not let that happen twice: if you
refresh these archives, update the pinned commit below in the same change set.

## what is pinned

| | |
|---|---|
| Source | `https://github.com/shadowevil/schemata` (locally `source/entityframeworkcpp`) |
| Tag | `v0.1.0-rc.28` |
| Commit | `2eea23eea18db4bbddf707d24f231d66c300370e` |
| Vendored | 2026-11-07 (HB-0889) |
| Version | Schemata 0.1.0 (CMake reports the release without its `-rc` suffix) |
| Backends | `sch_mysql` only (MySQL client from `external/mysql`). `sch_sqlite` was vendored until MySQL plan P6 removed it, 2026-09-30 |
| Built with | MSVC 19.51.36260.0, Windows SDK 10.0.26100.0, x64, CMake generator "Visual Studio 18 2026" |
| Previously | `v0.1.0-rc.27` (`030da394`, 2026-11-05, HB-0879, straight from rc.24: rc.25 and rc.26 were never vendored), `v0.1.0-rc.24` (`ea70255a`, 2026-10-18, HB-0635), `v0.1.0-rc.23` (`3e898d7c`, 2026-10-18, HB-0624, straight from rc.20: rc.21 and rc.22 were never vendored), `v0.1.0-rc.20` (`a57b6430`, 2026-10-13, HB-0521), `v0.1.0-rc.19` (`9abe4264`, 2026-10-13, HB-0489), `v0.1.0-rc.18` (`48f4e40c`, 2026-10-12), `v0.1.0-rc.17` (`1fea276d`, 2026-10-11, HB-0451), `v0.1.0-rc.16` (`eb0a1b8a`, 2026-10-01, HB-0257), `v0.1.0-rc.15` (`c008a826`, 2026-10-01, HB-0250), `v0.1.0-rc.14` (`dd9de4c6`, 2026-09-30, HB-0183, straight from rc.11: rc.12 `18797b3e` and rc.13 `dd561117` were never vendored), `v0.1.0-rc.11` (`fed066f9`, 2026-09-29), `v0.1.0-rc.10` (`1da362e9`, 2026-09-29), `v0.1.0-rc.8` (`8f169a9c`, 2026-09-29), `v0.1.0-rc.7` (`2f62d209`, 2026-09-29), `v0.1.0-rc.5` (`3419710f`), `v0.1.0-rc.4` (`a0c07d0`) and `v0.1.0-rc.3` (`fbbbb1a`), 2026-09-16; `v0.1.0-rc.1` (`09900071`), 2026-09-15 |

The archives vendored now (sha256; configure printed `sch_sqlite : disabled`, `sch_mysql : enabled`,
`sch_mariadb : disabled`, and both configurations built with 0 warnings; rc.28):

| file | sha256 |
|---|---|
| `lib/x64/debug/sch_cored.lib` | `e85bc941446f961f430d6ee76e0d0e837ab70a2eefda367bdda3664ce254bd99` |
| `lib/x64/debug/sch_cored.pdb` | `aaba546017b821010edadf2736d3cb45d64b7d080f8036ba5581084b1b312079` |
| `lib/x64/debug/sch_mysqld.lib` | `eefc7a5919aef3ae60613f1dd8c62922b575e69d52238f142be2f2568c78068c` |
| `lib/x64/debug/sch_mysqld.pdb` | `730bdf740d968137611f1f08e95accd99eb52b05a784f42e7737de763bbf07b2` |
| `lib/x64/release/sch_core.lib` | `59200fd12fc512f90d21dffe3571a3d9fd8aea5ba3dc3117acb78c933574cc12` |
| `lib/x64/release/sch_core.pdb` | `fb2238f6a27d2ca1b9fa27081c4205bb3a9c6a6ae39ca49ed89d906758202da5` |
| `lib/x64/release/sch_mysql.lib` | `7dbc997f58ad090dc1bab8a32a51ec91a3964eb6cb31735448647ac4e1e8bc9c` |
| `lib/x64/release/sch_mysql.pdb` | `bc40f1f624f6c01cc0a534a449a1c726e4834fecbacc94aad9c233fc1a3d4e6d` |

The tags are annotated, so a tag object's own SHA is not the commit's. Pin the TAG when
re-fetching, never a branch, and confirm what it peels to before building:

```bash
git -C <schemata> rev-parse "v0.1.0-rc.28^{commit}"   # expect 2eea23eea18db4bbddf707d24f231d66c300370e
```

Run that in Git Bash, not PowerShell - PowerShell mangles `^{commit}` and will hand you the
WRONG commit without erroring.

Build from an export of the tag, not from the checkout, so a checkout that has moved on (the
upstream repo is usually mid-work) cannot leak into the archives. The build tree lives inside this
repo - writes outside the project are refused (CLAUDE.md), and system temp writes are blocked by a global hook
(2026-10-18), so never `$TEMP`. rc.24 was built in the sql
agent's scratch, `working/.claude-working/sql/sv24` (rc.23 in `.../sv23`, rc.20 in `.../sv20`, rc.19 in `.../sv19`, rc.18 in `.../sv18`, rc.17 in `.../sv17`, rc.16 in `.../sv16`, rc.15 in `.../sv15`, rc.14 in `.../sv14`; earlier refreshes used
`build/sv<NN>`; all are gitignored):

```bash
mkdir -p working/.claude-working/sql/sv24/src   # a fresh directory per refresh (sv<NN> for rc.<NN>): deletes are never recursive
git -C <schemata> archive "v0.1.0-rc.24" | tar -x -m -C working/.claude-working/sql/sv24/src
```

and pass that `src` directory as `<schemata>` below.

**Give the copied headers today's time.** `tar` restores each file's time from the archive, which is the
tag's COMMIT time. Headers copied in with that time can be older than the objects a previous build left,
and MSBuild's incremental build then keeps objects compiled against the OLD headers: measured on the rc.14
refresh, `player_model.obj` (14:08) was not recompiled against a `model.h` stamped 13:44 - a silent ABI
mismatch with archives whose vtables changed. Extract with `tar -x -m`, or `touch` every copied header
afterwards, and check the build log lists every `src/schema` and `src/shared/db` source as compiled.
rc.15 and rc.16 used `-m` on both `tar`s (the export above and the copy below): every header was stamped with the
copy's time, and both configurations recompiled the nine sources that include Schemata
(`src/shared/db/schemas.cpp` includes none of it, so it is rightly left alone).

## how these archives were built

The MySQL driver is compiled against `external/mysql`'s headers and import library, named directly rather
than through `MySQLClient_ROOT` because our layout (`lib/x64`) is not the one its finder searches. SQLite is
switched off with `SCHEMATA_BUILD_SQLITE=OFF` (an upstream option since rc.11's `CMakeLists.txt`); the project
has had no SQLite since P6 (2026-09-30). rc.14 is the first refresh built with it off, and the option behaves:
configure printed `sch_sqlite : disabled`. The commands below are exactly the ones run for rc.16, Debug and
Release, from PowerShell (rc.15's, with `sv16`):

```powershell
$env:MSBUILDDISABLENODEREUSE = '1'   # what actually keeps MSBuild nodes from lingering: see the note below
$repo = "<repo>"            # absolute: the cmake -D paths below must be absolute
$sv = "$repo\working\.claude-working\sql\sv24"   # the same directory the archive was extracted under
cmake -S "$sv\src" -B "$sv\b" -G "Visual Studio 18 2026" -A x64 `
  -D SCHEMATA_BUILD_MYSQL=ON -D SCHEMATA_BUILD_MARIADB=OFF -D SCHEMATA_BUILD_SQLITE=OFF `
  -D SCHEMATA_BUILD_TESTS=OFF -D SCHEMATA_BUILD_SCAFFOLD=OFF -D SCHEMATA_BUILD_EXAMPLES=OFF `
  -D MySQLClient_INCLUDE_DIR="$repo\external\mysql\include" `
  -D MySQLClient_LIBRARY="$repo\external\mysql\lib\x64\libmysql.lib"

# /nodeReuse:false alone did not keep MSBuild nodes from outliving the build on rc.14: four nodes
# ("/nodemode:1 /nodeReuse:true") were still running afterwards and were stopped by PID. With
# $env:MSBUILDDISABLENODEREUSE = '1' set first (rc.15, 2026-10-01) none was left: the one MSBuild node running
# afterwards predated the build; rc.16 (same day) left none. Check all the same, by creation time, and stop
# only your own.
cmake --build "$sv\b" --config Debug   --target sch_mysql -- /nodeReuse:false /m
cmake --build "$sv\b" --config Release --target sch_mysql -- /nodeReuse:false /m
```

**Keep the build directory short.** MSBuild's FileTracker expands 8.3 short names back to their full
length before writing its `.tlog` files, so a build directory nested deep under a long path runs past
260 characters inside CMake's own compiler probe and configure fails with
`error FTK1011: could not create the new file tracking log file`. `build\sv11\b` is short enough, and so is
`working\.claude-working\sql\sv14\b` (rc.14, 2026-09-30) and `...\sv15\b` / `...\sv16\b` (rc.15 and rc.16, 2026-10-01); a session
scratch directory under `%TEMP%` was not (2026-09-16).

Configure must print these three lines (measured on rc.16, 2026-10-01 (rc.18, rc.19, rc.20, rc.23 and rc.24 printed the same; rc.23 and rc.24 with `Compiler : MSVC 19.51.36260.0`), after `-- Schemata 0.1.0` and
`Compiler : MSVC 19.51.36257.0`; both configurations then built with no warning line in either log). Read them rather than assuming - a `skipped` line means
the archive was never built and the link failure later will not say so:

```
  sch_sqlite     : disabled
  sch_mysql      : enabled
  sch_mariadb    : disabled
```

`sch_mariadb` stays OFF for good: upstream refuses both MySQL-family archives in one binary (they
export the same `mysql_*` symbols), and Q6 of the MySQL plan chose Oracle's client.

`SCHEMATA_STATIC_RUNTIME` is deliberately left OFF. That is `/MD` + `/MDd`, which is what
`src/props/common.props` leaves every project in this solution on; setting it would give the
archives a runtime nothing else here uses.

## what gets copied in, and what does NOT

```
<schemata>/include/schemata/**            -> external/schemata/include/schemata/   (except sqlite.h)
<build>/lib/Debug/sch_cored.lib           -> external/schemata/lib/x64/debug/
<build>/lib/Debug/sch_mysqld.lib          -> external/schemata/lib/x64/debug/
<build>/lib/Release/sch_core.lib          -> external/schemata/lib/x64/release/
<build>/lib/Release/sch_mysql.lib         -> external/schemata/lib/x64/release/
<build>/lib/<Config>/<archive>.pdb        -> beside its .lib (rc.17 on, per Schemata's HOW_TO_VENDOR.md table)
```

Compare the header list before copying (`find . -type f | sort` on both sides): a header upstream
removed must be deleted here by literal path, since copying over the tree never removes one.
`schemata/sqlite.h` is the one header upstream ships that is NOT copied: P6 deleted it with the SQLite
backend, so nothing here can include it. rc.14 copied with
`(cd <schemata>/include && tar -cf - --exclude=schemata/sqlite.h schemata) | tar -xf - -C external/schemata/include`
(add `-m` to the second `tar`, above). rc.14 added `query/rows.h`, `query/table_target.h` and
`schema/migration_files.h`, and removed none. rc.15 added and removed none - the two lists differ only by
`sqlite.h` - and changed six: `core/error.h`, `driver/driver.h`, `query/bulk.h`, `schema/migrate.h`,
`schema/migration_files.h`, `schema/snapshot.h`. rc.16 added and removed none and changed two: `driver/driver.h`
(`StatementCacheOptions::max_partial_bulk_statements`) and `query/bulk.h`. rc.17 added and removed none and changed
four: `model/model.h`, `schema/differ.h`, `schema/snapshot.h` (`SnapshotTable::canonical_checks`) and `sql/ddl.h`
(`replace_check_sql()`). rc.18 added and removed none and changed two: `schema/differ.h` (`OperationKind::reorder_columns`, `DiffOptions::reorder_columns`, `SchemaOperation::column_moves` / `notice_if_refused`, `SchemaDiff::notices`) and `sql/ddl.h` (`add_column_sql(..., after)`, `reorder_columns_sql()`). rc.19 added and removed none and changed four: `model/model.h`, `schema/differ.h` (`DiffOptions`/`SchemaOperation` for deferred keys), `schema/manage.h` (`DeferredForeignKey`, `EnsureResult::deferred_foreign_keys`, `StartupResult`, `migrate_and_ensure()`) and `schema/migrate.h`. rc.20 added and removed none and changed five: `model/entity.h` (`ColumnBuilder::renamed_from`), `model/model.h` (`Column::renamed_from`), `schema/differ.h`, `schema/migrate.h` (expand/contract docs) and `sql/ddl.h`. rc.23 (from rc.20) added one, `query/join.h`, removed none and
changed eight: `context/context.h`, `query/materialise.h` (`materialise_at`), `query/rows.h` (`DeleteLimit`, the limited
`delete_rows()`), `schema/differ.h` (`DiffOptions::hold_back_for_backfill`), `schema/manage.h` (`StartupOptions`,
`before_seed`, `DeferredCheck`), `schema/migrate.h` (`MigrationPhase::after_columns`), `schema/migration_files.h` and
`schemata.h`. Both configurations built with 0 warnings. rc.24 added one, `query/join_kind.h`, removed none and changed
two: `query/join.h` (`JoinKind` moved out) and `query/rows.h` (`JoinTable`, `JoinOn`, `JoinSpec`, `JoinReadOptions`,
`JoinRowSet`, the join `select_rows()` / `for_each_row()`). Both configurations built with 0 warnings.

No licence file ships here. Schemata is our own code, and the MySQL client is `external/mysql`, which
carries its own `LICENSE`. The vendored headers still mention SQLite as upstream documentation; they are
copied whole and never edited.

## what a refresh owes the statement cache (rc.16, HB-0257)

The cache is configured in one place, `src/shared/db/connection.h` (`cached_statements_max`,
`kept_row_count_statements`, `cached_statement_idle`), and its sizing follows Schemata's rules, so re-read
their "Upgrading from" notes against these numbers on every refresh:

- **352 statements** = 128 row counts kept + 4 varying write shapes x 24 chunk statements + 128 of a server's
  own texts. The four shapes are all on the persistence writer: `sky_state` overwrite, and `spawned_creatures`
  as insert, overwrite and replayed keep. A new shaped row in `src/server` adds 24.
- **128 kept row counts** (`max_partial_bulk_statements`; Schemata caps it at half the cache).
- **Idle limit 4 hours, not Schemata's 300 s.** Measured 2026-10-01 at the live 30 s sky cadence, Debug and
  Release: at 300 s a row count's statement was closed before the count came back, so rc.16 with 128 kept
  still sent a PREPARE on 0.72 / 0.88 of checkpoints and a CLOSE on 0.52 / 0.62 (rc.15: 0.80 / 0.72 and
  0.56 / 0.59), 5.2 to 5.5 commands each. At 4 hours: no CLOSE, a PREPARE only the first time a row count
  is sent, and 4 commands (begin, clock, upsert, commit) on every repeat - what hand-prepared statements send.
- **What bounds the memory** is the count, not the idle limit: at most 128 kept statements on a connection,
  each under 4,096 parameters. Measured on the writer: 5.8 to 6.1 MiB of MySQL memory for 22 to 23 statements
  (18 to 19 of them sky row counts of 34 to 79 rows), about 6 KiB a row. All 79 sky counts would be about
  19 MiB; 128 statements of a hundred 11-column rows, the ceiling, about 115 MiB (0.9 MiB each, Schemata's figure).

## what rc.18 changes for us (SCH-0034)

- **A new model column is added at its model position** (`ADD COLUMN ... AFTER <previous>`), in place on MySQL 8.4
  (`ALGORITHM=INSTANT`), no flag. Our column-group rule (HB-0414) now lands as declared.
- **Columns already out of order are a notice, never drift** (`SchemaDiff::notices`): `verify_schema()` passes and
  nothing counts as destructive. MySQL moves them only with `DiffOptions::reorder_columns = true`: one
  `MODIFY ... AFTER` per table, a table rebuild with no algorithm named, each column rewritten from the live
  `SHOW CREATE TABLE` clause (default, COMMENT, INVISIBLE survive). The flag also forces a live read past a matching
  fingerprint, so it is for ONE run, never every start. Not wired into our code yet (see the PM report for the
  proposed `--reorder-columns` boot option).
- The session already needs CREATE TEMPORARY TABLES (rc.17 note below); rc.18 adds no new privilege.

## what rc.28 changes for us (SCH-0065; HB-0889)

Built from `.claude/scratch/sql/schemata_rc28` (deleted after); the recipe above with `sv24` replaced by it. Configure
printed the three backend lines (MSVC 19.51.36260.0), both configurations built with 0 warnings. Headers changed:
`context/context.h` and `query/rows.h`; none added or removed (only `sqlite.h` is not copied). Upstream: all additive.

- **Grouped aggregates by name**: `schemata::aggregate_rows` in `query/rows.h`. Ours: `database::select_grouped(table,
  group_columns, aggregates, where)` (group columns, then aggregates; integer SUM is int64; rows ordered by the group columns).

## what rc.25 to rc.27 change for us (SCH-0054, SCH-0058, SCH-0061 to SCH-0063; HB-0879)

Built from `.claude/scratch/sql/schemata_rc27` (deleted after); the recipe above with `sv24` replaced by it. Configure
printed the three backend lines, both configurations built with 0 warnings (MSVC 19.51.36260.0). Headers changed:
`core/error.h`, `model/entity.h` (`references_unowned`), `model/model.h`, `schema/manage.h`, `schema/migrate.h`
(`MigrateOptions::accept_changed`); none added or removed (only `sqlite.h` is not copied).

- **Per-id accept** (rc.27, SCH-0062): `MigrateOptions::accept_changed`, a list of migration ids, for one run and the first
  pass only. Ours: `side_options::accept_changed_migrations`, `--accept-changed-migration <id>` (repeatable), DEV only;
  `ensure.cpp` hands each schema only the ids its own listing holds, since Schemata refuses an id the schema lacks
  (also refused: never run, unchanged, or partial). Replaces the all-or-nothing `allow_changed` route (HB-0879).
- **A new CHECKed column with a numeric default** applies in one ensure (rc.26 SCH-0058 unquoted, rc.27 SCH-0063 quoted
  such as `'0'`): no `--allow-destructive-schema` for it any more.
- **Renaming a key column with a CHECK** works on MySQL (rc.27 SCH-0061); **unowned keys** (rc.25) unused here.
- **ABI**: `sizeof(MigrateOptions)` and `StartupOptions` grew - rebuild everything linking Schemata.

## what rc.24 changes for us (SCH-0051; HB-0635)

- **Joins by name** (R49): `JoinSpec` of two `JoinTable{target, table, columns, alias}` sides, `JoinOn` equalities,
  inner or left, read through `select_rows()` / `for_each_row()` - schema-targeted per side, so our run-time models and
  qualified tables can use them. Ours: `database::select_rows(const join_spec&, const where&, int limit)`.
- **Left join**: a right-side condition in the read's filter is a WHERE and drops unmatched left rows; it goes in
  `JoinSpec::on_filter` (ours `join_spec::on_filter`).
- **ABI**: additive only.

## what rc.23 changes for us (SCH-0044, SCH-0046, SCH-0048, SCH-0049; HB-0624)

- **Startup is one `migrate_and_ensure()` call** (R46): `src/schema/ensure.cpp` passes `StartupOptions` and writes the
  environment stamp in `before_seed`, which runs after the schema and `after_columns` passes, before `after_schema`,
  outside a transaction. Our own phased order and post-seed pass are gone.
- **`-- phase: after_columns`** is a phase line (SCH-0044): a backfill between a new column and the CHECK or key it
  must satisfy. Our loader accepts it; a hot apply (`apply_pending_data_migrations`) leaves it to a restart.
- **Limited delete** (R47): `delete_rows(..., DeleteLimit{n, order})`, our `database::remove(table, where, less_than,
  delete_batch)`.
- **Joins** (R48) are typed-entity only and name tables unqualified, so our run-time models cannot use them (R49 filed).
- **ABI**: `EnsureResult`, `StartupResult`, `SchemaOperation` changed layout - rebuild everything linking Schemata.
- The model fingerprint is unchanged (`hb_world` `b2375515efae888a` before and after).

## what rc.20 changes for us (SCH-0041, SCH-0042)

- **A column rename is declared in the model** (`renamed_from`, our `table_builder::renamed_from`): `ensure_schema()` runs
  `RENAME COLUMN` in place, not destructive; CHECKs, indexes and foreign keys follow. First use: `items.sell_price` ->
  `value` (HB-0521). Safe to leave declared after it has run.
- **ABI**: `Column` gained a member - rebuild everything linking Schemata.

## what rc.19 changes for us (SCH-0039)

- **A new foreign key into a table the same run creates is deferred** past the after_schema seed
  (`EnsureResult::deferred_foreign_keys`); one still orphaned after the seed is refused. Until rc.23
  `src/schema/ensure.cpp` ran the phases by hand around the stamp; since rc.23 `migrate_and_ensure()` runs the
  post-seed pass.
- **ABI**: `EnsureResult` and `SchemaOperation` changed layout - rebuild everything linking Schemata.

## the PDBs ship beside the archives (rc.17 on)

rc.17 names each archive's compiler PDB after it and writes it beside it, and Schemata's HOW_TO_VENDOR.md
asks a vendor to copy each `.pdb` into the directory of its `.lib`. The linker looks for it where the archive
was built and then beside the archive, so `schemata.props` needs nothing more: the library directory it adds
is the PDBs' directory too. That ends the old `LNK4099` and lets a Debug build step into Schemata. They are
tracked (`.gitignore` ignores only `bin/**/*.pdb`): 16.5 MB together at rc.17 (7.2 + 1.2 Debug, 6.9 + 1.2
Release), against 58.4 MB taken off the four archives (148.8 MB at rc.16, 90.4 MB at rc.17; Debug
`sch_cored.lib` 99.1 -> 53.5 MB, built `/Ob1` with `SCHEMATA_DEBUG_INLINE` left ON, its default).
To break inside Schemata's lambdas or in-class members, rebuild locally with `-D SCHEMATA_DEBUG_INLINE=OFF`.

The session that runs `ensure_schema()` / `verify_schema()` needs CREATE TEMPORARY TABLES and must not be in
a READ ONLY transaction (rc.17 prints some CHECKs on a temporary table; without it, false drift).
