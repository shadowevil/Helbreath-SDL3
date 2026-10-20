# gamedata data migrations

The `gamedata` schema holds runtime state: live creature instances, the sky, the world clock, items lying on the
ground, each shop's buy-back list. Almost every row is produced by a running world, so it carries only what must
exist before the first one is written, plus the occasional one-off reshape:

| file | what it does |
|---|---|
| `0001_town_treasuries.sql` | One city-tax treasury row per town, Aresden 3 and Elvine 4, at 0 gold (HB-0516). |
| `0002_buyback_per_shop.sql` | `-- phase: before_schema`: empties `buyback_history` before the schema pass adds its NOT NULL `shop_id` (user ruling: existing buy-backs are dropped; HB-0538). A fresh schema records it without running it. |

The schema is code: `src/schema/models/gamedata_model.cpp` (the `hb_schema` library). The WORLD
server builds and heals the schema against that model before it looks in here, once the login server has
built `player`. Every reference out of it is a real cross-schema foreign key into `world` or `player`
since P4. A model change may be deployed by dropping the schema and letting it be built fresh (user
rule, 2026-09-16) - a rebuild would keep old values under new meanings.

What WOULD go in here is a migration a schema differ cannot work out on its own - a backfill after a
column changes meaning, a rename, a one-off correction to existing rows. Name it
`NNNN_<snake_case_description>.sql` with the next unused number, give it a `-- release:` header line,
and never edit or delete it once it has shipped (`.claude/docs/team_workflow/6-migration-authoring.md`, migration
authoring).

The `.sql` files in the directory ABOVE this one are the retired legacy chain. They are history:
never replayed, never edited, never deleted.
