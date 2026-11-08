# HB-0887 - server <-> sql contract: the stackable-item ledger

Status: FINAL from the server side (2026-11-07), folding in the sql review
(`.claude/design/plans/stack_ledger_schema_review.md`, C1-C11, R5, R7, R8) and the PM's rulings 1-5. Builds on HB-0885
(31332b64) and HB-0886 (44e92335). One item for sql to accept before writing: S6 (`stack_ledger_types`, the
mechanism C10 asks for). The server-wide audit and orphan sweep (HB-0889) are sect. 4.10.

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
8 recipe_input, 9 gm_command, 10 despawn, 11 buyback_trim, 12 holder_gone (the audit's orphan sweep, 4.10),
13 retired_type, 15 adjustment. 14 is never posted (it was became_whole; a type turning whole retires through 13),
and the SQL CHECK keeps 1-15.
`stack_corrections.check_point`: 1 stack change, 2 world entry, 3 audit (reserved, never written: the audit records
drift in `ledger_audits` and orphans by their sink 12 posting, 4.10), 4 overdraft.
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

### S5 `ledger_audits` (HB-0889)
Shipped with the audit (4.10), shaped as the review's C9: server-minted `id`, `item_id` FK items cascade (a deleted
type cascades its balances too, X30), `minted` / `destroyed` / `held` >= 0, `ck_ledger_audits_drift`. Its only writer
is the audit; a clean audit writes nothing.

### S6 `hb_player.stack_ledger_types` (new; the record C10 asks for - sql to accept)
One row per type the ledger covers. `item_id` int key, `references_in(... "world", "items", "id", cascade)`;
`opened_at` int NULL (Unix seconds; NULL = opened by 0009, stamped by the world's first ledger boot).
Why: C10 keys "new to the ledger" off a recorded content change. At boot the world compares the catalog's
stackable set with this table: a type that became stackable gets a row (`opened_at` = boot); a type that became
whole has its row removed and its balances retired (sink 13) as holders load. Without a table there is nowhere to
remember the previous `max_stack` across a restart. SUPERSEDED 2026-11-07 (HB-0893): a missing balance is no longer
opened from a row's own timestamp (`player_items.last_updated` and the rest are player-forgeable); the boot that
changes a type's coverage opens every holder of it itself (4.3).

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

Unblocked by Schemata rc.28 `aggregate_rows`: the audit and the orphan sweep are sect. 4.10 (HB-0889), on the config
key `ledger.audit_minutes`.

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
REBUILT 2026-11-07 (HB-0892, HB-0893): no value a row carries about itself decides an opening or an adoption. A type's
coverage changes only at a boot (a live `max_stack` reload waits for the next one, 4.9), so that boot settles every
holder of the type in ONE atomic unit with the S6 change (`load_stack_ledger`, `world_runtime_ledger_open.cpp`):
- **Joining** (`m_ledger_joined`): a type with no S6 row, or 0009's NULL `opened_at`. Read (`read_joining_holdings`):
  every plain `player_items` row of the joining types (bag: location 0/1 by character; storage: 2 by account; letter:
  3 by `mail_letter_id`), `mail_letters.gold` when gold joins, `buyback_history` stack rows (no affix, no `item_uid`),
  and their kind 1/2/3/5 balances. `open_joining_holders` sets each holder to what it holds: the units above the stored
  balance from source 1, a stale balance above them (a type that left and came back; a holder that holds none now) to
  sink 13. 0009's balances equal the rows and write nothing. Piles and treasuries (in memory) open in the same unit.
- **Leaving** (`m_whole_since_boot`, whole now; a type with no definition only leaves S6): every plain `player_items`
  row of the type with no provenance gets its row (origin unknown), and a row of more than one unit keeps one under its
  guid while each other unit becomes its own row with its own provenance (`read_turned_whole_rows`,
  `record_turned_whole_rows`). The units go where the stack stood while it has room - a letter up to
  `max_mail_attachments` (its gold, when non-zero, takes one of them), a character's rows outside letters up to `max_inventory_items` (the snapshot's bound; a worn
  stack's units go to the bag); account storage with no character has no bound - and the rest arrive in system letters
  ("Items returned") of at most 5 attachments, one unit each, never a multi-unit row. Ground rows of the type are split
  and given ids after the ledger (`adopt_ground_items`). Balances still retire to sink 13 as holders load.
- **Buy-back rows sold before the ledger**: 0009 is hb_player only, so it opened no buy-back row, and no boot opens
  one either (an every-boot catch-up was built and dropped 2026-11-08: raising a pool row offline and deleting its
  balance would have been opened silently). A buy-back stack with no balance is an ordinary world-entry correction, as
  a bag's is. DEV holds 5 such legacy rows (measured read-only 2026-11-08): each records one grace correction when its
  seller next enters (DEV-only test data, nothing shipped, enforce off); the stack is unchanged.
- The boot's reads go through a `row_source` (`database_row_source` over the boot's player and gamedata databases), so
  `self_test_ledger_boot` drives whole boots (`boot_stack_ledger`) over a `memory_row_store`: a type joining, the boot
  after, and the type made whole again with a full bag and a letter.
