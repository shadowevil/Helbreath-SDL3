# R52 - runtime aggregates (SUM / COUNT / MIN / MAX with GROUP BY) over a qualified table

From Helbreath HB-0887 (stack ledger audit). Priority: low. Not filed; the user forwards it.

## Our usage

- Models built at runtime with `Model::add_table` (no entity types), one `migrate_and_ensure()` per schema.
- Tables qualified by schema (`hb_player`.`stack_balances`).
- Reads go through the runtime row API (`query/rows.h`: `select_rows`, `for_each_row`, `count_rows`, `max_of`)
  with `RowFilter`. Vendored rc.27; MySQL 8.4.8.

## The gap

The runtime row API has `count_rows` and `max_of` and nothing else: no sum, no min, no grouping. The typed `Query`
has `sum`, `group_by` and `having` (documentation `04-data.js`, "Aggregates and grouping"), but only over entity
member pointers, which runtime models do not have. Also: the runtime row API has no page in `documentation/`; it was
read from source (`include/schemata/query/rows.h`, rc.27).

Our need: a server-wide audit that compares, per item type and holder kind, `SUM(quantity)` of a balance table
against the minted and destroyed totals. Per the Helbreath rule, we do not sum in our own code to get past the gap;
the audit waits for this requirement.

## Evidence (raw MySQL 8.4, measured)

Throwaway player schema, 200,000 rows over 162 types, 5 runs, median, minus a 62 ms process + connect baseline:

| Query | Time |
|---|---|
| `SUM(quantity) GROUP BY item_id, holder_kind`, optimizer's plan (secondary index + clustered lookups) | ~800 ms |
| Same, `IGNORE INDEX` (primary-key scan) | ~225 ms |
| Read all 200,000 rows to the client | ~258 ms |

At this size the aggregate saves the transfer, not the scan, and the plan choice matters more than the aggregate
(3x). The ask is for capability and one source of truth, not raw speed.

## Ask

`aggregate_rows(connection, model, table, group_columns, aggregates{sum|count|min|max, column}, filter, target)`
returning a `RowSet` whose cells are the group columns then the aggregates, typed from the model; an integer `SUM`
reads as int64 (MySQL returns DECIMAL). Same ONLY_FULL_GROUP_BY refusal as the typed API (a non-grouped, non-
aggregated column is refused before SQL).

## Acceptance

- A runtime `add_table` model on a qualified table: `SUM(quantity)` grouped by two columns, with a `RowFilter`, returns
  one row per group with the sum as int64, matching raw MySQL.
- An ungrouped bare column is refused with a named error, no SQL sent.
- Documented with the rest of the runtime row API.

## Our side meanwhile

The audit (boot and every 15 minutes) is not built. The per-move ledger ships without it. Once shipped, our facade
adds `select_grouped(table, group_columns, aggregates, where)` composing it, and nothing else.
