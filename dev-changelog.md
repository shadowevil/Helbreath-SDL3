## Howard keeps a warehouse: a Character and a Shared tab, stages of extra room bought from him, and stack moves that always ask how many

### SQL
**Added**
- Item identity split (HB-0898): `player_items.guid` -> `id` (row key) and a new `item_provenance_id` (FK to `item_provenance.id`, NULL only for stacks; CHECK `ck_player_items_affixed_has_provenance`); `item_provenance.item_uid` -> `id` plus a new `uiid` INT UNSIGNED (CHECK >= 1, plain index until Schemata R53 allows UNIQUE); `item_quarantine` / `ground_items` / `buyback_history` `item_uid` -> `item_provenance_id`; `flag_events.item_uid` -> `uiid`; new `chat_command_log_items.uiid`; new one-row `item_uiid_watermark` (`reserved_through`); `holder_kind` 6 = folded into a stack. Every rename uses `renamed_from`, so values and links are kept. `table_builder::unsigned32`.
- Player data migration `0011_item_uiid_split.sql` (`-- baseline`, after_columns): backfills `uiid = id`, links whole bag rows, seeds the watermark. A fresh player schema runs 0011 only; DEV ran it after 0001-0010. The upgrade needs `--allow-destructive-schema` (new NOT NULL `uiid`, `flag_events` narrowed to uint32).
- `db_migrate_verify.py` X27/X28 name `item_provenance_id`; leg 10 finds a "schema refused" in either server log before its destructive opt-in retry.
- Schemata requirement R53 (hold back a UNIQUE on a column the same run adds), report under `schemata_reports/`.
- `hb_player.player_items.stored_at` (HB-0897): nullable Unix seconds, set while a row is in storage, CHECK `ck_player_items_stored_at_in_storage` (`stored_at IS NULL OR location = 2`), index `idx_player_items_account_stored` `(account_id, location, stored_at, guid)`; player data migration `0010_warehouse_stored_at_backfill.sql` fills stored rows from `last_updated`.
- Facade `row_order` (`src/shared/db/database.h`): `order_term { column, descending }` as a trailing optional order on `select_rows` / `for_each_row`, mapped to Schemata `ReadOptions::order_by`.
- `hb_world.warehouse_stages` (`src/schema/models/world_model.cpp`): the capacity ladder per tab - `tab` 1 Character / 2 Shared, `stage` 0..32 (unique with `tab`), `slots` the slots THIS stage adds (stage 0 = the base size), `cost_item_id` + `cost_quantity` NULL on stage 0 and set on every later stage (table CHECK), `cost_item_id` FK to `items`.
- `hb_player.accounts.warehouse_stage` and `hb_player.characters.warehouse_stage` (default 0, >= 0; `player_model.cpp`): the bought stage of the Shared and Character tabs.
- World migration `0215_warehouse_stages.sql`: both tabs seeded base 50 + six +25 stages costing 5,000 / 10,000 / 20,000 / 40,000 / 80,000 / 160,000 gold (placeholders to tune), and Howard (creature 55) gets a Warehouse offering (`npc_offerings` id 4115, kind 10).

**Changed**
- `npc_offerings.kind` CHECK widened to 1..10 (10 = warehouse) with a `retire_check` for 1..9.

