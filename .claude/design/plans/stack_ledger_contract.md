# HB-0887 - server <-> sql contract: the stackable-item ledger

Status: FINAL from the server side (2026-11-07), folding in the sql review
(`.claude/design/plans/stack_ledger_schema_review.md`, C1-C11, R5, R7, R8) and the PM's rulings 1-5. Builds on HB-0885
(31332b64) and HB-0886 (44e92335). One item for sql to accept before writing: S6 (`stack_ledger_types`, the
mechanism C10 asks for). The server-wide audit WAITS for R5 (sect. 3).

## 0. Facts this rests on (verified by reading the code and the review's measurements, 2026-11-07)

- **Stackable = no affix AND `items.max_stack <> 1`** (C1, PM ruling 1). `max_stack -1` (unlimited) is stackable:
  `gold` (1) and `enemy_kill_token` (68). M (sql): 162 stackable ids, 139 whole, 301 items. The exact complement
  of HB-0885's `is_whole`.
- A bag holds ONE stack per stackable type (HB-0376, `grant_item`), but a legacy second row exists (M: 34 rows over
  33 pairs), so a bag balance is the SUM of the character's non-affixed rows of the type at location 0/1.
- Holders: bag rows (`player_items` 0/1), storage (location 2, no world path), letter attachments (location 3 +
  `mail_letter_id`) and `mail_letters.gold`, ground piles (`ground_items`; piles never merge), buy-back rows
  (`buyback_history`), town treasuries (`town_treasuries.gold`). No player trade.
- The sale escrow (`m_sale_escrow`) restricts spending of gold already in the bag; it is not a holder. Mail parking
  (`m_mail_parked`) keeps a LEFT character's stacks correctable by a later refusal.
- Every write is absolute; one worker, one connection; `atomic_unit` spans `hb_player` + `hb_gamedata`;
  `must_match`; `on_refused` on the tick; `upsert_many` with overwrite exists. The facade and Schemata's runtime
  row API have no SUM / GROUP BY (R5, verified by sql from Schemata source rc.27).
- The login server deletes a character's buy-back rows and `player_items` cascade; it never writes the ledger.
- `on_gold_gaining` may RAISE a gain; at pickup `taken` can exceed the pile (F1, sect. 6).
- Statistics gap (`world_runtime_ground_items.cpp:657-663`): every gold pickup counts, the taker's own drop
  included; `owner_character_id` cannot tell (creature drops have none, resource drops carry the gatherer).

## 1. Shared model: accounts and codes (both sides; wiki values)

An account = (`holder_kind`, `holder_id`); one balance row per (account, `item_id`); absence = 0, and a side that
reaches 0 has its row removed (the DB refuses a stored 0, C2).

| holder_kind | name | holder_id | covers |
| --- | --- | --- | --- |
| 1 | bag | characters.id | location 0 + 1 non-affixed rows |
| 2 | storage | accounts.id | location 2 (reserved, no path) |
| 3 | letter | mail_letters.id | location 3 rows of the letter + `mail_letters.gold` (item 1) |
| 4 | ground_pile | ground_items.ground_instance_id | the pile |
| 5 | buyback | buyback_history.id | the row |
| 6 | treasury | faction | `town_treasuries.gold` |
| 7 | world_source | source reason | cumulative minted |
| 8 | world_sink | sink reason | cumulative destroyed |

A letter is keyed by its own id (return / expiry post nothing); a pile by its instance id.

Source reasons (kind 7 `holder_id`, never renumbered): 1 opening, 2 creature_drop, 3 shop_buy, 4 sale_proceeds,
5 alchemy, 6 cooking, 7 fishing, 8 herb_gather, 9 resource_gather, 10 spell, 11 gm_command, 12 creation_set,
13 path_grant, 14 system_mail, 15 level_gold, 16 script_bonus, 17 adjustment.
Sink reasons (kind 8): 1 shop_charge, 2 repair, 3 spell_learn, 4 profession_learn, 5 postage, 6 item_use, 7 ammo,
8 recipe_input, 9 gm_command, 10 despawn, 11 buyback_trim, 12 holder_gone (reserved for the audit sweep),
13 retired_type, 15 adjustment. 14 is never posted (it was became_whole; a type turning whole retires through 13),
and the SQL CHECK keeps 1-15.
`stack_corrections.check_point`: 1 stack change, 2 world entry, 3 audit (reserved, waits for R5), 4 overdraft.
`flag_events.flag_kind` 2 = stack correction. `ground_items.placed_by_character_id` NULL = placed by the game (or by
a since-deleted character).

## 2. SQL section (sql agent writes it)

