# Schemata report, 2026-11-03: renaming a column that is both in a foreign key and in a CHECK fails on MySQL (1846)

For the Schemata agent. From HB-0840 (item affixes, phase G), the sql agent. Draft requirement: **R51** (next free; R50
is the last in `schemata_requirements.md`).

## Our usage (as every R-number states it)

Models are built at runtime with `Model::add_table` (no entity types), one model per schema (`hb_world`, `hb_player`,
`hb_gamedata`, `hb_logistics`), on MySQL 8.4.8. Startup is one `migrate_and_ensure()` per owned schema
(`src/schema/ensure.cpp`), with `StartupOptions` (R46 / SCH-0046). Vendored release: `v0.1.0-rc.24` (`ea70255`). Source
read: `C:\Users\ShadowEvil\source\entityframeworkcpp` at `v0.1.0-rc.26-1-g9944ac0`, and the same code at the
`v0.1.0-rc.24` tag (`git show v0.1.0-rc.24:src/schema/differ.cpp`).

## What failed (measured)

The model renames one column of `hb_world.affixes` through our `table_builder::renamed_from` (`Column::renamed_from`).
Before the rename the live column is in a CHECK, a UNIQUE index and a foreign key:

```text
effect_id BIGINT NOT NULL
CONSTRAINT CK_affixes_effect_id CHECK (effect_id >= 1)
UNIQUE INDEX UX_affixes_effect_id (effect_id)
CONSTRAINT FK_affixes_item_effects_effect_id FOREIGN KEY (effect_id) REFERENCES item_effects (id)   -- ON DELETE NO ACTION
```

The model declares `effect_id1` with `.unique().check("effect_id1 >= 1").renamed_from("effect_id")` and the same key. The
DEV boot refused the schema (`bin/server/worldserver.log`, 2026-11-03 15:19:29):

```text
hb_world: schema refused: schemata: executing 'ALTER TABLE affixes DROP CHECK CK_affixes_effect_id, RENAME COLUMN
effect_id TO effect_id1, RENAME INDEX UX_affixes_effect_id TO UX_affixes_effect_id1, ADD CONSTRAINT CK_affixes_effect_id1
CHECK ((effect_id1 >= 1))': ALGORITHM=COPY is not supported. Reason: Columns participating in a foreign key are renamed.
Try ALGORITHM=INPLACE. (mysql 1846)
```

At that moment `affixes` held 0 rows: a `before_schema` data migration had just emptied it. So the failure does not
depend on the rows. Our earlier renames worked because none of them renamed a column that was in both a CHECK and a key:
`items.recolor` -> `is_dyable`, for example, had a CHECK (`recolor IN (0, 1)`) and no key. Schemata's tests
(`tests/schema_roundtrip.h`, `RnBefore` / `RnAfter`, around line 2630) cover a key column renamed (`parent_id` ->
`owner_id`, no CHECK) and a CHECKed column renamed (`sell_price` -> `value`, no key), never both on one column.

## Raw MySQL, same work (measured 2026-11-03, MySQL 8.4.8)

All in a throwaway schema `hb_verify_sql_r51` (dropped afterwards), with `item_effects (id)` holding 3 rows, an
`affixes` copy holding 3 rows, and the CHECK, UNIQUE index and FK as above.

| step | result |
|---|---|
| A. Schemata's statement verbatim: `DROP CHECK ..., RENAME COLUMN ..., RENAME INDEX ..., ADD CONSTRAINT ... CHECK (...)` | `ERROR 1846: ALGORITHM=COPY is not supported. Reason: Columns participating in a foreign key are renamed.` |
| B1. `DROP CHECK CK_affixes_effect_id` alone | accepted |
| B2. `RENAME COLUMN effect_id TO effect_id1, RENAME INDEX ... TO UX_affixes_effect_id1, ALGORITHM=INPLACE` | accepted |
| B3. `ADD CONSTRAINT CK_affixes_effect_id1 CHECK ((effect_id1 >= 1))` alone | accepted. All 3 rows kept (99, 100, 101); the CHECK, the UNIQUE index renamed and the FK now on `effect_id1` |
| C. A key column with no CHECK: `RENAME COLUMN ..., ADD CONSTRAINT ... CHECK (...)` | `ERROR 1846`, the same |
| D. A CHECKed column with no key: `DROP CHECK, RENAME COLUMN, ADD CONSTRAINT ... CHECK` | accepted |
| E. `DROP CHECK + RENAME COLUMN + RENAME INDEX` in one statement, `ALGORITHM=INPLACE` | accepted, rows kept |
| F. `ADD CONSTRAINT ... CHECK (...)`, `ALGORITHM=INPLACE` | `ERROR 1845: ALGORITHM=INPLACE is not supported for this operation. Try ALGORITHM=COPY.` |