### Server (login/world)
**Added**
- Warehouse (`world_runtime_warehouse.cpp`): open / store / take / expand inside Howard's conversation, wire ids 0x0249-0x024F (`warehouse_open_request`, `warehouse_open`, `warehouse_store_request`, `warehouse_take_request`, `warehouse_expand_request`, `warehouse_tab_update`, `warehouse_closed`), notice codes 85-89, `offering_kind::warehouse = 10` (`shared/game/dialogue.h`), `warehouse_tab` enum, `warehouse_rows_max` 600 (both tabs fit one 48 KiB frame). Rows go out in SQL load order; the server never sorts.
- Each store / take / expand is one atomic write unit: `must_match` row moves, `ledger_move` bag <-> `storage_of(account)` with the new move kinds `store` 8 / `take` 9 (causes 208 / 209), `provenance_handoff` + `watch_handoff` on whole items, a compare-and-swap stage raise and a `shop_charge` burn on expand.
- Rows with a unit in flight are held until a settle job queued behind the unit releases them; every bag-side undo is a delta that composes with later bag changes; a stackable take always tops up or creates a bag row; a whole-item take enters the bag only once its unit lands (counted in `bag_slots_used` meanwhile); expand waits while its cost item is in flight; a refused store's units that no longer fit the bag go to a tab row, never burned; a take spent before its refusal shortens the row with a storage burn.
- Shared tab: per-account storage cache `m_warehouses`, loaded on first open and dropped when the account's last character leaves; one account may have two characters in the world, so Shared is held by the first character whose warehouse is open and released when it closes.
- `warehouse_stages` loaded and validated at boot and on content reload (contiguous from 0, at most 32 stages, total within `warehouse_rows_max` less a 20-row overflow headroom); a reload of the shops or items group closes open warehouses.
- Character delete while another character of the account is online: on the presence answer "absent" the Character tab leaves memory and its stack units burn to `holder_gone`, the character marked unloaded (a reopen means the delete failed: reread, units minted back).
- Over capacity on open (HB-0897): rows beyond a tab's capacity (newest first, the tail in `stored_at, guid` order, only units the storage ledger covers) are mailed to the opener in letters; one unread count per open; a refused letter returns its rows to the tab in stored order and refreshes the current Shared holder.
- Warehouse order (HB-0897): rows load `ORDER BY stored_at, guid`; `stored_at` is set on store and merge top-up and cleared in the same write that moves a row out; memory keeps each tab in the same order (`place_in_stored_order`) for every store, merge and refused store / take / letter. `row_source::select` takes the optional order; `memory_row_store` sorts stably, NULL first.
- Item identity (HB-0898): each item has a row id, a provenance id and a `u32` uiid (`enum class item_uiid`, shared `item.h`) minted from one sequence reserved in blocks of 4,096 through `item_uiid_watermark`, never re-issued (warn under 1% left, error under 0.1%, refuse past 4,294,967,295). `mint_whole_identity` mints every whole item; a hand-off takes a fresh row id and keeps the link. Every row write passes `check_link_rule`; the boot sweep quarantines a breach and the world serves; the HB-0892 S6 step links rows of types turned whole and folds types turned stackable (holder 6). Destroying a whole item is one atomic unit watched by `watch_handoff`: a refusal sends the uiid to the verdict. A whole item's script state keys on its uiid, a stack's on its row id with bit 63. Login character delete removes item rows before their provenance.
- Wire (HB-0898): `inventory_item.guid` -> `id` plus a trailing `u32 uiid` (41 bytes); `shop_sold_row` appends `uiid` (26 bytes); item request fields `guid` / `item_guid(s)` / `tool_guid` / `target_guid` / `rod_guid` / `bowl_guid` -> `*row_id`; `warehouse_rows_max` 600 -> 590. Item `guid` and `item_uid` names are gone from the server (creature ids stay for HB-0899).
- `/removeitem` audit rows (`chat_command_log_items`) carry the removed copy's uiid, as `/createitem` rows do (HB-0898 live test).
- Self-tests `world_runtime_self_test_item_uiid.cpp` (stack rule, uiid blocks and exhaustion, sweep, S6 fold, dupe destroy refused to the verdict, wire round-trips); world self-test 4,193 checks.
- Self-test `self_test_warehouse_overflow` (order, NULL writes, one unread, refusals in stored order, ledger balances).
- Self-tests `self_test_warehouse_wire` and `self_test_warehouse` (session load, store / take / merge / capacity / bag full / expand / stale expand / Shared across characters / in-flight holds / delta undos / overflow / arrival / delete).

**Fixed**
- World entry no longer loads storage rows (`player_items.location` 2) into the bag; they load into the account's warehouse on first open.
- A dropped affix on a stored row resets its durability to the item's base, as mail rows do.

### Client
**Added**
- `warehouse_dialog`: Character / Shared tabs hanging below the frame, "Stored N / owned" and the stage cells on top, one scrollable compact list (only visible rows drawn and hit-tested), Sort (a client-side view order) and Expand with the next stage's price inside the button and a confirm popup.
- Kit piece `stage_cells` (`ui_stage_cells.h/.cpp`): a cell per stage, lock glyph on unbought ones, gold rim on the next, and the Burst animation on a bought stage (`warehouse_tab_update.stage_bought`, sound `stat_gain`).
- Kit extensions: `item_row_density::compact` (30 px rows) and `kit_button` costs (`kit_button_cost`, `render_with_cost`, `costed_width`), sharing one frame-and-label draw with `render`; documented in `ui-kit.md`, `ui-kit/layout-pieces.md`, `ui-kit/buttons.md`.
- Routing: double-click a bag item to store, click a row to take, drag both ways (`drag_source_kind::warehouse_row`); every stack move opens the amount prompt, Shift moves the whole stack; a row with its prompt open is held; a repeated take of a whole row in flight is ignored.
- Item row handles are `row_id` throughout the client (HB-0898); `panel_item` and the tooltip layout key carry the item's `uiid` from `inventory_item` and `shop_sold_row`. Debug builds end a whole item's tooltip with a gray (`ui_colors::secondary_ink`) `UID: N` row; stacks and Release show none. New lang key `item.tooltip.uiid`.
- Opening the warehouse places the bag clear of the dialog (`dialog::place_clear_of`), and moves an already open bag off it (HB-0897).
- Howard's Warehouse offering label (`npc.offering.warehouse`), 22 new `lang.json` keys, notice texts for codes 85-89.

### Project
**Added**
- `.claude/design/plans/warehouse.md` and `warehouse_contracts.md` (HB-0896); mockups under `working/analysis/warehouse/`.
- `.claude/design/plans/item_uiid.md` (HB-0898); HB-0899 filed for renaming creature and NPC guids to `ucid`.

Summary: A warehouse at Howard across SQL (stages table, stage columns, `stored_at`, migrations 0215 and player 0010), the world server (store / take / expand with ledger, provenance and in-flight holds, session-load fix) and the client (warehouse dialog, stage cells + Burst, compact item rows, costed buttons); items gain their own 32-bit uiid split from the row key (HB-0898). (2026-11-08)
