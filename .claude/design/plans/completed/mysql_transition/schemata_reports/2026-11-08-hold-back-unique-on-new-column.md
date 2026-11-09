# R53 - hold back a UNIQUE index on a column the same run adds, until after the after_columns migrations

From Helbreath HB-0898 (item uiid split). Priority: medium. Not filed; the user forwards it.

## Our usage

- Models are built at runtime with `Model::add_table` (no entity types), with one `migrate_and_ensure()` per schema.
- Tables are qualified by schema (`hb_player`.`item_provenance`); sessions stay on `information_schema`.
- Data migrations use `-- phase: after_columns` (SCH-0044, rc.21), run by `migrate_and_ensure`.
- Vendored rc.28; MySQL 8.4.

## The gap

A new NOT NULL column gets a backfill in an after_columns migration. `manage.cpp` already holds back a new column's
foreign keys and CHECKs until after that phase. It does not hold back a UNIQUE index on the new column. The index is
created in the first ensure, while every row still carries the default, so it fails.

Our model (`src/schema/models/player_model.cpp`, `item_provenance`):

```cpp
t.unsigned32("uiid").unique();           // new this run; backfilled by 0011 (after_columns): UPDATE ... SET uiid = id
t.table_check("ck_item_provenance_uiid_positive", "uiid >= 1");   // held back today, correctly
```

## Evidence (raw MySQL 8.4, measured on throwaway hb_verify_hb0898_* copies, Schemata's statement order read from source)

- UNIQUE created before the backfill: `ERROR 1062 Duplicate entry '0' for key 'item_provenance.UX_item_provenance_uiid'`.
- The same index created after the backfill: applies, with 264 rows and 0 duplicates.

## Ask

Treat a UNIQUE index (or `.unique()`) whose column is added in the same run like a new column's CHECK or key: hold it
back until after the after_columns migrations, then create it in the second ensure.

Acceptance: on `hb_player.item_provenance` with rows, one `migrate_and_ensure()` does all of the following:
- adds `uiid` INT UNSIGNED NOT NULL;
- runs an after_columns `UPDATE` that makes it distinct;
- creates `UX_item_provenance_uiid`.

The next run proposes nothing.

## Our side meanwhile

HB-0898 ships `uiid` with a plain index (no UNIQUE). Server writes keep it distinct (a single minting sequence plus a
persistent high-water mark). Making it UNIQUE waits for this release. The alternative, a second model change booted
separately, is the user's call. No Helbreath code re-implements the hold-back.
