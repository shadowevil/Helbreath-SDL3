# world.db data migrations

`world.db` is the one database of the three that ships CONTENT - creatures, spells, maps, items, the
dialogue tree, the localization strings - so it is the one with a seed. It is also the one database
whose rows must survive every change (user rule, 2026-09-16); `player.db` and `gamedata.db` are
rebuilt from their models instead.

The schema is not in here. It is code (`src/shared/db/models/world_model.cpp`), and `database::open`
builds and heals the file against that model before anything in this directory runs.

## The seed is a baseline

| File | What it is |
| --- | --- |
| `0001_seed_world_content.sql` | The first seed, `INSERT OR REPLACE`. Superseded by 0002; kept as history. |
| `0002_seed_world_content.sql` | The current **baseline**: every row of all 26 content tables, in the 2026-09-16 shape. |

A seed is **generated, not hand-written**, from the live database:

```
python src/tools/scripts/extract_world_seed.py --out stage/server/db/world/data/NNNN_<name>.sql
```

Change the LIVE database and re-extract. Hand-editing a seed works exactly until the next extraction
reverts it.

**A baseline states the whole content.** Its header carries a line reading exactly `-- baseline`, and
it is written **delete-first**: every content table is emptied, children first, then refilled,
parents first, with every id written out - so an id another database points at is never lost, and a
row removed from the live database is removed by the seed too.

**`database::open` runs only the newest baseline and whatever follows it.** Every older file stays on
disk, untouched, and is never run again:

- a **fresh** database runs the newest baseline alone;
- a database that already ran older files runs the baseline next, which replaces their rows.

Its header also records `-- content sha256:`, the content hash of the database it was extracted from.
`extract_world_seed.py --db <file> --hash` prints the same hash for any world.db, old shape or new,
so "has the live content changed since this seed was taken?" is one command.

## Append-only applies to the seed too

Schemata records a checksum of every migration's statements and refuses one whose bytes have changed
since it ran, so rewriting a seed that has already been applied does not update anybody - it stops
every database that ran it from opening. So the script has no default output file and refuses to
overwrite an existing one: pass `--replace` only while that file has not been applied anywhere, and
`--out` with the next unused number once it has.

A migration here is `NNNN_<snake_case_description>.sql` with the next unused number and a
`-- release:` header line, and is never edited or deleted once it has shipped
(`.claude/docs/team_workflow.md`, migration authoring).

## Changing the shape of a seeded table

A model change to a table the seed fills - a column renamed, retyped, split or dropped, a value that
changes meaning - lands as ONE change set with all four of these, in this order:

1. **The model** (`world_model.cpp`). Anything destructive - a dropped column, a rebuild, a new CHECK
   the old rows might break - is refused on an ordinary boot; the world server applies it only under
   the DEV-only destructive opt-in, which backs the file up first (`database.h`,
   `schema_change_policy`).
2. **An adapter in `extract_world_seed.py`** mapping an old-shape row into the new shape, and passing
   a new-shape row through. It is what carries the rows across: the schema pass keeps what it can,
   and the next step rewrites every row in the new shape. A value the adapter cannot place stops the
   extraction - it is never guessed.
3. **A new baseline**, extracted through that adapter from a copy of the live database, under the next
   unused number.
4. **Proof on a copy** before it touches the real file: open the copy with the opt-in, then compare
   `--hash` before and after, `PRAGMA foreign_key_check` and `PRAGMA quick_check`, and confirm a second
   ordinary open applies nothing.

The mapping for the 2026-09-16 standards was `npc_offerings.ref_id` into `talk_node_id` / `shop_id` /
`spell_shop_id` by `kind`, and `status_effects.display_id` `''` into NULL.

The `.sql` files in the directory ABOVE this one are the retired legacy chain, 118 of them. They are
history: never replayed, never edited, never deleted.
