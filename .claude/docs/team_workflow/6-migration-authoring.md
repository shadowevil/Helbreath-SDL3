# team workflow, sect. 6 - migration authoring (SQL agent)

*Part of `.claude/docs/team_workflow.md` (the index).*

The authoring rules are `.claude/docs/versioning/database_versioning.md`, "Authoring a data migration": migrations are
**append-only** (an applied file whose bytes change is refused at boot; correct a mistake with a new migration), the
schema is code and only DATA migrations are authored (`stage/server/db/<database>/data/NNNN_<snake_case_description>.sql`),
the `-- release:` header (the hand-assigned release from `version.h`, never the Build ID) and the
`__schemata_migrations` history. What this sidecar adds is how to work:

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

Every migration header carries its `-- release: <Major.Minor.Patch[-stage]>` line (format and the `unspecified`
warning: `database_versioning.md`).
