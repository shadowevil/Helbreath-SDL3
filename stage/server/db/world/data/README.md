# world data migrations

The `world` schema (MySQL `hb_world` since P4 of the MySQL plan, in every channel; `world.db` on SQLite
before it) is the one of the three that ships CONTENT - creatures, spells, maps, items, the dialogue tree, the
localization strings - so it is the one with a seed. It is also the one whose rows must survive every
change (user rule, 2026-09-16); `player` and `gamedata` are rebuilt from their models instead.

The schema is not in here. It is code (`src/schema/models/world_model.cpp`, in the `hb_schema`
library), and the world server's ensure pipeline builds and heals the schema against that model before
anything in this directory runs (a file may ask to run before the schema pass instead with a
`-- phase: before_schema` header line).

## The seed is a baseline

| File | What it is |
| --- | --- |
| `0001_seed_world_content.sql` | The first seed, `INSERT OR REPLACE`. Superseded by 0002; kept as history. |
| `0002_seed_world_content.sql` | Baseline in the 2026-09-16 shape, maps referenced by name. Superseded by 0003; kept as history. |
| `0003_seed_world_content.sql` | SQLite baseline, map references as ids (P1, 2026-09-29), delete-first. Superseded by 0004; kept as history. |
| `0004_seed_world_content.sql` | The first MySQL baseline: every row of all 26 content tables in the MERGE form (P4, 2026-09-29). Superseded by 0005; kept as history. |
| `0005_seed_world_content.sql` | The current **baseline**: 0004's content with 11 rows corrected (HB-0152, 2026-09-30), below. |

**What 0005 changed** (HB-0152): ten teleports and one start point aimed at tiles the server refuses
(`map_service::resolve_spawn`: out of bounds or blocked), all three inherited from the 1999 map
configs. Each now aims at the nearest tile to the old target whose eight neighbours are all passable
and none of which is a teleport tile, read from the `.map` files:

| Rows | Was | Now |
| --- | --- | --- |
| `map_teleports` 575-580, hrampart -> godh | (455,204), outside the 250x250 map | (217,177), beside godh's own door back at (213-215,179) |
| `map_teleports` 677-680, middled1n -> aresden | (257,168), blocked | (254,172) |
| `map_spawn_points` 23, btfield's only start point | (264,260), blocked | (262,262) |

It was extracted from a copy of `hb_world` holding those three UPDATEs, not from the live schema: an
existing `hb_world` gets the rows when the baseline runs.

A seed is **generated, not hand-written**, from the live database:

```
python src/tools/scripts/extract_world_seed.py --mysql hb_world --out stage/server/db/world/data/NNNN_<name>.sql
```

Change the LIVE database and re-extract. Hand-editing a seed works exactly until the next extraction
reverts it.

**A baseline states the whole content.** Its header carries a line reading exactly `-- baseline`. On
MySQL it is written in the **merge** form: the tables nothing points at are emptied, every stated row is
merged parents first (`INSERT ... AS new ON DUPLICATE KEY UPDATE`), and every row no longer stated is
deleted children first - so an id another schema points at is never lost, a row removed from the
content is removed by the seed too, and a delete a player's row still blocks fails loudly. It holds
DATA statements only (no SET, no DDL, no `/*! */`), which is what lets MySQL run it as ONE transaction:
a seed that fails partway leaves none of its rows.

**Only the newest baseline and whatever follows it are handed to the migration runner.** Every older
file stays on disk, untouched (its header is still read, for the lint), and is never run again:

- a **fresh** database runs the newest baseline alone;
- a database that already ran older files runs the baseline next, which replaces their rows.

Its header also records `-- content sha256:`, the content hash of the database it was extracted from.
`extract_world_seed.py --mysql <schema> --hash` prints the same hash for any schema holding that content,
so "has the live content changed since this seed was taken?" is one command (the script reads MySQL
only since P6; the SQLite reader is gone). A seed extracted after
the integer-key reshape also records `-- content sha256 (name form):`, the same content with every map
id written back as its name (`--hash-names`): it equals the old shape's `--hash`, which is how the
reshape was proven to keep every row.