- After that boot no holder of the type is unopened, so at every later load (entry, letters, piles, treasuries) a
  stack with no balance is a world-entry correction (4.2: grace adopts from source 17 with a `stack_corrections` row;
  enforce sets it back and flags kind 2). `ledger_opens_silently` is true only for a pile or treasury of a type joining
  at this boot, or any holder of a type in the refused-boot fallback; such a holder is set to what it holds (a stale
  balance retires to sink 13 first).
- A read failure refuses to serve. A refused boot unit (`arm_boot_fallback`, logged WARN) leaves S6 as it was, so the
  next boot redoes it; for this run `m_ledger_open_fallback` / `m_whole_adopt_fallback` let each holder of those types
  open (source 1) or adopt (provenance) as it loads, and `distrust_on_refusal` keeps a pile or treasury from being
  enforced.
- Legacy data under the strict rule (DEV, measured read-only 2026-11-08; DEV is the only environment and nothing has
  shipped, so no catch-up is added): (a) whole rows (affixed or `max_stack` 1) with no provenance, every location
  (bag, worn, storage, letters): 0; buy-back rows whose `item_uid` has no provenance: 0. (b) whole rows of more than one
  unit, `player_items` and `buyback_history`: 0. (c) types that left the ledger at an earlier boot: 0 - S6 holds 162
  rows, exactly the 162 stackable types, none of them whole now, and the 139 whole types are 0008's list. Left open:
  20 whole buy-back rows with no `item_uid` (sold before ids were kept), adopted at entry as before.

### 4.4 Interaction with HB-0885
- Whole items stay in provenance. A type turning whole retires its balances (sink 13) as each holder loads.
- HB-0892 (2026-11-07): every path that makes a whole row writes its provenance in the same atomic unit, and the boot
  that turns a type whole records its rows (4.3), so a whole row with no provenance is forged: the entry sends it to the
  verdict, and one copy with no provenance is quarantined with its holder flagged (kind 1), as two copies are. A whole
  row of more than one unit keeps one under its id; the other units are quarantined under one fresh id (provenance 4)
  with an account holder flagged (bag, buy-back) or nobody (ground). A whole ground row with no id is quarantined at
  boot. Left open: a whole `buyback_history` row with no `item_uid` is still adopted at entry (legacy rows sold before
  ids were kept exist: 20 in DEV, 2026-11-07).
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
delete_character, content cascades (no posting; the orphan sweep burns them to sink 12, 4.10).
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
- World-entry openings go in their own unit, ahead of the entry fixups. Since HB-0893 they open nothing silently
  (4.3): the unit carries the entry's corrections.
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

### 4.10 Audit (HB-0889)
ACCEPTED 2026-11-07 with the PM's rulings (config key; no correction rows for orphans; adjust on the first sighting;
the id seeding in this change; the sweep every cycle), then the reviews' fixes (every cycle finishes; reused character
and account ids, with a clock-skew margin and no double burn). Built in `world_runtime_ledger_audit.cpp`. Builds on the sql side's `database::select_grouped`
(rc.28 `aggregate_rows`) and `hb_player.ledger_audits` (server-minted `id`; `item_id` FK items cascade;
`ck_ledger_audits_drift`). No packet change. The server's `row_source` gains a `select_grouped` (the worker's
`connection.view(schema).select_grouped`; a failure and no rows both come back empty, told apart by `last_failure()`;
scripted by the self-test store).

**Consistency (why no in-flight posting is miscounted).**
- Every read is a `read_job` on the persistence queue. The worker runs it on its one connection after every unit queued
  before it has committed (`plan_batch` ends a batch at a read; `persistence_worker.cpp`, read). The world is the only
  writer of `stack_balances` (D9) and every posting is an atomic unit moving a quantity between two accounts of ONE
  item, so between units each type's identity holds exactly. The tick only folds the result: nothing waits on it.
