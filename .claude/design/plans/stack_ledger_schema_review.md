# HB-0887 - sql review of the server's draft contract (`.claude/design/plans/stack_ledger_contract.md`)

Reviewer: sql agent, 2026-11-07, read-only. Verdict: **AGREE WITH CHANGES** (C1-C11). Schemata vendored: v0.1.0-rc.27.
Numbers are labelled measured (M), derived (D) or unverified (U).

## Changes

- **C1 (blocker) - the stackable list must be `max_stack <> 1`, not `max_stack > 1`.** M (hb_world, 2026-11-07): 139
  ids max_stack 1, 160 ids max_stack > 1, and **2 ids max_stack -1 (unlimited): 1 `gold` and 68
  `enemy_kill_token`**; 139 + 162 = all 301 items. `stack_cap()` maps -1 to `unlimited_stack_cap`, so
  `is_whole` is false for gold. A `> 1` list leaves gold out of the opening balances entirely. Stackable =
  `affix_id IS NULL AND item_id IN (<the 162 ids>)`, the exact complement of 0008's whole test.
- **C2 - `stack_balances.quantity` CHECK `> 0`, not `>= 0`.** D2 (absence = 0, removed at 0) is then held by the
  database: a stray 0 overwrite is refused instead of stored. Kinds 7/8 are cumulative and only ever > 0 too.
- **C3 - `stack_balances.item_id` gets `references_in("item_id", "world", "items", "id", cascade)`**, backed by the
  existing `idx_stack_balances_item (item_id, holder_kind)`. The identity is per type, so a type's whole ledger
  going with it keeps every other type's identity; held units already block the delete through
  `player_items` NO ACTION (R9 holds). Binding rule: cross-schema references are real keys. The forensic
  `stack_corrections.item_id` / `ledger_audits.item_id` stay keyless (they outlive the type: item_provenance precedent).
- **C4 - `stack_balances.updated_at` NULL = opening balance, never posted.** A migration then needs no
  `UNIX_TIMESTAMP()` (no precedent in any data migration) and NULL means unset.
- **C5 - `stack_balances` per-kind domain CHECKs:** `holder_kind BETWEEN 1 AND 8`, `holder_id >= 1`, and
  `ck_stack_balances_source` `holder_kind <> 7 OR holder_id BETWEEN 1 AND 17` and `ck_stack_balances_sink`
  `holder_kind <> 8 OR holder_id BETWEEN 1 AND 15` (widened later with
  `retire_check`, the npc_offerings precedent). Optional: `holder_kind <> 6 OR holder_id IN (<factions>)`.
- **C6 - `stack_corrections`:** `holder_kind BETWEEN 1 AND 6` (7/8 are never checked against a stack);
  `mode` becomes `is_enforced` with `.flag()` (the on/off-flag rule); `cause` CHECK `cause >= 1` (NULL = none);
  `ck_stack_corrections_character_has_account` `character_id IS NULL OR account_id IS NOT NULL` (MATCH SIMPLE would
  otherwise switch the composite key off for a character with no account); `ck_stack_corrections_mismatch`
  `check_point = 4 OR actual_quantity <> ledger_quantity`. FKs and indexes as drafted (item_quarantine precedent).
- **C7 - `flag_events.stack_correction_id` FK NO ACTION, not SET NULL.** Corrections are a log, never deleted
  (the connection_ledger precedent). That allows `ck_flag_events_subject` `(flag_kind = 2) = (stack_correction_id
  IS NOT NULL)` (a SET NULL key would break it, ER 3823). Note: `flag_events.account_id` is NOT NULL, so only a
  holder with an account (kinds 1, 2, 3, 5) can be flagged; ground / treasury corrections log only.
- **C8 - `ground_items.placed_by_character_id`: a real key**, `references_in(... "player", "characters", "id",
  set_null)` + `idx_ground_items_placed_by_character_id` (FK-index rule). SET NULL is safe here: no CHECK names it,
  and a deleted placer counting as "the game" is the right statistic. Placed right after `owner_protect_until`
  (the owner group ends there), not between `owner_character_id` and its protection.
- **C9 - `ledger_audits`:** `minted`, `destroyed`, `held` CHECK `>= 0`; `ck_ledger_audits_drift`
  `drift = minted - destroyed - held AND drift <> 0` (clean audits write nothing). Column order: id; item_id;
  minted, destroyed, held, drift; audited_at.
- **C10 - "a type with no kind 7 row opens silently" swallows a real mismatch.** A type nobody held at opening has
  no kind 7 row until its first legal posting, so units of it that appear WITHOUT a posting (the cheat case) would
  open silently. Key "new to the ledger" off a recorded content change (max_stack flipped since the world's last
  boot), not off row absence. Server side.
- **C11 - posting shape (R7, below):** one `upsert_many` of both sides when neither reaches 0.

## R8 - widening the `flag_kind` CHECK