### S1 `hb_player.stack_balances` (new, `player_model.cpp`)
- Keys: `holder_kind` int key CHECK `BETWEEN 1 AND 8`; `holder_id` int key CHECK `>= 1`; `item_id` int key,
  `references_in("item_id", "world", "items", "id", cascade)` (C3). PK (`holder_kind`, `holder_id`, `item_id`).
- Balance: `quantity` int CHECK `> 0` (C2). Never indexed (ruling 2).
- Bookkeeping: `updated_at` int NULL; NULL = an opening balance, never posted (C4).
- Table checks (C5): `ck_stack_balances_source` `holder_kind <> 7 OR holder_id BETWEEN 1 AND 17`;
  `ck_stack_balances_sink` `holder_kind <> 8 OR holder_id BETWEEN 1 AND 15` (widened later by `retire_check`).
  Optional treasury domain check: the sql agent's call.
- Index `idx_stack_balances_item` (`item_id`, `holder_kind`) (backs the FK).

### S2 `hb_player.stack_corrections` (new, before `flag_events`)
- `id` int key, server-minted; `account_id` int NULL (FK accounts NO ACTION); `character_id` int NULL (composite
  (`character_id`, `account_id`) -> characters NO ACTION); `connection_id` int NULL (FK connection_ledger NO ACTION).
- `holder_kind` CHECK `BETWEEN 1 AND 6` (C6); `holder_id`; `item_id` (keyless, outlives the type).
- `actual_quantity`, `ledger_quantity` int CHECK `>= 0`; `check_point` CHECK `BETWEEN 1 AND 4`; `cause` int NULL
  CHECK `cause >= 1` (the reason code in flight); `is_enforced` int `.flag()`; `corrected_at` int.
- Checks: `ck_stack_corrections_character_has_account` `character_id IS NULL OR account_id IS NOT NULL`;
  `ck_stack_corrections_mismatch` `check_point = 4 OR actual_quantity <> ledger_quantity`.
- Indexes: (`character_id`, `account_id`), (`account_id`, `corrected_at`), (`connection_id`). Never deleted; the
  login server nulls `character_id` in its delete unit (as `flag_events`).

### S3 `hb_player.flag_events` (existing)
`flag_kind` CHECK `BETWEEN 1 AND 2` + `retire_check("flag_kind = 1")` (R8, ruling 3); `stack_correction_id` int
NULL after `quarantine_id`, FK `stack_corrections(id)` NO ACTION (C7), index
`idx_flag_events_stack_correction_id`; `ck_flag_events_subject` `(flag_kind = 2) = (stack_correction_id IS NOT
NULL)`. Additive on an ordinary boot. `account_id` stays NOT NULL: only holders with an account (kinds 1, 2, 3, 5)
can be flagged; ground / treasury corrections are logged and recorded, not flagged.

### S4 `hb_gamedata.ground_items.placed_by_character_id` (new, `gamedata_model.cpp`)
int NULL, right after `owner_protect_until` (C8); `references_in(... "player", "characters", "id", set_null)`;
`idx_ground_items_placed_by_character_id`. Additive; no migration (NULL is the truth for existing piles).

### S5 `ledger_audits` - NOT in this wave
Its only writer is the audit, which waits for R5; a table with no writer is not shipped. It arrives with the
audit phase, shaped as the review's C9.

