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
| `0005_seed_world_content.sql` | Baseline: 0004's content with 11 rows corrected (HB-0152, 2026-09-30), below. Superseded by 0006; kept as history. |
| `0006_seed_world_content.sql` | Baseline: 0005's content with the object placements split into the `gameobjects` catalog and `gameobject_spawns` (HB-0321, 2026-10-03), below. Superseded by 0008; kept as history. |
| `0007_empty_placements_for_the_catalog.sql` | `-- phase: before_schema`: empties the old `gameobjects` placements so the schema pass can reshape it into the catalog (HB-0321). Superseded by 0008; kept as history. |
| `0008_seed_world_content.sql` | The current **baseline**: 0006's content without the catalog's dropped `footprint_reviewed` column (HB-0321, 2026-10-03), below. |
| `0009_mailbox_interactions.sql` | The two mailbox types' use rules and dialog, and a placed pair on map 1 (HB-0326, 2026-10-03), below. |
| `0010_object_footprints.sql` | The blocked tiles of every object type, generated from the footprint editor's JSON (HB-0321, 2026-10-03), below. |
| `0011_object_footprints.sql` | The same table re-exported with the anchor rule: 86 prop types gain their anchor tile (HB-0337, 2026-10-03), below. |
| `0012_object_footprints.sql` | The same table re-exported with the two mailbox types blocking their own tile (HB-0326, 2026-10-04), below. |
| `0013_object_footprints.sql` | The same table re-exported with the user's hand review in the footprint editor (HB-0321, 2026-10-04), below. |
| `0014_long_bow_and_arrow.sql` | The first ranged weapon and its ammunition: Long Bow (item 17) and Arrow (item 18), and the new `items.ammo_type` column (HB-0375, 2026-10-06), below. |
| `0015_bow_and_arrow_in_the_blacksmith.sql` | The Long Bow and the Arrow go on sale at the blacksmith: two `shop_items` rows on `tom_smithy` (HB-0375, 2026-10-06), below. |
| `0016_arrow_protection_text_with_bows.sql` | The two Arrow Protection descriptions stop saying no bow exists: two `localization` UPDATEs, with an `{arrow_protection_pct}` token (HB-0375, 2026-10-06), below. |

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

**What 0006 and 0007 changed** (HB-0321): `gameobjects` was the placements table (`id, object_id, map_id,
x_pos, y_pos`). It is now the object CATALOG, one row per object type (`id, display_id, category`; `display_id` is the
client art id the server streams, and is NOT unique - variants share art and differ in footprint or
category; `category` is `gameobject_category` in `src/shared/game/gameobject.h`). 0006 also stated a
`footprint_reviewed` column and a unique `display_id`; both were retired the same day (0008, below). The placements are `gameobject_spawns`
(`gameobject_id` -> `gameobjects.id`, NO ACTION), and `gameobject_footprints(gameobject_id, dx, dy)` holds
each type's blocked tiles (empty for now). 0006 states 1,032 catalog rows - display ids 1..1030 from the
gitignored `object_registry.json`, plus the mailbox pair 1031/1032 - numbered 1..1032 in (category,
display_id) order, so a catalog id never equals its display id by accident; and the same 50,794 placements
0005 stated, keyed by catalog id. It was extracted from the live `hb_world` (old shape) through the
extractor's split, with `--exclude-rows gameobject_spawns=53127,53128`: the two mailbox placements there are
a preview the user has not accepted. Every other table is byte-identical to 0005.

Schemata cannot rename a table in the model, so the old table is reshaped in place, and that needs it
empty: 0007 (before the schema pass) deletes the placements, the schema pass reshapes it under the DEV
`--allow-destructive-schema` opt-in, and 0006 (after it) states them again. 0007 is numbered AFTER the
baseline on purpose - a file before the newest baseline is superseded and never runs. Take a
`db_snapshot.ps1` snapshot of `hb_world` before that boot: the opt-in's `__pd_` copy is taken after 0007
has run (HB-0324). A boot WITHOUT the opt-in runs 0007 and then refuses the reshape, leaving no placements
until a boot with it.

