# logistics data migrations

The `logistics` schema (`hb_logistics`) holds the servers' own records, apart from the game's state. Today that is
`chat_messages` (HB-0562): every delivered chat line (say, faction, whisper), tagged with its channel and carrying the
speaker's and, for a whisper, the recipient's account and character NAMES. Retention is 7 days: the world server deletes
older rows at boot and hourly, in batches. Every row is produced by a running world, so no migration carries seed data.

The schema is code: `src/schema/models/logistics_model.cpp` (the `hb_schema` library). The WORLD server builds and
heals it after `gamedata`; the login server waits for it. It holds no foreign key into another schema, so a line outlives
the character and account it names. It is disposable: dropping it and letting the servers rebuild it loses only history.

What WOULD go in here is a migration a schema differ cannot work out on its own - a backfill after a column changes
meaning, a rename. Name it `NNNN_<snake_case_description>.sql` with the next unused number, give it a `-- release:`
header line, and never edit or delete it once it has shipped (`.claude/docs/team_workflow/6-migration-authoring.md`, migration authoring).
