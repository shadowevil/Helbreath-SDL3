# team workflow, sect. 6 - migration authoring (SQL agent)

*Sidecar of `.claude/docs/team_workflow.md` (split 2026-10-20, HB-0701); formerly the section "Migration authoring (SQL agent)".*

Migrations are **append-only**. An existing file is never edited, renumbered or deleted - it may
already be applied to a live database. Mistakes are corrected by a new migration.

The SCHEMA is code: the models (`src/schema/models/` from P4 of the MySQL plan, `src/shared/db/models/` before
it) and Schemata build and heal it. The 139 legacy files `stage/server/db/<database>/NNNN_*.sql` are frozen and
never run. What is authored now is a DATA migration: `stage/server/db/<database>/data/NNNN_<snake_case_description>.sql`,
`NNNN` the next unused number in that directory, run from the newest `-- baseline` file onward and recorded in
Schemata's history table (`.claude/docs/versioning/database_versioning.md`). A file runs AFTER the schema pass
unless its header says `-- phase: before_schema` - the form for carrying an existing database's rows into the shape
the model is about to take. A seed holds data statements only, so MySQL runs it as one transaction.

**Tune on the live rows; write ONE migration at the end.** Append-only does NOT mean a migration per
tweak. While a number is still being decided - a mana cost, a radius, a range - change it directly in
the live database and iterate there; write the migration once the value is settled. The alternative
is thirty migrations whose only purpose is to arrive at the thirty-first, each one permanent and each
one a row in every database's history.

Two things that habit owes in return, because a live row is not a record:

- **Write the pending values down somewhere durable** - the effort's plan file is the natural home.
  A live row survives no rebuild, no wipe and no fresh clone, and "what were we going to seed?" is
  not a question the database can answer.
- **Say which values are live-only whenever you report them.** A number that exists as a live row and
  not in a migration will vanish the moment anyone rebuilds, and someone reading a changelog has no
  way to tell the two apart.

Every migration header must carry a release declaration naming the release it ships in:

```sql
-- release: 0.0.1-alpha
-- <why this change exists>
UPDATE creatures SET ...;
```

The release string is the hand-assigned `Major.Minor.Patch[-alpha|-beta]` from
`src/shared/util/version.h` at the time the migration is authored - not the Build ID, which
identifies a source state rather than a release (`.claude/docs/versioning/`). A migration with no
declaration still applies, but is recorded as `unspecified` and logged as a warning.

Every applied data migration is recorded by Schemata in the schema's own history table,
`__schemata_migrations`: the migration's id (the file stem), the release as its note, the SQL component's version string (release plus Build ID) as
`applied_by`, and a `content_hash` of the file's bytes - an applied file whose bytes later change is
refused, fatally. The SQLite-era `schema_migrations` table was retired 2026-09-30 (HB-0227); history is
`__schemata_migrations` alone, and the verify scripts assert the old table is absent. See `.claude/docs/versioning/database_versioning.md`.