- Identity is per type and a posting touches one type, so each type is read in its own job and each job is exact.
- The one known false-drift window is 4.9's: a refused unit, then a later unit's absolute values still counting its
  delta until the re-write lands. A tick counter `m_ledger_refusals` is raised by the ledger refusal hook and by the
  settle / re-write `on_refused`. A type job is queued only while `m_ledger_rewrite` is empty, and its result is
  DISCARDED (nothing written) when the counter moved between its enqueue and its completion; the type is re-read
  after `ledger_refusal_backoff_seconds`, inside the same cycle. Enough because completions apply in FIFO order: a
  refusal ahead of the job reaches the tick first, and one handled before the enqueue has its re-write queued ahead
  (`undo_ledger_postings` enqueues at once) or still waiting (no enqueue).
- Rejected: a forget-style barrier then a second read (the read job is already the barrier); folding the mirror (it
  holds only loaded holders); one whole-table statement (below, cost).

**Cycle.** At boot (the first loop pass, queued after the boot opening unit; boot does not wait for it), then every
`ledger.audit_minutes`. One read in flight at a time; none is queued once the loop has ended.
1. Type list: `select_grouped(stack_balances, {item_id}, {count_all}, {})` - every type holding any row, including
   types that left the ledger and still hold balances.
2. One job per type, the next queued by the first loop pass after the previous one completed (so writes queued
   meanwhile land between): `select_grouped(stack_balances, {holder_kind}, {sum quantity}, {item_id = t})`. A pure
   `fold_ledger_audit` maps the at most 8 cells: minted = the kind 7 cell (every source reason), destroyed = the kind 8
   cell (every sink reason), held = the kind 1-6 cells; a missing cell is 0. drift = minted - destroyed - held.
