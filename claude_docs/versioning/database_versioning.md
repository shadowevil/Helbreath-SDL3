# database versioning

How the versioning standard reaches the databases. The release rules
([`release_versioning.md`](release_versioning.md)) and Build ID rules
([`build_id.md`](build_id.md)) are unchanged here - this page says how a database records which
of them produced its current shape.

Applies to all three databases: `world`, `player` and `gamedata`. They version independently.

## Two numbers, again

A migration carries two versions, and they answer different questions - the same split as the
release version and the Build ID:

| | Where it comes from | What it means |
| --- | --- | --- |
| **Schema version** (`NNNN`) | the migration's filename prefix | the ORDER migrations apply in, and the database's current position in that order |
| **Release version** | the `-- release:` line in the migration | the SIGNIFICANCE of the change - which hand-assigned **SQL** release it shipped in |

Schema versions are per database and strictly sequential. Release versions repeat freely: a
release usually ships several migrations.

## Authoring a migration

Files live at `stage/server/db/<database>/NNNN_<snake_case_description>.sql`, `NNNN` being the
next unused number for that database. Every file declares its release in its header block:

```sql
-- release: 0.0.1-alpha
-- world.db schema v33: <why this change exists>
ALTER TABLE creatures ADD COLUMN ...;
```

- The release string is `sql_release` as currently assigned in `src/shared/util/version.h` - the
  SQL component's own version, not the client's or the server's, which move independently
  ([`release_versioning.md`](release_versioning.md)). It is not a Build ID: a Build ID names a
  source state, not a release, and never appears in tracked source.
- The declaration is read from the leading comment block - the first line that is neither blank
  nor a `--` comment ends the search.
- A missing or empty declaration is a **warning**, and the migration is recorded as
  `unspecified`. It is not fatal: a comment line is not a reason to refuse to start a server.

**Migrations are append-only.** Never edit, renumber or delete a file that already exists - it may
be applied to a live database, and the checksum check below will notice. Correct a mistake with a
new migration.

## The `schema_migrations` table

Every database carries this table. It is created by the migration runner itself
(`src/shared/db/database.cpp`), not by a migration of its own, because it has to exist before the
first migration can be recorded, in databases that are already at any version.

| Column | Meaning |
| --- | --- |
| `version` | the `NNNN` schema version, primary key |
| `release_version` | the declared release, or `unspecified` |
| `description` | the filename text after `NNNN_` |
| `checksum` | FNV-1a 64 of the file's bytes, 16 lowercase hex digits |
| `applied_at` | UTC `YYYY-MM-DD HH:MM:SS` |
| `applied_by_build` | the SQL component's full version string at application time, e.g. `0.0.1-alpha:DEV.40648+50811` - its Build ID half identifies the source state that ran it |
| `backfilled` | 1 when the row was reconstructed rather than written at application time |

`PRAGMA user_version` still holds the current schema version and still drives which migrations
are pending. The table is the history beside it, not a replacement for it.

The history row is written **inside the migration's own transaction**, so a database can never
be migrated but unrecorded, or recorded but not migrated.

Reading it from code: `database::migration_history()` returns the rows oldest first as
`applied_migration` values. Call sites never write to this table.

## Backfill

A database migrated before the table existed has a schema version but no history. On the next
open the runner reconstructs a row for every migration at or below the current version and sets
`backfilled = 1`.

Only the version, release, description and checksum are recoverable from the files. The timestamp
and build on a backfilled row are those of the open that reconstructed it, **not** of the original
application - which is exactly what the flag says. Treat a backfilled timestamp as unknown.

Backfill happens once, only when the table is empty and the schema version is above zero.

## Drift detection

On every open, each already-applied migration is re-hashed and compared with its recorded
checksum. A mismatch is logged as a warning naming both hashes: it means a migration was edited
after it ran, so the database no longer matches its own history.

This is deliberately a warning and not a refusal - the data is whatever the edited file did when
it ran, and refusing to start does not undo that. The fix is a new migration, never a further
edit.

A migration that is applied but has no history row is warned about the same way.

## Verifying

`src/tools/scripts/db_migrate_verify.ps1` stands up an isolated `player.db` under `build/dbtest`,
and checks: every migration applies, every file declares a release, the open line reports the
expected schema version and recorded count, the table's contents are complete and well-formed,
and - after dropping the table and booting again - that the history backfills without re-running
any migration. Expected values are derived from the migration files, never hardcoded.