**What 0008 changed** (HB-0321): the catalog lost `footprint_reviewed` (whether a type has a footprint is
a query on `gameobject_footprints`; the review state lives in the authoring tool's JSON) and
`UX_gameobjects_display_id` became the plain `idx_gameobjects_display_id`. It is a NEW BASELINE, not a plain
data migration, because a fresh schema runs only the newest baseline: 0006 names `footprint_reviewed` in
its catalog INSERT, which the new shape refuses. Extracted from the live `hb_world` after 0006 + 0007 ran
there (no rows left out); every row is 0006's. On an existing schema the drop is destructive, so it needs
the DEV `--allow-destructive-schema` boot (an ordinary boot refuses it by name and writes nothing), and
then 0008 runs as a merge.

**What 0009 added** (HB-0326): the first usable objects. `gameobject_use_rules` (one row per usable catalog
type: `use_range` in Chebyshev tiles 1..`gameobject_use_range_max`, `cooldown_seconds`, `min_level`, a player
`faction` or NULL for any, a `required_item_id` or NULL) and `gameobject_dialog` (the window a usable type
opens, keyed on its use rules so a dialog cannot exist without them; `dialog_id` is `gameobject_dialog_kind`
in `src/shared/game/gameobject.h`). Rows for the mailbox types 607 (display 1031) and 608 (display 1032):
range 3, dialog 1 (mailbox); and two placements on map 1 at (132,38) and (136,38), ids 53129 and 53130 - the
HB-0321 preview's ids 53127 and 53128 are not reused. It is a plain data migration: the two tables are new,
so the schema pass adds them on an ordinary boot, and a fresh schema runs it after 0008.

**What 0010 added** (HB-0321): the rows of `gameobject_footprints` - 4,602 blocked tiles over 398 of the 1,032
catalog types (the other 634 entries are authored as blocking nothing and have no rows). The source is the footprint
editor's file `stage/server/db/world/authoring/object_footprints.json`
(`{"version":1,"objects":[{"gameobject_id","flags","reviewed","tiles":[[dx,dy],...]}]}`), and EVERY entry counts,
reviewed or not: the user applied the drafts. `gameobject_id` is the catalog id, `dx`/`dy` are offsets from a
placement; `flags` and `reviewed` are the editor's and are not stored. It is a plain data migration - the table
already exists - and it REPLACES the table: `DELETE FROM gameobject_footprints`, then the rows in primary-key order
(19 INSERTs), so the file alone decides what the table holds.

It is generated by `src/tools/scripts/gen_object_footprints_migration.py`, never by hand:

```
python src/tools/scripts/gen_object_footprints_migration.py --mysql <schema> --out stage/server/db/world/data/NNNN_object_footprints.sql
```

`--mysql` names a schema holding the content BEFORE the file (a fresh schema that ran the baseline and every file
up to the previous one); it is read only. The script checks that content against the previous file's own header
hash, swaps in the JSON's footprints, and writes the `-- release:` line and the `-- content sha256:` / name-form
lines for the result with the same code as `extract_world_seed.py --hash` (README rule, HB-0331). It refuses a
`gameobject_id` that is not a catalog row, an offset beyond the model's bound, a repeated tile, and an existing
`--out` (`--replace` only for a scratch copy). The same JSON and base content always give the same bytes.

**A later re-export is a NEW migration, never an edit of 0010**: export the editor's JSON again, run the script with
the next unused number against a schema at the previous file's content, and the new file replaces the whole table
again. A fresh schema then runs 0010 and the new file in order; an existing one runs only the new file.

**What 0011 changed** (HB-0337): the first re-export, by the rule above. Thin props whose art covers under 25% of
their tile had empty footprints, so the map cleanup left lamp posts and fence rails walk-through. The rule now adds
the anchor tile (0,0) to every non-decal object that the pre-strip maps blocked at every placement; applied to the
authored JSON, it added the anchor to 86 prop types (534 placements). 0011 is 0010 plus exactly those 86 rows: 4,688
rows, 4,602 + 86. It was generated against a copy of `hb_world` at 0010 with
`--note` lines carrying the why into the header. On a dev database at 0010 it runs as the next file on an ordinary
boot; a fresh schema runs 0008, 0009, 0010 and 0011. `--note <text>` (repeatable, one ASCII line) is how a re-export
states why it differs.

**What 0012 changed** (HB-0326): the second re-export. The two mailbox types (catalog 607 and 608) were authored with
footprint tile (0,0) so a mailbox blocks its own tile. 0012 is 0011 plus exactly those 2 rows: 4,690 rows. Generated
against a copy of `hb_world` at 0011 (its hash matched 0011's header), with `--note` carrying the why.

**What 0013 changed** (HB-0321): the third re-export, the user's hand review in the footprint editor: 117 entries
`reviewed`, 111 types changed, 4,690 -> 4,853 rows over 473 types (464 before). Generated against `hb_world` at 0012
(its hash matched 0012's header; read only), with `--note` carrying the why. It replaces the table like 0010-0012.

**What 0014 added** (HB-0375): the first ranged weapon. The model gains `items.ammo_type` (`game::ammo_type` in
`src/shared/game/item.h`: 0 none, 1 arrow; on a ranged weapon the ammunition it consumes, on an ammunition item the
kind it is), which the schema pass adds as NOT NULL DEFAULT 0, so every existing item reads 0. The file is a plain data
migration that states two items and their enUS localization: 17 `long_bow` (display 202, weapon, bow, two-handed, wood,
damage 1..7, durability 800, buy 200, sell 100) and 18 `arrow` (display 21, ammunition, arrow, wood, damage 1..4, stacks to
1000, buy 1, sell 0 - the shop pays `sell_price` x quantity, so 0 keeps a stack unsellable rather than worth 100,000 gold).
Proved on a restored copy of `hb_world` (its content hash matched 0013's header before the file ran).

**What 0015 added** (HB-0375): the Long Bow and the Arrow for sale at the blacksmith. Two `shop_items` rows on shop 2
(`tom_smithy`, Tom, whose stock was the dagger 201 and the wooden shield 202): 203 = item 17 (`sort_order` 2) and 204 =
item 18 (`sort_order` 3). A listing carries no price and no quantity: the price is the item's `buy_price` (200 for the
bow, 1 gold an arrow), and the quantity is not a column either. 0015's header sentence on the cap (the server-wide
`shop.max_buy_quantity`) is SUPERSEDED: that key is retired, and one Buy now takes up to the item's `max_stack` (one
unit for a non-stacking item such as the bow), clamped to the room left in the single bag stack per item id (HB-0376);
a full stack is refused with `inventory_full`. Proved on a restored copy of `hb_world` (its hash matched 0014's header before the file
ran, and the file's own header after), and by `world_boot_verify.ps1` on a fresh schema.

**What 0016 changed** (HB-0375): bows exist now, so the enUS text of `spell.arrow_protection.description` and `status_effect.arrow_protection.description` no longer says "No bow exists in this world yet". Two `localization` UPDATEs, no row added or removed. The text carries an `{arrow_protection_pct}` token rather than a number, because the protection value is data (`status_effect_damage_modifiers`); the client does not bind that token yet (`src/client/status_icon_bar.cpp:323`), so it shows raw until it does. Proved on a restored copy of `hb_world` (its hash matched 0015's header before the file ran), which also gave the file's own hash lines.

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

**A data migration after a baseline states the content hash after it** (HB-0331): its leading block carries
`-- content sha256:` (and the name form), measured with `--hash` / `--hash-names` on a fresh schema that ran
the baseline and every file up to it. `world_boot_verify.ps1` checks a fresh world against the newest file's
hash, and fails by name a file that states none - so add the line before the file is applied anywhere.

## Append-only applies to the seed too

Schemata records a checksum of every migration - on MySQL the FNV-1a hash of the file's BYTES - and
refuses one that has changed since it ran, a comment-only edit included, so rewriting a seed that has
already been applied does not update anybody - it stops every server that ran it from starting. So the script has no default output file and refuses to
overwrite an existing one: pass `--replace` only while that file has not been applied anywhere, and
`--out` with the next unused number once it has.

**A file is never deleted or renamed either, a superseded one included** (HB-0143, Schemata rc.15): a
recorded id that no file in this directory names is refused at boot, before anything runs. A fresh
database records only the newest baseline; dev has recorded 0004 to 0007, so every file must stay.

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