### S6 `hb_player.stack_ledger_types` (new; the record C10 asks for - sql to accept)
One row per type the ledger covers. `item_id` int key, `references_in(... "world", "items", "id", cascade)`;
`opened_at` int NULL (Unix seconds; NULL = opened by 0009, stamped by the world's first ledger boot).
Why: C10 keys "new to the ledger" off a recorded content change. At boot the world compares the catalog's
stackable set with this table: a type that became stackable gets a row (`opened_at` = boot); a type that became
whole has its row removed and its balances retired (sink 13) as holders load. A missing balance row is opened
silently ONLY when the holder's units predate the type's `opened_at` (`player_items.last_updated`,
`ground_items.dropped_at`, `buyback_history.sold_at`, `mail_letters.sent_at`); anything newer is a mismatch.
Without a table there is nowhere to remember the previous `max_stack` across a restart.

### S7 Player data migration `stage/server/db/player/data/0009_stack_ledger_opening.sql`
`-- release: 0.4.5-alpha`, default phase, every statement NOT EXISTS-guarded, kind 7 last; the 162 stackable ids
stated in full (`max_stack <> 1`, hb_world 2026-11-07; gold = item 1 stated in the header). As the review's draft:
1. kind 1: SUM(quantity) of location 0/1, `character_id IS NOT NULL`, `affix_id IS NULL`, the ids, GROUP BY
   (character, item), HAVING > 0.
2. kind 2: the same over location 2 by `account_id`.
3. kind 3: ONE row per (letter, item) from the UNION ALL of location 3 attachments and `mail_letters.gold > 0`
   as item 1, summed (two guarded inserts would undercount).
4. `stack_ledger_types`: one row per stated id, `opened_at` NULL.
5. kind 7 reason 1: per item, the sum of kinds 1-3.
`updated_at` stays NULL. Proven on an `hb_verify_*` copy with `db_migrate_verify.py`. No `hb_world` change, no
`hb_gamedata` data migration.

The server code requires: S1-S4 and S6 ensured, and player data migration 0009 applied.

## 3. Waits for R5 (the user's call; not in this build)

- The server-wide audit (source - sink = sum of balances, per type) at boot and every 15 minutes, its drift
  adjustment (source 17 / sink 15 from the audit), check point 3, `ledger_audits` (S5).
- The orphan sweep riding the audit (sink 12 for balances whose holder is gone: deleted characters, cascaded rows).
  Until it lands, those balances stay as held: harmless, they keep the identity, and nothing reads them.
- No C++ summing loop, no stub, no config key for it in this build.
- The Schemata requirement (runtime aggregates over a qualified table; usage: runtime `add_table` models, no entity
  types, `hb_player`.`stack_balances`, the runtime row API; evidence: raw MySQL 200k rows, grouped 225-800 ms vs
  read-all 258 ms) is the review's draft, for the PM to file.

## 4. Server section (server agent writes it)

### 4.1 Posting
- `ledger_post(unit, from, to, item_id, qty, cause)` moves qty in the in-memory mirror and pushes ONE
  `upsert_many(stack_balances, {holder_kind, holder_id, item_id, quantity, updated_at}, {from row, to row},
  overwrite)` of the absolute values into the move's own `write_unit`; a side reaching 0 is a PK `remove` instead
  of its row (R7, ruling 2). It REFUSES an overdraft (a kind 1-6 side going below 0): the move is aborted, check
  point 4, logged and recorded (flagged only when enforcing).
- Stack quantities keep their own writes through ONE chokepoint, `set_stack_quantity` (bag, letter, ground,
  buy-back variants). After the caller's posting it compares the holder's actual units with its balance; a path
  that changes a stack without posting is caught there. The check is a hash lookup.
- Mirror: every online character's bag, letters loaded with mail, every ground pile, the loaded buy-back rows, the
  treasuries, all kind 7/8 rows. A left character's bag stays while parking, escrow or an unlanded unit names it.

### 4.2 Where the check runs (this build)
1. Every stack increase or decrease (tick).
2. World entry (worker, inside the character load): the character's kind 1 rows by PK prefix, kind 3 by its
   letters, kind 5 by its buy-back rows (IN-lists), against the rows loaded.
3. Overdraft refusal at every posting.
On a mismatch: `ledger.enforce = false` (DEV default, ruling 4) -> the LEDGER adopts the actual amount (source 17 /
sink 15), a `stack_corrections` row with `is_enforced` 0, no flag. `ledger.enforce = true` -> the stack is set to
the ledger amount in the same unit, the snapshot (or shop state / ground stream) resent silently, a
`stack_corrections` row with `is_enforced` 1 and, for an account holder, a `flag_events` row (kind 2, the session's
`connection_id`). Both: `log::warn("ledger: '{}' (character {}) {} item {}: actual {} ledger {} at {}")`.

### 4.3 Opening at the first ledger boot and after content changes (S6)
At boot, before listening: stamp `opened_at` on NULL `stack_ledger_types` rows; add / remove rows for types whose
stackability changed; open ground piles, buy-back rows and treasuries with no balance row whose units predate
`opened_at` (one unit, source 1, logged warn). Bags and letters open the same way at load.

### 4.4 Interaction with HB-0885
- Whole items stay in provenance. A type turning whole retires its balances (sink 13) as each holder loads.
- Refused units: the unit carries its posting journal. Wrapped `on_refused`: revert the postings in the mirror,
  then the existing compensation (`revert_shop_sale`, `revert_shop_buyback`, `revert_mail_take`, `revert_mail_send`,
  `revert_mail_return`, `revert_starter_grant`, `drop_undo`, the pickup undo). The compensation's `fix` unit
  re-writes every touched balance's current absolute value (a later queued unit may already have written one that
  included the refused delta; the `deposit_town_gold(undo.town, 0, fix)` pattern). The stack check then runs on the
  compensated stacks, so a compensation that restores the wrong amount is caught.
