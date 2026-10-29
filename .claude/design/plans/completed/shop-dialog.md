<!-- RECOVERED 2026-09-08. Do not re-retire this file into working/reference/historical/. -->

> **RECOVERED FROM A GITIGNORED TREE, 2026-09-08.** This plan was retired to
> `working/reference/historical/docs/plans/` under the pre-2026-09-05 rule, which sent finished plans somewhere
> **gitignored** - so a fresh clone lost it while **eight source comments still cited it**
> (`inventory_panel.h:47`, `in_game_screen.cpp:3836/6882/10943/11030`, `in_game_screen.h:1428`,
> `npc_dialogue_bar.cpp:205`, `ui_colors.h:61`). The 2026-09-08 project review found those citations
> resolving to nothing.
>
> **It was recovered rather than repointed because there is no successor.** The other three retired
> plans had one - `npc-dialogue.md` and `sound-system.md` both have `.claude/design/decisions/` counterparts,
> and `leveling-and-experience.md` has `progression-and-stats.md`. This one does not, and **durability
> and repair are documented nowhere else in the repo**: a search for "durabilit" across all of
> `.claude/design/decisions/` returns zero hits. Its Phase 2a is the only record of that design, and it is what
> every one of those eight citations points at.
>
> **Two caveats for the reader.** Its internal paths predate the 2026-07-08 reorg
> (`projects/client/...`, `docs/plans/...`, `docs/coding_standards.md`) - remap them via
> `.claude/design/decisions/foundations.md`. And its status line describes Phase 1 as built with 2-3 open; all
> phases have since shipped, which is why it now sits in `completed/`. Sort by the code, not by the
> status line (`.claude/docs/documentation_standards.md` sect. 7).

---

# Shop (buy / sell / buy-back / repair) - implementation plan

Status: **ALL PHASES BUILT** (see the banner above). As written then: Phase 1 (client UI) built and design-approved; phases 2-3 (durability, data model, cache, wire, server, and wiring the built UI to the server) were the brief for Fable 5.

Follow `docs/plans/npc-dialogue.md` (now `decisions/` counterpart; see the remap caveat above) + the NPC dialogue slice as the **template**: a shop is opened from an NPC
offering exactly the way a talk is, so the open flow, the cache/wire conventions, and the server structure all
mirror it. Obey `docs/coding_standards.md` (snake_case, Allman/tabs, `DEF_CLAUDE_TESTING` gating, lang.json for
all UI text, the UI kit, `hb::log`, migrations append-only one-file-per-version, backups before edits, git
read-only).

---

## Phase 1 - the client UI (DONE; do NOT rebuild, only WIRE)

Files (all built + approved): `projects/client/shop_dialog.{h,cpp}`, `shop_confirm_dialog.{h,cpp}`,
`shop_test_screen.{h,cpp}` (a `DEF_CLAUDE_TESTING` harness, `--start-screen shop-test`). The dialog base gained
a reusable fixed **top header band** (`page_header_height`/`render_page_header`/`handle_page_header_event`) +
`cursor_over_panel()` - both generic, default-off.

`shop_dialog` is a `closable_dialog` + `item_drop_target`, 420x392, tabbed **Buy / Sell / Repair** with the tab
strip built from capability flags. It is fully **data-driven**: the owner feeds it and wires callbacks. The
`shop_test_screen` currently wires these to local placeholder state; **Phase 3 re-wires the same setters to the
server** (the UI does not change).

Feed API (already exists - do not change signatures):
- `set_wearer_sex(int)`, `set_gold(int)`
- `set_capabilities(bool can_buy, bool can_sell, bool can_repair)` - drives which tabs show (Buy + Sell assumed
  present; Repair is the optional tab, hidden when `can_repair` is false).
- `set_stock(span<shop_stock_entry>)` where `shop_stock_entry { panel_item item; int buy_price; }` (Buy list).
- `set_sold(span<shop_sold_entry>)` where `shop_sold_entry { panel_item item; int sale_value; }` (Sell + buy-back).
- `set_repair_all_cost(int)` (shown by the Repair-All button).
- `set_skip_sell_confirm(bool)` (the sell confirm's "skip this dialog" preference).

Callbacks the owner wires (the dialog calls them; the OWNER performs the money/item move):
- `set_buy_handler(void(int stock_index, int quantity))`
- `set_sell_handler(void(uint64 guid))` + `set_sell_item_resolver(bool(uint64 guid, panel_item& out, int& sale))`
  (fills the sell-confirm display) + `set_skip_change_handler(void(bool))`
- `set_buyback_handler(void(int sold_index))`
- `set_repair_handler(void(uint64 guid))`, `set_repair_all_handler(void())`,
  `set_repair_resolver(bool(uint64 guid, panel_item& out, int& cur, int& max))` (fills the repair-slot display).

Buy-back price is `shop_buyback_price(sale_value) = round(sale_value * 1.15)` (a shared constant to promote to
`shared/game`). Price display helper `draw_gold_price(..., int price, bool affordable)`: `-1` draws nothing,
`0` = "Free", `>0` = coin + value, RED when `!affordable`. Gold coin = the gold item's own icon (server item
id 12, display_id 32) - `gold_display_id` is a phase-1 placeholder; phase 2 reads it from the item cache.

