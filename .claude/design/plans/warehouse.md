# Warehouse (HB-0896) - the plan

Item storage kept by Howard, the warehouse keeper. This file holds the user's decisions (2026-11-08) and the design;
the packet, schema and rule contracts the agents build against are in `warehouse_contracts.md`. Status: designed, no
code written.

Contents: 1 Decisions - 2 The dialog - 3 Capacity stages - 4 Moving items - 5 Storage model - 6 Phases - 7 Tests

## 1. Decisions (user, 2026-11-08)

- **Opened at Howard**, through his NPC conversation (a new offering, like his shop counterparts). Walking away or
  closing the conversation closes the warehouse.
- **List layout**: rows of icon, name and count with a scrollbar, in a content box titled "Warehouse".
- **Two tabs, Character and Shared**, hanging below the bottom-left of the frame like every dialog's tabs. Character is
  one storage per character; Shared is one storage for the whole account, open to every character on it.
- **Shared takes anything** a character can store, gold included.
- **Capacity grows in stages bought from Howard.** The stages live in a database table: zero or N stages, each adding
  slots and costing an amount of one resource item. No size or price is hardcoded. Character and Shared track their
  stage separately (each character buys its own; the account buys Shared once).
- **Footer: Sort and Expand**, small buttons. Expand shows the next stage's price (the cost item's icon and amount).
- **Capacity shows at the top as stage cells** (style D): a cell for the base and one per stage showing its size;
  bought cells filled, unbought cells carry the kit lock glyph, the next one to buy has a gold rim. Above it,
  "Stored N / owned".
- **Buying a stage plays the Burst animation** (B): the cell flashes and pops with rings, "+25" floats up, the count
  ticks up, then the gold rim moves to the next cell.
- **Moving items**: drag and drop both ways; with the warehouse open, double-click a bag item to store it,
  single-click a warehouse row to take it out. Every stack move, in or out, asks for an amount (the drop amount
  prompt); holding Shift moves the whole stack with no prompt. Whole items never prompt.
- **Accepted PM calls** (contracts F): Sort is a client-side view order; the stage cells and Burst are a UI kit piece;
  Expand reuses an existing sound.

Mockups, built from the real kit art, item icons and fonts (`working/analysis/warehouse/`, local only):
`warehouse_list.png` (the dialog), `warehouse_stage_styles.png` (the six capacity styles; D chosen),
`warehouse_expand_anim.gif` + `warehouse_expand_steps.png` (the three animations; B chosen).

## 2. The dialog

- `warehouse_dialog`: a `closable_dialog` and `item_drop_target`, pages Character and Shared on the base `tab_strip`
  (as `shop_dialog` does with buy / sell / repair).
- No paging (user ruling, 2026-11-08): one scrollable list of every row in the tab, and only the rows in view are
  drawn (culled to the scroll window, never a draw per stored row).
- Top band: "Stored N / owned" and the stage cells. Body: a `row_list` of `item_row` cards (icon, localized name,
  count right-aligned in the kit gold label ink) in a `scroll_view`. Footer: Sort and Expand.
- Expand disabled (kit disabled state, no price) when the tab has no further stage; it opens a kit confirm popup naming
  the slots and the price before it sends anything.
- Sort orders the list by item type, then name. It is a view order on the client, not stored (contracts F.1).
- A row being moved (amount prompt open) is held: faded and fully disabled, per the held-items rule.
- Every string comes from `lang.json`; item names come from the client item cache, raw when unlocalized.

## 3. Capacity stages

- One table, `hb_world.warehouse_stages`: per tab, the base (stage 0, no cost) and stages 1..N, each with the slots it
  adds and its cost (item id + quantity). Read at boot and on content reload.
- The bought stage is stored per tab: `characters.warehouse_stage` (Character) and `accounts.warehouse_stage`
  (Shared). 0 = base only.
- Capacity counts ROWS: a stack is one slot, gold included. A stage removed from the table later never deletes items:
  a warehouse over its capacity keeps everything and simply refuses new rows until it is under again.
- Buying: the server checks the open interaction, that the next stage exists, and that the bag holds the cost; then one
  write unit takes the cost (a ledger burn to the world sink for a stackable cost) and raises the stage.

## 4. Moving items

- Store: bag -> the open tab. A stackable merges into an existing stack of the same item (and colour) in that tab up to
  its max stack, the rest takes a new row; a whole item always takes a new row.
- Take: tab -> bag, onto a free bag position the server picks (as a mail take does); refused when the bag is full.
- Stacks ask for an amount on the client (`quantity_dialog`), Shift skips the prompt and moves the whole stack; the
  server clamps.
- Equipped items cannot be stored (unequip first); items held by another dialog are already untouchable.

## 5. Storage model

- `hb_player.player_items`, `location = 2`. Character tab: `character_id` = the character. Shared tab:
  `character_id IS NULL`, `account_id` = the account. Both survive in the table exactly as the schema already allows.
- **Fix first**: the world session load today puts a location-2 row with a `character_id` into the BAG
  (`world_runtime_sessions.cpp` skips only mail). Storage rows load into their own session list instead, and the
  account's NULL-character rows are loaded on entry (or on first warehouse open).
- Ledger: the existing `ledger_holder::storage` (keyed by account id) covers both tabs; new move kinds `store` and
  `take`. Whole items keep `item_provenance.holder_kind = player_items` and get a handoff stamp on every move, exactly
  as a mail attachment does.

## 6. Phases

1. **Contracts agreed** (`warehouse_contracts.md`): sql <-> server on the schema, client <-> server on the packets.
2. **sql**: schema (stages table, the two stage columns, offering kind 10), the stages seed and Howard's offering.
3. **server** (after 2's schema is in the model): the session-load fix, open / store / take / expand handlers, ledger
   and provenance, content reload of the stages, self-tests.
4. **client** (parallel with 3 once A is agreed): the dialog, the stage-cell kit piece and Burst, network, lang keys,
   double-click / click / drag routing.
5. Review (one per change set), build, deploy, then the core tests (sect. 7); extra tests offered as a pick-list.

## 7. Core tests (scripted, after deploy)

- Open at Howard; walking away closes it.
- Store and take a whole item and a stack, both tabs; partial stack with an amount; merge into an existing stack.
- Full warehouse refuses; full bag refuses a take.
- Buy a stage: cost leaves the bag, the stage and capacity rise, the cells and price update; the last stage disables
  Expand.
- Shared tab: store on one character, take on another character of the same account.
- Ledger: no corrections after a session of moves; the audit stays clean; provenance stamps on whole-item moves.
- Relog: everything is where it was.
