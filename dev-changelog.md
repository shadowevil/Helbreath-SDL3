## Howard keeps a warehouse: a Character and a Shared tab, stages of extra room bought from him, and stack moves that always ask how many

### SQL
**Added**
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
- Howard's Warehouse offering label (`npc.offering.warehouse`), 22 new `lang.json` keys, notice texts for codes 85-89.

### Project
**Added**
- `.claude/design/plans/warehouse.md` and `warehouse_contracts.md` (HB-0896); mockups under `working/analysis/warehouse/`.

Summary: A warehouse at Howard across SQL (stages table, stage columns, migration 0215), the world server (store / take / expand with ledger, provenance and in-flight holds, session-load fix) and the client (warehouse dialog, stage cells + Burst, compact item rows, costed buttons). (2026-11-08)