Deferred to a later pass (do NOT do now): the **lock/ghost-in-origin** treatment (an item sitting in the repair
slot shows faded + locked in the inventory / on the paper doll, un-interactable, restored on close). The repair
slot currently holds a copy; leaving the tab or closing returns it. This is a general "locked item" feature.

---

## Phase 2a - basic durability (the repair foundation)

- `items.max_durability` (world.db `items` ALTER, `INTEGER NOT NULL DEFAULT 0`; **0 = indestructible**, e.g.
  consumables/resources). Seed **1000 for every equippable item** (weapons/armor/clothing) - user's rule for now.
- Per-instance `current_durability` on the **owned-item store** (the per-character inventory item rows; locate
  it - likely player.db). A freshly created/bought item starts at its `max_durability`.
- **Wear**: decrement `current_durability` on combat events - the attacker's equipped WEAPON on a landed hit,
  and a defender's worn ARMOR piece when hit (a small amount, e.g. 1 per event; tunable constant). Integrate in
  the server combat path (locate `handle_attack`).
- **Broken (0 durability) = UNUSABLE** (user's call): the item auto-unequips the moment it breaks, and cannot be
  equipped or used until repaired. The server rejects equipping / using a 0-durability item; the client blocks
  it up front + reads it red. Add the broken-item gate to the equip + use paths (alongside the existing sex /
  equippable checks).
- **Wire it to the client**: the per-instance inventory item the client already receives (the `inventory_update`
  stream -> the client `panel_item`) gains `current_durability` + `max_durability`. Add both to the wire item
  struct + codec and to `panel_item` (`projects/client/inventory_panel.h`) so the client can show durability +
  gray a broken item. (The item DEFINITION's `max_durability` also rides the item cache - see 2d.)
- **Repair cost** (shared formula, so the client display + the server charge agree; put in `shared/game`):
  `cost = ceil((max - cur) / max * sell_price * repair_rate)` - value basis is **`items.sell_price`** (user's
  call; every item has one, default 100), `repair_rate` a tunable (~0.5 => a fully-broken item costs ~half its
  sell value). Repair-all cost = the sum over the player's damaged equipped + carried items.

## Phase 2b - shop data model (world.db)

New migrations (append-only, next free number; one file per version):
- **items pricing**: `ALTER TABLE items ADD COLUMN sell_price INTEGER NOT NULL DEFAULT 100;` +
  `ADD COLUMN buy_price INTEGER NOT NULL DEFAULT -1;`. Rules: `sell_price 0` = not sellable; `buy_price -1` = not
  buyable, `0` = free, `>0` = priced.
- **shops**: `CREATE TABLE shops (id INTEGER PRIMARY KEY, internal_name TEXT NOT NULL, can_buy INTEGER NOT NULL
  DEFAULT 1, can_sell INTEGER NOT NULL DEFAULT 1, can_repair INTEGER NOT NULL DEFAULT 0);`
- **shop_items** (the buyable listing per shop): `CREATE TABLE shop_items (id INTEGER PRIMARY KEY, shop_id
  INTEGER NOT NULL REFERENCES shops(id), item_id INTEGER NOT NULL REFERENCES items(id), sort_order INTEGER NOT
  NULL DEFAULT 0);` (buy price comes from `items.buy_price`; a per-shop price override is a future column).
- **NPC -> shop link**: an NPC's shop button is an `npc_offerings` row with `kind = offering_kind::shop (2)` and
  `ref_id = the shop_id`. (The offering table already has `ref_id`; `offering_kind::repair (4)` is now UNUSED -
  repair is a shop flag, not a separate offering.)

Seed (the earlier NPC trim removed feature offerings; re-add the shop offering + author two shops):
- **Marta** (`shopkeeper_weapon`) = shopkeeper: a shop `can_buy=1, can_sell=1, can_repair=0` + `shop_items` (the
  weapons/armor she sells) + a `npc_offerings` row `kind=shop, ref_id=<Marta's shop>`.
- **Tom** (the smithy) = blacksmith: a shop `can_buy=1, can_sell=1, can_repair=1` + `shop_items` + the shop
  offering. **Tom is the ONLY repair-capable shop.**
- Price the seeded stock (`buy_price` > 0 on Marta's/Tom's `shop_items`; `sell_price` stays the 100 default) and
  give every equippable item `max_durability = 1000`.

## Phase 2c - buy-back persistence (gamedata.db)

- `CREATE TABLE buyback_history (id INTEGER PRIMARY KEY, account_id INTEGER NOT NULL, character_id INTEGER NOT
  NULL, item_id INTEGER NOT NULL, quantity INTEGER NOT NULL, sale_value INTEGER NOT NULL, sold_at INTEGER NOT
  NULL);` + index on `(account_id, character_id)`. Cap **12 per character** (a 13th sale sells but is NOT
  tracked -> "buy-back no longer possible"). Each sale also writes an `hb::log` audit line. gamedata.db is
  regenerable, so NO cross-db FK; orphan rows on character delete are acceptable. (User's explicit call:
  gamedata.db over player.db - persistence is a nice-to-have here.)

## Phase 2d - cache + wire

- **Item cache row** (`projects/shared/net/protocol.h`, the `cache_resource::items` struct ~L855): add
  `buy_price`, `sell_price`, `max_durability` (+ any repair-relevant field). Update the blob codec + the server
  item load so the client's item cache carries pricing + max durability (the client resolves a stock/sold/repair
  item's price + durability from its item cache).
- **Wire messages** (ids `0x00E7+`, right after the NPC block `0x00E0-0x00E6`; mirror the `npc_*` message
  structs + codecs):
  - `shop_open_request` (client): I picked a shop offering (its `ref_id` = shop_id) -> open it.
  - `shop_open` (server): flags (`can_buy/sell/repair`), the buyable list (`shop_items` x `items`: item_id,
    buy_price, the display fields), and the character's `buyback_history` list.
  - `shop_buy_request` (client): buy quantity N of a shop item.
  - `shop_sell_request` (client): sell bag item (guid).
  - `shop_buyback_request` (client): buy back a `buyback_history` row (id).
  - `shop_repair_request` (client): repair one item (guid), or repair-all (a flag).
  - `shop_state` (server): the buy-back list changed (after a sell/buy-back) -> the new list. Item + gold moves
    ride the EXISTING `inventory_update` + gold-update messages.

## Phase 2e - server logic

Mirror `dialogue_service` + the `npc_interact_*` handlers (the shop-open flow is the talk-open flow). Every shop
action re-validates the player is still in interaction range of the shop's NPC (as talk does).
- **open**: the picked offering is `kind=shop` -> load the shop (flags) + `shop_items` joined `items` +
  the character's `buyback_history`; send `shop_open`.
- **buy**: item is in the shop + `buy_price >= 0` (not -1) + gold `>= buy_price*N` + bag space -> debit gold
  (0 = free), add N items at full durability, stream inventory + gold.
- **sell**: item owned + `sell_price > 0` -> remove it, credit `sell_price` gold, insert a `buyback_history`
  row if the pool `< 12`, log the audit, stream inventory + gold + `shop_state`.
- **buy-back**: row exists + gold `>= round(sale_value*1.15)` -> debit gold, re-add the item, delete the row,
  stream inventory + gold + `shop_state`.
- **repair**: the shop `can_repair` + item owned + damaged + gold `>= repair_cost` -> set `current_durability =
  max`, debit gold, stream inventory + gold. Repair-all: sum the damaged equipped + carried items, charge the
  total, restore them all.

---

## Phase 3 - wire the built UI to the server

- `in_game_screen`: register the shop window in the dialog manager (a `dialog_id::shop`). On `shop_open`, feed
  it `set_capabilities` + `set_stock` + `set_sold` + `set_gold` + `set_wearer_sex` + `set_repair_all_cost`; wire
  the callbacks (`set_buy_handler` -> `shop_buy_request`, `set_sell_handler` -> `shop_sell_request`,
  `set_buyback_handler` -> `shop_buyback_request`, `set_repair_handler`/`set_repair_all_handler` ->
  `shop_repair_request`); refresh on `shop_state` + `inventory_update` + gold updates. The `sell_item_resolver`
  + `repair_resolver` read the client's own live inventory (now carrying durability) for the dropped item's
  name / value / durability.
- **NPC offering menu**: when the player picks a "Shop" offering (`kind=shop`), send `shop_open_request` instead
  of entering the talk tree (extend the `npc_offering_request` path). Surface the shop offering button again
  (the trim hid the feature topics; the shop offering is now real).
- Keep `shop_test_screen` working as a `DEF_CLAUDE_TESTING` harness (placeholders); the real path is the
  in-game one.
- Do NOT implement the lock/ghost-in-origin (deferred).

## Verification

- Migrations apply; server boots; world.db + gamedata.db + player.db `user_version` bump.
- In-game: talk to **Marta** -> Shop -> **Buy + Sell** only; buy an item (gold debits, item appears full
  durability); sell a bag item (gold credits, shows in Sell); buy it back (gold debits, item returns). Talk to
  **Tom** -> Shop -> **Buy + Sell + Repair**; take combat damage (durability drops; at 0 the item breaks +
  auto-unequips + reads red + is blocked from re-equip); drop it in the repair slot -> repair (durability
  restored, gold debits, it becomes usable again); Repair-All repairs the set. Restart -> the buy-back list
  persists (gamedata), durability persists (player.db).
- Prices show red when unaffordable; a full item can't be sold/repaired for nothing (guard `sell_price>0`,
  `cost>0`).
- Changelog: add ONE player-facing entry when the in-game shop is reachable (per `docs/changelog_format.md`).