- Escrow: no ledger effect; the sale credit posts source 4 -> bag. Pickup posts ground -> bag. A script raise of a
  pickup is REFUSED (F1, PM ruling 2026-11-07), so source 16 is reserved and never posted in this build.

### 4.5 Hot paths
A shot = stack UPDATE + one 2-row upsert in one transaction: ~1.7-2.2 ms worker time, about +20% (derived, R7).
No batching in this build; stress-test N archers in Debug and Release on an `hb_verify_*` copy. Fallback if the
worker lags: coalesce ammo / item_use per (character, item), flushing stack + balances together after 1 s or 20
units and always before any other unit of that character, at leave, map change and shutdown.

### 4.6 Statistics fix
`spawn_ground_item` writes `placed_by_character_id` (drop, worn drop: the character; creature, resource, spell:
NULL); `load_ground_items` reads it; `take_top_ground_item` counts `gold_gained` / `gold_picked_up` only when it is
NULL or another character.

### 4.7 Every stackable path (file:function; posting)
Creation: 1 world_runtime_drops.cpp:place_creature_drop (src 2 -> ground); 2 :land_secondary_drops (src 2);
3 world_runtime_shops.cpp:handle_shop_buy (src 3 -> bag); 4 :handle_shop_sell credit + cut (src 4 -> bag,
treasury); 5 world_runtime_alchemy.cpp:complete_brew -> world_runtime_cooking.cpp:grant_recipe_outputs (src 5);
6 :complete_cook_craft (src 6); 7 world_runtime_fishing.cpp:land_fishing_catch (src 7); 8
world_runtime_herbs.cpp:complete_herb_gather (src 8); 9 world_runtime_resources.cpp:place_resource_drop, trees via
world_runtime_trees.cpp:land_tree_strike (src 9 -> ground); 10
world_runtime_spell_outcomes.cpp:resolve_create_item_grant_outcome (src 10 -> bag); 11 :apply_spell_beat (src 10
-> ground); 12 world_runtime_world_controls.cpp:give_item (both), give_gold (src 11); 13
world_runtime_paths.cpp:grant_creation_set (src 12), :apply_starter_grant (src 13); 14
world_runtime_mail.cpp:send_system_mail / deliver_system_mail (src 14 -> letter); 15
world_runtime_leveling.cpp:pay_level_gold (src 15); 16 world_runtime_hook_points.cpp:on_gold_gaining raise (src 16).
Moves: 17 world_runtime_ground_items.cpp:handle_drop (bag -> ground); 18
world_runtime_inventory.cpp:unequip_for_requirements (bag -> ground); 19 :take_top_ground_item (ground -> bag);
20 world_runtime_shops.cpp:handle_shop_sell pool on (bag -> buyback); 21 :handle_shop_buyback (buyback -> bag);
22 world_runtime_mail.cpp:deliver_player_mail stacks + gold (bag -> letter); 23 :take_mail_attachment (letter ->
bag); 24 world_runtime_shops.cpp:credit_city_tax from handle_shop_buy (bag -> treasury); 25 deliver_player_mail
postage tax (bag -> treasury); 26 :return_mail_letter, :keep_expired_letter (no posting).
Consumption: 27 world_runtime_shops.cpp:spend_charge, handle_shop_buyback charge (sink 1); 28 :handle_shop_repair
(sink 2); 29 world_runtime_casting.cpp:grant_spell (sink 3); 30
world_runtime_professions.cpp:handle_profession_learn (sink 4); 31 deliver_player_mail postage remainder (sink 5);
32-33 world_runtime_inventory.cpp:append_item_usage from handle_use_item (potions, food) and
handle_use_item_on_item (dyes, tools) (sink 6); 34 world_runtime_combat.cpp:consume_ammo_unit (sink 7); 35
world_runtime_cooking.cpp:take_recipe_inputs (sink 8); 36 world_runtime_world_controls.cpp:take_item (sink 9); 37
world_runtime_ground_items.cpp:despawn_ground_items (sink 10; the unit becomes atomic for stackables); 38
world_runtime_shops.cpp:trim_buyback_pool, sell with the pool off (sink 11); 39 src/loginserver/accounts.cpp:
delete_character, content cascades (no posting; the sweep waits for R5).
Compensations: 40 world_runtime_shops.cpp:revert_shop_sale, revert_shop_buyback; 41 world_runtime_mail.cpp:
revert_mail_take, revert_mail_send, revert_mail_return, withdraw_bag_units, deposit_bag_units, mint_parked_stack,
park_mail_bag; 42 world_runtime_paths.cpp:revert_starter_grant, world_runtime_provenance.cpp:drop_undo,
restore_bag_copy, restore_ground_copy, withdraw_granted_rows.
Loads: 43 world_runtime_sessions.cpp + persistence_character.cpp (entry), world_runtime_mail.cpp:attach_stored_mail,
world_runtime_shops.cpp:load_buyback_rows, world_runtime_ground_items.cpp:load_ground_items,
world_runtime_shops.cpp:load_town_treasuries.
No quantity change: inventory move, equip / unequip, dye colour, repair durability, special-ability location write,
durability / slot fix-ups. No quest system, no death drop.