3. drift 0: nothing written. Otherwise ONE atomic unit: a `ledger_audits` row (id from `m_ledger_audit_ids`, MAX + 1 at
   boot; the snapshot's minted, destroyed, held, drift; `audited_at`) and the adjustment of a world counter only:
   drift > 0 raises sink 15 by drift, drift < 0 raises source 17 by -drift, written as the mirror's current counter
   plus that amount (postings since the read keep the identity, so the next audit reads 0). The unit carries its
   `ledger_delta` so a refusal reverts the mirror. Posted on the first sighting: the read is exact, and the
   `ledger_audits` row is the trail. `log::warning("ledger: audit item {}: minted {} destroyed {} held {} drift {}")`.
   Ledger-only in grace and enforce alike: no kind 1-6 balance, no stack, no correction, no flag.
4. The orphan sweep (every cycle), then the next cycle is armed.

**Every cycle finishes, so the sweep always runs.**
- A type read that fails or is discarded is tried at most `ledger_audit_type_tries_max` (3) times a cycle; past it, one
  warning and the type waits for the next cycle. The type list gets the same tries; past them, one warning and the
  cycle only sweeps.
- A refused re-write holds the type reads at most `ledger_audit_rewrite_wait_max_seconds` (as many back-offs as a read
  gets tries: 90 s); past it,
  one warning and the remaining types wait for the next cycle (a re-write refused for good, such as a deleted
  `world.items` row the X30 FK refuses, would otherwise hold them forever).
- A read job catches a throw and answers a failure. A read with no completion at all (the worker dropped it) is given
  up after `ledger_audit_job_timeout_seconds` (600 s), as a failed read; every job carries a serial, so its late
  completion, if it ever comes, is ignored.

**Orphan sweep (sink 12 holder_gone).**
- Kinds 4 and 6, on the tick: the mirror holds every pile and treasury balance and the world every pile and
  treasury, so a kind 4 balance with no `m_ground_items` pile, or a kind 6 balance with no `m_town_treasuries`
  entry, is an orphan. A pass boundary is consistent: a pile and its posting change in the same pass, and a refused
  pickup's revert and restore apply in the same pump.
- Kinds 1, 2, 3, 5, one read job per kind: (a) `select_grouped(stack_balances, {holder_id}, {count_all,
  count updated_at, minimum updated_at}, {holder_kind = k})` - the distinct holders, whether each has an opening row
  (no write time) and its earliest write; (b) which exist: `one_of` lists of `ledger_orphan_ids_per_read` (1000)
  against `characters`, `accounts` (with their `created_at`), `mail_letters` (hb_player) and `buyback_history`
  (hb_gamedata); (c) `read_balances` of the missing ids, and of the suspects below. Existence and row reads only; the
  database does every count.
- Completion: each orphan holder NOT loaded in the mirror gets its read rows loaded, each balance burned to sink 12
  in one atomic unit, and is forgotten. Orphans from character deletion are routine: the sink 12 posting is the record,
  with no `stack_corrections` row and no flag; one `log::info` summary per cycle whose sweep found any. A holder
  loaded when the read was queued or when it completes (a left character's parking or escrow, a letter just sent) is
  skipped until a later cycle: it may have been written after the read. Grace and enforce alike.

**Reused ids (characters, accounts).** Their ids are AUTO_INCREMENT, minted by the login server. MySQL 8.4 keeps the
counter across a restart, but a table rebuild that copies rows can reset it, so a new holder can take a deleted
holder's id while that id still has balances; in enforce mode its world entry would set its stack to the orphan
amount. The world never trusts such a balance: one written more than `ledger_reused_id_margin_seconds` (600 s, PM
ruling) before the holder's `created_at` (an opening row, with no write time, counts from its type's S6 `opened_at`)
belonged to the gone holder and is burned to sink 12, never adopted and never enforced (`balance_predates_holder`).
The margin is clock skew: `created_at` is the login server's clock, `updated_at` the world's, and a creation set
written seconds after a login host ahead of the world would otherwise read as older than its character; a reset
counter's gone holder predates by far more.
- At world entry (`check_entry_ledger`, from `characters.created_at` read with the character): before the bag's stack
  check, with one `log::warning` naming the character. A NULL `created_at` (a scripted store) trusts every balance.
- In the sweep, for kinds 1 and 2: a holder that exists but was created (less the margin) after its earliest write, or
  after the earliest type opening while it holds an opening row, is a suspect; its rows are read and only those from
  before its creation are burned. A holder older than the ledger is never a suspect, so the read stays small.
- No double burn with an entry: an entry burns the same rows from its own preload read, so the sweep leaves a bag alone
  whose character has a preload reserved (`m_pending.has_character`) or any unit queued since the sweep read was
  queued (`written_since`: it entered, or an id was reused and entered, inside the read window), as it leaves a loaded
  holder. Its burn unit counts as the write of each character it actually burns from (`enqueue_characters_unit`; a
  suspect whose rows all prove its own is not named), so a preload read queued before the burn, which read the rows it
  removes, is read again behind it (HB-0890, `answer_preload`): a preload whose character was written behind its read
  re-queues the read with a fresh barrier, at most `preload_rereads_max` (2) times, and answers from the last read; past
  the cap, or when the world cannot save (`unsaveable_refusal`), it answers `server_error` as before. The ticket stays
  in `m_deferred_preloads` across the re-read (a cancel still lands), a closed link drops it, and the ban check and the
  reservation run in `handle_preload` on the read that answers. The same covers a character that played and left
  behind the read. Fits the login server's `interserver_reply_window` (`interserver_request_timeout_seconds` = 5 s):
  a read plus its queue wait measured ~30 ms p50 (db_off_tick P4), so three reads are ~0.1 s.
- The burn's write entries are pruned (HB-0890): a `job_write_prune` barrier queued behind the burn unit forgets each
  burned character's `m_character_last_write` entry still at the burn's serial. Completions apply in queue order, so by
  then every barrier queued before the burn has been answered, and a later barrier decides the same with or without
  the entry; a character written again since keeps its newer entry.
- Letter and buy-back ids are the world's own: `m_mail_letter_ids` / `m_buyback_ids` seed at max(table MAX,
  `max_of(stack_balances, holder_id, {holder_kind})`) and `m_next_ground_item_id` starts past every kind 4 balance in
  the mirror, so a new letter, buy-back row or pile never takes an orphan's id. (`buyback_history.id` is AUTO_INCREMENT
  in the schema, but every insert names the id the world seeded.)
- Creation and load otherwise cannot race the sweep: a holder row is inserted in the same atomic unit as its first
  posting (sell, mail send) or before any balance (character create), and a load only reads holders that exist.

**Check point 3.** Stays reserved: drift has no holder and lives in `ledger_audits`; an orphan's record is its sink 12
posting. Nothing writes check point 3.