Not destructive (Schemata rc.17 SCH-0033 and R35: a CHECK redefined under its name is replaced; the new rule is
asked of the rows, and none breaks `BETWEEN 1 AND 2`, so it is additive). Follow the repo's practice anyway:
`t.integer("flag_kind").check("flag_kind BETWEEN 1 AND 2")` + `t.retire_check("flag_kind = 1")`
(npc_offerings HB-0515..0645). The new nullable column, its key, index and `ck_flag_events_subject` are additive
(NULL is a known default to the probe, SCH-0058). Applies on an ordinary boot, no DEV opt-in. hb_player is
disposable regardless.

## `ground_items.placed_by_character_id` on an ordinary boot

Yes: a nullable column is additive, added in place `AFTER <the model column before it>` (rc.18 SCH-0034,
`ALGORITHM=INSTANT` probed on 8.4); its key over all-NULL rows has no orphan, so it is additive too. M: 0 ground rows
live. No migration (NULL is the truth for every existing pile: the placer is unknown).

## Player data migration 0009 - review

Number 0009 is free (M: `__schemata_migrations` holds 0001-0008). Default phase (after the schema pass, so the table
exists). Append-only (new file). Header `-- release: 0.4.5-alpha` matches `sql_release`. Idempotent with every
statement NOT EXISTS-guarded and the kind 7 opening last. Two corrections to the draft: C1 (gold), and the letter
balance must SUM attachments and `mail_letters.gold` into ONE row per (letter, item) - two separate guarded inserts
would let the second skip on the first's key and undercount a letter carrying gold both ways. Also guard
`character_id IS NOT NULL` on bag rows. M: 34 non-affixed rows over 33 (character, item) pairs at location 0/1 for
5 stackable ids sampled, so a second row exists and the SUM is needed; 0 storage rows; 5 letters, none with gold.

Draft (deliverable shape; the 162-id list is the `IN (...)` below, written out in full in the file):

```sql
-- release: 0.4.5-alpha
-- HB-0887 (stackable ledger): stack_balances arrives from the model (player_model.cpp, new and empty). Every
--   stackable unit already held by a player gets its opening balance, so the first posting finds one: bags (kind 1,
--   location 0 and 1, by character), storage (kind 2, location 2, by account) and letters (kind 3, attachments plus
--   mail_letters.gold, by letter), then the world source "opening" (kind 7, reason 1) = their sum per item. Stackable =
--   no affix and world items.max_stack <> 1 (-1 unlimited, gold included), the complement of 0008's whole test; the
--   162 ids are stated (as 0003, 0006, 0008): hb_world on 2026-11-07. updated_at NULL = an opening, never posted.
--   ground_items, buyback_history and town_treasuries live in hb_gamedata and open at world boot.
-- Re-running converges: a balance that already has its row is skipped.

INSERT INTO `stack_balances` (`holder_kind`, `holder_id`, `item_id`, `quantity`)
SELECT 1, pi.`character_id`, pi.`item_id`, SUM(pi.`quantity`)
FROM `player_items` pi
WHERE pi.`location` IN (0, 1) AND pi.`character_id` IS NOT NULL AND pi.`affix_id` IS NULL
	AND pi.`item_id` IN (1, 7, 9, 10, 41, ..., 286)
	AND NOT EXISTS (SELECT 1 FROM `stack_balances` b
		WHERE b.`holder_kind` = 1 AND b.`holder_id` = pi.`character_id` AND b.`item_id` = pi.`item_id`)
GROUP BY pi.`character_id`, pi.`item_id`
HAVING SUM(pi.`quantity`) > 0;

-- kind 2: the same over location 2, holder pi.`account_id`.

INSERT INTO `stack_balances` (`holder_kind`, `holder_id`, `item_id`, `quantity`)
SELECT 3, held.`letter_id`, held.`item_id`, SUM(held.`quantity`)
FROM (
	SELECT pi.`mail_letter_id` AS `letter_id`, pi.`item_id`, pi.`quantity`
	FROM `player_items` pi
	WHERE pi.`location` = 3 AND pi.`affix_id` IS NULL AND pi.`item_id` IN (1, 7, 9, 10, 41, ..., 286)
	UNION ALL
	SELECT ml.`id`, 1, ml.`gold` FROM `mail_letters` ml WHERE ml.`gold` > 0
) held
WHERE NOT EXISTS (SELECT 1 FROM `stack_balances` b
	WHERE b.`holder_kind` = 3 AND b.`holder_id` = held.`letter_id` AND b.`item_id` = held.`item_id`)
GROUP BY held.`letter_id`, held.`item_id`
HAVING SUM(held.`quantity`) > 0;

INSERT INTO `stack_balances` (`holder_kind`, `holder_id`, `item_id`, `quantity`)
SELECT 7, 1, b.`item_id`, SUM(b.`quantity`)
FROM `stack_balances` b
WHERE b.`holder_kind` IN (1, 2, 3)
	AND NOT EXISTS (SELECT 1 FROM `stack_balances` o
		WHERE o.`holder_kind` = 7 AND o.`holder_id` = 1 AND o.`item_id` = b.`item_id`)
GROUP BY b.`item_id`;
```

Gold item id 1 is hard-coded in the letter step (it IS the gold item; state it in the header). Unverified: the
draft has not been run; it is proven on an `hb_verify_*` copy when written (`db_migrate_verify.py`).

## R5 - SUM / GROUP BY for the audit