## Append-only applies to the seed too

Schemata records a checksum of every migration - on MySQL the FNV-1a hash of the file's BYTES - and
refuses one that has changed since it ran, a comment-only edit included, so rewriting a seed that has
already been applied does not update anybody - it stops every server that ran it from starting. So the script has no default output file and refuses to
overwrite an existing one: pass `--replace` only while that file has not been applied anywhere, and
`--out` with the next unused number once it has.

**A file is never deleted or renamed either, a superseded one included** (HB-0143, Schemata rc.15): a
recorded id that no file in this directory names is refused at boot, before anything runs. A fresh
database records only the newest baseline; dev has recorded 0004 and 0005, so both files must stay.

A migration here is `NNNN_<snake_case_description>.sql` with the next unused number and a
`-- release:` header line, and is never edited or deleted once it has shipped
(`.claude/docs/team_workflow.md`, migration authoring).

## Changing the shape of a seeded table

A model change to a table the seed fills - a column renamed, retyped, split or dropped, a value that
changes meaning - lands as ONE change set with all four of these, in this order:

1. **The model** (`world_model.cpp`). Anything destructive - a dropped column, a rebuild, a new CHECK
   the old rows might break - is refused on an ordinary boot; the world server applies it only under
   the DEV-only destructive opt-in, which copies the schema to `<name>__pd_<UTC stamp>` first
   (`src/schema/schema.h`, `destructive_policy`).
2. **An adapter in `extract_world_seed.py`** mapping an old-shape row into the new shape, and passing
   a new-shape row through. It is what carries the rows across: the schema pass keeps what it can,
   and the next step rewrites every row in the new shape. A value the adapter cannot place stops the
   extraction - it is never guessed.
3. **A new baseline**, extracted through that adapter from a copy of the live database, under the next
   unused number.
4. **Proof on a copy** before it touches the real schema: ensure an `hb_verify_` copy with the opt-in, then
   compare `--hash` before and after, and confirm a second ordinary boot applies nothing.

The mapping for the 2026-09-16 standards was `npc_offerings.ref_id` into `talk_node_id` / `shop_id` /
`spell_shop_id` by `kind`, and `status_effects.display_id` `''` into NULL.

The mapping for the integer-key reshape (MySQL plan phase P1, 2026-09-29) was `gameobjects.map`,
`map_teleports.source_map` and `map_teleports.dest_map` - map NAMES - into `map_id`, `source_map_id`
and `dest_map_id`, each a real `ON DELETE CASCADE` key into `maps(id)`, through `maps.internal_name`.
It also found the limit of step 2 on SQLite: the schema pass ran before the data migrations and could not
add a NOT NULL column with no default to a table holding rows, so P1 carried that one offline with a
script, since deleted.

**From P4 on there is no offline step.** The supported path is a data migration whose header carries
`-- phase: before_schema`: it runs on the live rows BEFORE the schema pass, so it can put them where the
new shape needs them - rewrite or remove the rows a new CHECK or a narrower type would refuse, or fill a
column from a join no differ could know (Schemata's own example, `schemata/schema/migrate.h`). On a
brand-new schema it is recorded without running. It holds data statements only, like every file here, so
a column the old shape does not have yet takes two model changes: add it nullable and fill it (an
after-schema data migration), then make it required and drop the old one under the opt-in.

**From P1 on, a map's or a spell's `id` is never reassigned to different content.** The `player` and
`gamedata` schemas point at those ids through real cross-schema keys since P4, and a key would hold
while a reused id silently re-pointed a saved character. `maps.internal_name` and `spells.spell_name` stay unique lookup
names, and no other table stores them.

The `.sql` files in the directory ABOVE this one are the retired legacy chain, 118 of them. They are
history: never replayed, never edited, never deleted.