**Cadence.** `ledger.audit_minutes` in worldserver.json's existing `ledger` block, beside `ledger.enforce` (tunables of
this kind are config there, e.g. `scripts.state_save_seconds`): default `default_ledger_audit_minutes = 15`, floor 1;
a reload applies from the next arming.

**Cost.** DEV (measured 2026-11-07, read-only): 118 rows (88 bag, 2 treasury, 28 source) over 28 types; no orphan bag;
drift 0 on every type; the per-type statement's plan is `ref` on `idx_stack_balances_item`. A cycle there is ~35
statements. At 200k rows (measured by sql on an `hb_verify_*` copy, minus the connect baseline): gold's per-type read
209 ms (a non-covering `ref`, 60k rows), a small type's 1 ms; the type list 57 ms (covering); kind 1's distinct
holders (50k) 96 ms (covering on `PRIMARY`). The R5 trap is a GROUP BY over the whole table, which the audit never
issues. Each is one job on the worker, never on the tick; acceptable at a 15-minute cadence (sql, PM), no new index
(`quantity` stays unindexed). Unmeasured: the distinct-holder read now also counts and takes the minimum of
`updated_at`, which `PRIMARY` does not cover.

**Refused entry opening (HB-0890, R10 c).** The entry's `ledger_open` unit carries an `on_refused`
(`distrust_on_refusal`) that marks every holder key it posted to in `m_ledger_untrusted`. It runs after the ledger hook
has put the balances back (`undo_ledger_postings`, which touches them) and before that pass's settle; `correct_ledger`
never enforces an untrusted key, so in enforce mode the settle adopts the stack (the put-back reused-id balance goes
to sink 15 with a `stack_corrections` row) instead of granting it. The first settle that checks a marked key (adopted
or found equal) clears its mark, so later drift that session is enforced. If that settle is refused, its `on_refused`
marks again only the keys it posted to (their undo put the balance back; an equal key had nothing put back), and only
while the holder's entry-load generation (`m_ledger_load_generations`, set by each `check_entry_ledger`, dropped at
the leave's forget) is the one it settled under: a relog in between keeps the fresh bag unmarked. While the settle
backs off the keys stay marked. A reload
(`check_entry_ledger`) or leaving the mirror also clears them. `distrust_on_refusal` chains any earlier `on_refused`.
Left open: the re-write `undo_ledger_postings` queues
stamps `updated_at` now, so if every settle of that bag is refused for the rest of the session, the next entry reads
the row as the character's own; grace adopts it, enforce would set the stack to it.

**Self-tests (`world_runtime_self_test_ledger.cpp`, `self_test_ledger_audit`, cases 8-23).** The fold and the `finish_`
completions are driven with scripted values (as `finish_ledger_forget` is) and the outgoing units read.
8. The fold: kind 7, 8 and 1-6 cells to minted, destroyed, held; a missing cell reads 0. The reads over the scripted
   store: the type list, one type's sums, a bag and a letter whose row is gone (and not a living bag), a reused id as
   a suspect (and not an older character), a failed read as nullopt.
9. A clean type writes no unit.
10. drift +d: one unit with a `ledger_audits` row (its CHECK holds) and sink 15 raised by d; drift -d: source 17.
    Bag stacks, kind 1-6 balances and `stack_corrections` untouched, the same with enforce on; re-folding with the
    adjustment reads 0.
11. A refusal counted between enqueue and completion discards the type; a waiting re-write holds the enqueue.
12. A refused adjustment unit: the mirror's counter reverts.
13. Sweep: an unloaded orphan bag burned to sink 12 with no correction row and no flag; a holder loaded now or at the
    enqueue skipped; a kind 4 balance with no pile burned on the tick, a lying pile's kept.
14. Seeding: the letter and buy-back floor past both the table and the balances (a failed read refuses the seed); new
    ground ids past every pile id a balance names.
15. Cadence: a whole cycle at the first pass, one read at a time; the next waits `ledger.audit_minutes`.
16. Budget: a type whose read keeps failing is given up after 3 tries and the cycle sweeps and ends; a failing type
    list the same, the cycle then only sweeping; a re-write refused past 90 s no longer holds the reads.
17. A read with no completion is given up after the timeout: the type list is asked again, a type read counts as a
    failed try, an orphan read leaves its kind for the next cycle; each late completion is ignored.