- Our layer: `database.h` has `count` and `max_of` only. Under it, Schemata's runtime row API (`query/rows.h`:
  `select_rows`, `for_each_row`, `count_rows`, `max_of`) has **no sum and no grouping**. The typed `Query` has
  `sum`, `group_by`, `having` (docs `04-data.js` "Aggregates and grouping") but only over entity member pointers,
  which we do not have. So the gap is Schemata's, for our usage. Also a finding: the runtime row API has no page
  in `documentation/` at all; it was read from SOURCE (`include/schemata/query/rows.h`, rc.27).
- Measured against raw MySQL (`mysql.exe`, 8.4, `hb_verify_hb887_*` player schema, 200,000 kind 1 rows over 162
  types, 5 runs, median, minus a 62 ms process + connect baseline): `SUM(quantity) GROUP BY item_id, holder_kind`
  **~800 ms** (the optimizer walks `idx_stack_balances_item` and looks up every row in the clustered key);
  the same with `IGNORE INDEX` (PK scan) **~225 ms**; reading all 200,000 rows **~258 ms** (text to the client).
  Cause named: at 200k rows the aggregate saves the transfer, not the scan, and the wrong plan is 3x slower than
  reading everything. Schema dropped after the run.
- Reading: no measured case for blocking the audit on an aggregate at this size; the cost of read-all in our layer
  is client-side materialisation (U in Debug; `for_each_row` views avoid copies). Whether folding the sum in C++
  counts as a Schemata workaround is the PM's ruling. Either way, the requirement below is worth filing low.
- Proposed facade API once Schemata ships it (composes, builds nothing):
  `[[nodiscard]] row_set select_grouped(const std::string& table, const std::vector<std::string>& group_columns,
  const std::vector<aggregate>& aggregates, const where& condition);` with
  `struct aggregate { aggregate_kind kind; std::string column; }` (`sum`, `count`, `minimum`, `maximum`); cells
  are the group columns then the aggregates, typed by the model (an integer SUM read as int64).
- **Draft requirement (not filed):** "Runtime aggregates over a qualified table. Usage: models built at runtime
  with `Model::add_table` (no entity types), tables qualified by schema (`hb_player`.`stack_balances`), the
  runtime row API (`select_rows` / `for_each_row` with `RowFilter`). Ask: `aggregate_rows(connection, model,
  table, group_columns, aggregates{sum|count|min|max, column}, filter, target)` returning a `RowSet`, with the
  same ONLY_FULL_GROUP_BY refusal as the typed API and an integer SUM typed int64 (MySQL returns DECIMAL).
  Evidence: raw MySQL 200k rows, grouped ~225-800 ms vs read-all ~258 ms (plan-dependent, above). Priority low."

## R7 - three statements per arrow shot

- Today (D, from db_off_tick sect. 1.4-1.5 measurements): one cached statement ~0.3 ms + the commit's redo and
  binlog fsyncs ~1.1-1.65 ms, so ~1.4-1.9 ms of worker time per shot unit. The commit dominates.
- Draft shape (stack UPDATE + two single-row upserts, one transaction): +2 x ~0.3 ms = **~2.0-2.5 ms (D), about
  +40%, not 3x**: the extra statements share the one commit.
- Proposed shape: `ledger_post` writes both sides in ONE `database::upsert_many(stack_balances, {holder_kind,
  holder_id, item_id, quantity, updated_at}, {bag row, sink row}, overwrite)` - `INSERT ... VALUES (...),(...) ON
  DUPLICATE KEY UPDATE` of the absolute values, kept prepared by shape. A shot = 2 statements, **~1.7-2.2 ms (D),
  about +20%**. A side reaching 0 is a PK point `database::remove` instead of its upsert row (the last arrow: stack
  row delete + balance delete + sink upsert = 3, rare).
- Index cost: the upsert's update path changes only `quantity` / `updated_at`, which no secondary index holds, so
  `idx_stack_balances_item` is maintained only when a balance row is born or removed. Never index `quantity`.
- Worker load (D): 100 archers at 1.25 shots/s = 125 units/s x ~2 ms = ~25% of the one worker. The hot sink row
  (8, 7, arrow) sees no lock contention: one worker, one connection. Stress-test still stands (D6).

## SQL-side deliverables (when the PM releases the write)

1. `src/schema/models/player_model.cpp`: new `stack_balances`, `stack_corrections` (before `flag_events`, which
   keys it), `ledger_audits`; `flag_events` widened (C7, R8). Columns in their groups as above.
2. `src/schema/models/gamedata_model.cpp`: `ground_items.placed_by_character_id` + key + index (C8).
3. `stage/server/db/player/data/0009_stack_ledger_opening.sql`, `-- release: 0.4.5-alpha` (above).
4. No `hb_world` change; no `hb_gamedata` data migration.
5. Wiki values (after the server confirms codes): `stack_balances.holder_kind` 1-8, reason ids of kinds 7/8,
   `stack_corrections.check_point` 1-4, `.is_enforced`, `flag_events.flag_kind` 2,
   `ground_items.placed_by_character_id` NULL = placed by the game (or by a deleted character).