### 4.8 Wire
No packet change. Client FYI: a stack may change with no notice (snapshot resend).

### 4.9 As built (2026-11-07; where the code differs from 4.1-4.4)
- Postings follow the change (no `set_stack_quantity` chokepoint): `ledger_mint` / `ledger_burn` / `ledger_move` at
  each path, and every inventory snapshot marks the bag for the once-per-pass settle check.
- Voluntary debits ask `ledger_covers` BEFORE anything changes (drop, sell, buy, buy-back, repair, spell and
  profession learn, mail send summed per type, use item, ammo, recipe inputs capped). A refusal is check point 4.
- A giver short of its balance passes on only what it held (a posting never mints); the receiver's settle records
  the rest.
- A refused unit: the worker hands its postings to the tick (read and run on the tick, so no thread race); the
  mirror drops them and the touched balances are re-written AT ONCE in their own unit, enqueued beside the
  compensation's fix, not inside it (the compensations stay unedited). Crash window: between the refusal and that
  re-write landing, a balance written by a later unit may still count the refused delta; the stack is unaffected and
  the next world entry or boot check corrects it. A refused re-write or settle backs the settle off 30 s and keeps
  its keys.
- Enforce: a stack that cannot be set (a full bag, a letter) falls back to adoption, so a key is never re-flagged.
- World-entry openings go in their own unit, ahead of the entry fixups.
- A character leaving drops its bag, buy-back and letter mirrors (R4) only after a barrier read queued at the leave
  completes with nothing of it written since and no re-write of theirs backing off; a re-entry cancels the drop
  (its entry reloads the bag and pool). A re-write never writes a holder that has left the mirror.
- A letter whose balances could not be read refuses the take of gold or stacks with try_again and reads that
  letter's balances again; the next try finds it loaded.
- The ledger loads after the listeners open (they are claimed first so a second instance fails before it writes);
  nothing is served before the loop, so no request sees an unloaded ledger.
- Level gold delivered by mail mints as source 14, not 15.
- Enforce does not reset letters, or buy-back rows at entry: those adopt.
- A live `max_stack` reload is not re-synced to S6 until the next boot.

## 5. Crash safety
Every posting is in its move's unit; absolute overwrites replay the same values. The one window where the DB
identity is off (a refused delta already written by a later unit, before the fix lands) cannot be detected until
the audit lands (R5); it never changes a player's stack. The mirror is rebuilt from the DB at boot and entry.

## 6. Findings
F1 (existing, low): a script-raised gold pickup removes the pile with `left < 0` in `take_top_ground_item`, minting
the raise. Fixed in this build: `on_gold_gaining` refuses a raise at pickup (PM ruling 2026-11-07: keep the refusal).

## 7. Decisions (settled by the PM unless noted)
D1 account model sect. 1. D2 absence = 0, held by the DB (C2). D3 grace (`ledger.enforce = false`) on DEV; enforce
after a soak with no unexplained grace rows (the user's call). D4 overdraft refusal on in both modes. D5 no posting
journal. D6 no batching in this build. D7 the audit waits for R5. D8 the statistic uses `placed_by_character_id`.
D9 the login server never writes the ledger. D10 no GM bypass in enforce mode. Open: S6 (sql to accept).

## 8. Risks
- R1 The check is only as independent as the chokepoint: a path that posts and writes the same wrong amount is not
  caught. A self-test asserts every path in 4.7 posts.
- R2 Enforce mode with a missed path removes legitimate units. Grace first.
- R3 Compensations must re-write touched balances; without the audit, a miss here is invisible until R5 lands.
- R4 The mirror lifetime of a left character's bag while parking / escrow exists.
- R5 No identity check at all until the audit phase: ledger-internal drift goes undetected in this build.
- R6 `max_stack` flips move types in and out (S6); a flip is a burst of openings or retirements at the next loads.
- R7 +20% worker time per shot (derived); stress-test before release.
- R8 Deleted characters' balances accumulate until the sweep (rows only; derived small).
