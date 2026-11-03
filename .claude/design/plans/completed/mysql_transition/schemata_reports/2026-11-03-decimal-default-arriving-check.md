# Schemata report, 2026-11-03: a new CHECK on a new DECIMAL column with a literal default is refused on a table with rows

For the Schemata agent. From HB-0840 (item affixes), the sql agent. Draft requirement: **R50** (next free; R49 is the
last in `schemata_requirements.md`).

## Our usage (as every R-number states it)

Models are built at runtime with `Model::add_table` (no entity types), one model per schema (`hb_world`, `hb_player`,
`hb_gamedata`, `hb_logistics`), on MySQL 8.4.8. Startup is one `migrate_and_ensure()` per owned schema
(`src/schema/ensure.cpp`), with `StartupOptions` (R46 / SCH-0046). Vendored release: `v0.1.0-rc.24` (`ea70255`). Source
read: `C:\Users\ShadowEvil\source\entityframeworkcpp` at `v0.1.0-rc.25-2-g668a2c2`; the rule below is the same at
rc.24 (`git show v0.1.0-rc.24:src/schema/differ.cpp`, line 972).

## What failed (measured)

The model adds one column to `hb_world.item_effects` (98 rows) and two CHECKs naming it:

```text
proc_chance DECIMAL(5,4) NOT NULL DEFAULT 1.0000
CHECK (proc_chance BETWEEN 0 AND 1)
CHECK (proc_chance = 1 OR trigger_type = 5)          -- ck_item_effects_proc_chance_on_attack
```

The first DEV boot refused the schema with nothing applied (`bin/server/worldserver.log`, 2026-11-03 11:53:47):

```text
hb_world: schema refused: schemata: refusing to apply 2 destructive operation(s); set DiffOptions::allow_destructive
for this call if that is intended: add CHECK (proc_chance BETWEEN 0 AND 1) to 'item_effects', on column 'proc_chance'
this run adds, which the rows already there take a value in that cannot be asked about beforehand -- 98 row(s) ...
```

and the same for `(proc_chance = 1 OR trigger_type = 5)`. The verify run (`world_self_test_verify.py`) passed because
its schema starts empty, so `rows_probe` counts 0 rows.

After the refusal, DEV was read back (read-only): the `__schemata_migrations` ledger ends at `0189_mailbox_use_range`
(0190 and 0191 unapplied), no `affix*` table exists, no `proc_chance` / `affix_id` / `affix_store_id` /
`is_value_optional` / `is_flag_only` column exists in `hb_world`, `hb_player` or `hb_gamedata`, and the
`item_effects` CHECKs are the pre-HB-0840 set.

## Raw MySQL, same work (measured 2026-11-03, MySQL 8.4.8)

On a throwaway `hb_verify_sqlproc_20261103_world` holding two `CREATE TABLE ... LIKE hb_world.item_effects` copies, each
with the 98 live rows (23 CHECKs carried over by LIKE):

| step | result |
|---|---|
| one `ALTER TABLE`: `ADD COLUMN proc_chance DECIMAL(5,4) NOT NULL DEFAULT 1.0000 AFTER value_max, ADD CONSTRAINT ... CHECK (proc_chance BETWEEN 0 AND 1), ADD CONSTRAINT ... CHECK (proc_chance = 1 OR trigger_type = 5)` | accepted; 98 rows, 98 at 1.0000 |
| the same as three `ALTER TABLE` statements (column, then each CHECK) | accepted; 98 rows, 98 at 1.0000 |
| then `UPDATE ... SET proc_chance = 0.5000 WHERE trigger_type <> 5 LIMIT 1` | `ERROR 3819: Check constraint '...proc_chance_on_attack' is violated` (the rule holds) |

The copy was dropped (`information_schema.schemata` count 0 afterwards). So MySQL accepts the change and every
existing row keeps both rules. The refusal is Schemata's, not the engine's.

## Cause (from the source)

`src/schema/differ.cpp`, `arriving_value(const Column&)` (lines 953-992 at rc.25+2): the value a column this run adds
gives the rows already there is known only for a nullable column with no default (NULL), or where the default is a
plain integer, `TRUE` or `FALSE` **on a column holding numbers as integers**:

```cpp
if (!is_integer(column.type) && column.type != ColumnType::boolean) {
    return std::nullopt;
}
```

A `ColumnType::decimal` (or `real`) column with the literal default `1.0000` returns `nullopt`, so the CHECK cannot be
put to the rows at the default ahead of the run (`arriving_words`, `rows_probe`). The CHECK counts as destructive and,
with rows present, is refused. The default is an exact literal in the column's own type; asking `(1.0000) BETWEEN 0 AND
1` and `(1.0000) = 1 OR trigger_type = 5` of the rows is the same probe the integer path already runs.

## The shipped path, and why it is not the fix asked for

SCH-0044 (`manage.h:111-139`, `differ.h:486-500`): under `DiffOptions::hold_back_for_backfill`, which
`migrate_and_ensure()` turns on when an `after_columns` migration is pending, the column goes in, the CHECK waits in
`EnsureResult::deferred_checks`, and the ensure after the `after_columns` pass adds it, probing the rows as any new
constraint is probed. It is documented, shipped, and we used it before (world `0119_item_effect_named_columns.sql`). It
works here. But it only applies when an `after_columns` file is pending, and this change has no rows to backfill: every
row already takes the right value from the default. Using it means writing a migration whose only job is to switch the
option on.

## Ask (R50)

`arriving_value` should also read a numeric literal default on a `decimal` (and `real`) column: digits with an
optional sign and one decimal point, within the column's precision and scale. Then a CHECK on a column this run adds
can be put to the rows at that default, as it already is for integers. The SQL for it is `arriving_sql`, which needs
nothing new on the MySQL family; on SQLite, the existing `CAST(... AS <type>)` applies.

**Acceptance.** A model adding `DECIMAL(5,4) NOT NULL DEFAULT 1.0000` plus `CHECK (c BETWEEN 0 AND 1)` and
`CHECK (c = 1 OR other = 5)` to a table with rows applies in ONE `ensure_schema()`, with no `allow_destructive` and no
`after_columns` file. The same model with `DEFAULT 2.0000` is refused as now, naming the rows that break it.

**Severity.** Low to medium. It blocks HB-0840 phase 1 (item affixes) unless the user takes the SCH-0044 path in the
meantime (a decision for the user; options below). Nothing else on our side is waiting on it.

## Options put to the user (the PM decides; nothing is applied)

- **A. The shipped staged add (SCH-0044).** Add a world data migration with `-- phase: after_columns` that states the
  value: `UPDATE item_effects SET proc_chance = 1.0000 WHERE proc_chance <> 1.0000;` (0 rows today). The CHECKs are held
  back, then added after it in the same boot. It is a documented library mechanism the project already uses (0119),
  but here it carries no real backfill.
- **B. Wait for R50** to ship in a Schemata release, then build HB-0840 unchanged. Phase 1 waits.
- **C. Model-only, a workaround under the user's rule unless the user rules otherwise.** Make `proc_chance` an
  integer column with an integer default (ten-thousandths, `DEFAULT 10000`, CHECK `BETWEEN 0 AND 10000`), which the
  integer path already proves. This changes the agreed type (F.9 says DECIMAL(5,4)) and the server's read.
- **D. Model-only, a workaround.** Drop the two CHECKs, or add them in a later release. This loses a database-held rule
  (`proc_chance` only below 1 on an on-attack row).
