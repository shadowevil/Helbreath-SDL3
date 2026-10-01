# gamedata data migrations

Deliberately empty, and the directory exists so it stays that way visibly.

The `gamedata` schema holds nothing but runtime state: live creature instances, the sky, the world clock,
items lying on the ground, a shop's buy-back list. Every row of it is produced by a running world
and can be regenerated from `world`'s spawn definitions, so **there is no seed and there never
will be** - a fresh `gamedata` schema is an empty one, and the world refills it on the next boot.

The schema is code: `src/schema/models/gamedata_model.cpp` (the `hb_schema` library). The WORLD
server builds and heals the schema against that model before it looks in here, once the login server has
built `player`. Every reference out of it is a real cross-schema foreign key into `world` or `player`
since P4. A model change may be deployed by dropping the schema and letting it be built fresh (user
rule, 2026-09-16) - a rebuild would keep old values under new meanings.

What WOULD go in here is a migration a schema differ cannot work out on its own - a backfill after a
column changes meaning, a rename, a one-off correction to existing rows. Name it
`NNNN_<snake_case_description>.sql` with the next unused number, give it a `-- release:` header line,
and never edit or delete it once it has shipped (`.claude/docs/team_workflow.md`, migration
authoring).

The `.sql` files in the directory ABOVE this one are the retired legacy chain. They are history:
never replayed, never edited, never deleted.