18. Reused id: at entry, a dated balance from before the character's creation and an opening from before it are burned
    to sink 12; one written since is kept, and a character older than the ledger keeps its opening row. In the sweep,
    a suspect's rows from before its creation are burned, the rest left in the table unloaded.
19. Clock skew: a row a few seconds before its holder's creation is kept at entry and is no suspect in the sweep.
20. No double burn: a bag whose character has a preload reserved, or was written since the read was queued, is left to
    its entry; a burn marks the character written, so an earlier-queued preload reads again.
21. (HB-0890) A suspect whose rows all prove its own is not marked written; a burned one is, one prune barrier is
    queued, and the prune forgets the entry unless the character was written again since.
22. (HB-0890) Enforce on: a refused entry opening puts the burned reused-id balance back and the settle adopts it away
    (bag stack and balance stay the player's own) and clears the marks; refusing that settle re-marks the posted key
    and not an equal one, and after a reload re-marks nothing; an injected drift after it is enforced; the
    control, the same refusal unmarked, has the settle grant it. Self-test 21 runs the queued prune barrier's own
    completion.
23. (HB-0890) A preload written behind its read is read again and reserved from that read; at `preload_rereads_max` it
    answers `server_error`; a cancel or a closed link while the re-read is queued reserves nothing and reads nothing.

## 5. Crash safety
Every posting is in its move's unit; absolute overwrites replay the same values. The one window where the DB
identity is off (a refused delta already written by a later unit, before the fix lands) cannot be detected until
the next audit (4.10), which closes it with an adjustment; it never changes a player's stack. The mirror is rebuilt from the DB at boot and entry.

## 6. Findings
F1 (existing, low): a script-raised gold pickup removes the pile with `left < 0` in `take_top_ground_item`, minting
the raise. Fixed in this build: `on_gold_gaining` refuses a raise at pickup (PM ruling 2026-11-07: keep the refusal).

## 7. Decisions (settled by the PM unless noted)
D1 account model sect. 1. D2 absence = 0, held by the DB (C2). D3 grace (`ledger.enforce = false`) on DEV; enforce
after a soak with no unexplained grace rows (the user's call). D4 overdraft refusal on in both modes. D5 no posting
journal. D6 no batching in this build. D7 the audit and orphan sweep are 4.10 (HB-0889). D8 the statistic uses `placed_by_character_id`.
D9 the login server never writes the ledger. D10 no GM bypass in enforce mode. Open: S6 (sql to accept).

## 8. Risks
- R1 The check is only as independent as the chokepoint: a path that posts and writes the same wrong amount is not
  caught. A self-test asserts every path in 4.7 posts.
- R2 Enforce mode with a missed path removes legitimate units. Grace first.
- R3 Compensations must re-write touched balances; a miss shows as drift at the next audit (4.10).
- R4 The mirror lifetime of a left character's bag while parking / escrow exists.
- R5 Ledger-internal drift is found by the audit (4.10) at boot and every `ledger.audit_minutes`, not as it happens.
- R6 `max_stack` flips move types in and out (S6); a flip is a burst of openings or retirements at the next loads.
- R7 +20% worker time per shot (derived); stress-test before release.
- R8 Deleted characters' balances stay until the next orphan sweep (4.10), at most one cycle.
- R9 (review finding 4, left as is) A holder loaded and wholly forgotten between a sweep read's enqueue and its
  completion, and written in between, would have the rows as read burned, older than the table's. No flow reaches it
  (a gone holder cannot be loaded); were one to, the next audit reads the drift and adjusts it.
- R10 Before enforce (4.10) - RESOLVED 2026-11-07 (HB-0890):
  (a) a suspect whose rows all prove its own still moved its character's write serial. Resolved:
  `burn_predating_balances` returns whether it burned, and `finish_ledger_orphan_sweep` names only those characters
  (self-test 21); a preload behind any burn now reads again instead of failing (4.10, 23).
  (b) `m_character_last_write` gained one entry per swept deleted character, never pruned. Resolved: the
  `job_write_prune` barrier behind the burn forgets entries still at the burn's serial (4.10, self-test 21).
  (c) a refused entry `ledger_open` unit put the predating balances back, and in enforce mode the settle DID trust
  them (self-test 22's control grants them). Resolved: `distrust_on_refusal` marks the keys and `correct_ledger`
  adopts instead of enforcing them (4.10 "Refused entry opening", self-test 22); one residual window is named there.