So MySQL can do the change, only not as one statement. The clean split is E then B3: two statements, rows kept.

## Cause (from the source)

`src/schema/differ.cpp`, `with_renamed_columns()` (line 5528 at rc.26, 5472 at rc.24). On the MySQL family it drops
the CHECKs naming the column first, because MySQL refuses to rename a column a CHECK uses (3959). It then folds
everything into ONE ALTER (line 5675 at rc.26, 5619 at rc.24):

```cpp
// One ALTER on the MySQL family: the CHECKs come off, the
// column and its indexes are renamed and the CHECKs go back in
// a single statement, which both servers apply whole or not at
// all. ...
combined += clause(alter);
for (const auto& [name, expression] : checks_back) {
    combined += ", " + clause(add_check_sql(live.name, name, expression, dialect));
}
```

On MySQL 8.4, `ADD CONSTRAINT ... CHECK` can only run as `ALGORITHM=COPY` (F), and renaming a column in a foreign key
cannot run as COPY (A, C). When the renamed column is in a foreign key and has a CHECK, the single statement asks for both,
and the server refuses it with 1846. The code is unchanged between rc.24 and rc.26: rc.25 and rc.26 touched
`arriving_value` and the unowned keys, not the rename.

## Ask (R51)

In `with_renamed_columns()`, on the MySQL family, when the renamed column is in a foreign key (a key of this table or
one referencing it, `live.foreign_keys` / `live.referenced_from`), and CHECKs come off and go back, split the operation
into two statements:

1. `DROP CHECK ...` for each check, then `RENAME COLUMN`, then the `RENAME INDEX` clauses, all in one ALTER. This runs in
   place (E).
2. `ADD CONSTRAINT ... CHECK` for each check put back (B3).

Keep the single ALTER where no key holds the column (D), and keep it on MariaDB if it accepts the single statement.
Between the two statements the table is briefly without those CHECKs. A failure there should be reported as the
operation failing. It is healable: the next `ensure_schema()` sees the model's CHECKs missing and adds them, probing the
rows as any new CHECK is probed.

**Acceptance.** Take a table with rows on MySQL 8.4, with a column that has a CHECK, a UNIQUE index and a foreign key
(ON DELETE NO ACTION). A model that renames it with `renamed_from` and keeps the CHECK, index and key applies in ONE
`ensure_schema()`, with no `allow_destructive`. Afterwards:
- every row is kept;
- the CHECK is under the model's name;
- the index is renamed;
- the key is on the new column;
- the run after that proposes nothing.

The same model with no foreign key behaves as today.

**Severity.** Medium to high for us right now: DEV is down. The refused boot applied our `before_schema` migration
(which emptied `affixes`), then the schema pass failed. HB-0840 phase G waits on either this fix or a user decision
(options below).

## Options put to the user (the PM decides; nothing is applied)

- **A. Wait for R51** to ship in a Schemata release, vendor it (we are on rc.24; rc.26 also carries R50), then boot.
  The model and migrations stay as written. DEV stays down until then.
- **B. Drop and add instead of renaming, under the DEV destructive opt-in.** Remove `renamed_from("effect_id")` from the
  model: `effect_id` is dropped and `effect_id1` added. `affixes` has 0 rows on DEV right now (0196 ran), so nothing is
  lost. The model then states what it really wants, and it is a supported path, not a workaround. Dropping a column is
  destructive, so the boot needs the DEV-only `--allow-destructive-schema` opt-in (as 0007 did), whose `__pd_` copy is
  taken first. No other database holds `affixes` rows (DEV is the only environment), and a fresh schema builds
  `effect_id1` directly. The server code is unchanged (it already reads `effect_id1`).
- **C. Keep the column name `effect_id`** (no rename) and add `effect_id2..4` beside it. No destructive step and no
  Schemata change, but the column names break the effect_id1..4 pattern (`items.effect_id1..4`), the contract (G.8)
  changes, and the server's read changes. It avoids the gap rather than fixing it, so it may count as a workaround under
  the user's rule.
- **D. Run the split DDL by hand on DEV** (E then B3 above). This is a workaround under the user's rule (re-implementing
  Schemata's step outside it), so it is listed for completeness, not proposed.
