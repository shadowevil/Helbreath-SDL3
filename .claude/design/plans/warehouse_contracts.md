# Warehouse (HB-0896) - the contracts

The contracts the sql, server and client agents build the warehouse against. The user decisions are in `warehouse.md`
(the plan), and this file does not reopen them. Ids were measured on 2026-11-08 on branch `dev-57-warehouse` (grep of
`src/`); re-check them before writing if another branch lands first.

Contents: A packet contract - B schema contract - C rules - D id allocation - E work split - F judgement calls

## A. Packet contract (client <-> server)

### A.1 Messages

The last client-facing id is `0x0248` and `0x0249`-`0x025F` are free (measured). The last `notice_code` is 84
(`special_item_unequipped`). Every message below is owner-only and immediate; nothing goes to viewers, so nothing scales
with the crowd and no stress test is owed. A tab changes by ONE snapshot of that tab, never a message per row
(`coding_standards/wire-data-logging.md` sect. 11).

| id | name | direction | purpose |
|---|---|---|---|
| 0x00E2 | `npc_offering_request` (existing) | client -> server | the player picked Howard's Warehouse offering |
| 0x0249 | `warehouse_open_request` | client -> server | open the warehouse on this offering (as `shop_open_request`) |
| 0x024A | `warehouse_open` | server -> owner | both tabs' snapshots and the stage tables; open the dialog |
| 0x024B | `warehouse_store_request` | client -> server | move `quantity` of bag item `guid` into tab `tab` |
| 0x024C | `warehouse_take_request` | client -> server | move `quantity` of warehouse row `guid` into the bag |
| 0x024D | `warehouse_expand_request` | client -> server | buy stage `next_stage` of tab `tab` |
| 0x024E | `warehouse_tab_update` | server -> owner | one tab's fresh snapshot after a change; says if a stage was just bought |
| 0x024F | `warehouse_closed` | server -> owner | the interaction ended (walked away, conversation closed); close the dialog |
| 0x00A3 | `inventory_update` (existing) | server -> owner | the bag after a store / take / expand |
| 0x00A9 | `action_notice` (existing) | server -> caller | a refusal (A.3) |

Declare them in `message_id` outside the `DEF_CLAUDE_TESTING` block with
`// HB-0896 warehouse (layouts at the structs). Ids MEASURED free on 2026-11-08.`

### A.2 Structs (protocol.h style: snake_case fields, `serialize` / `deserialize`, little-endian, count-prefixed lists
bounded by a named max; trailing bytes refused)

```cpp
// warehouse tab on the wire and in hb_world.warehouse_stages.tab. Wire enum: stable values.
enum class warehouse_tab : std::uint8_t
{
	character = 1, // this character's own storage (player_items.character_id = the character)
	shared = 2,    // the account's storage (player_items.character_id IS NULL)
};

// The most rows one tab may ever send: the server refuses a stages table whose base + every stage exceeds it.
inline constexpr std::size_t warehouse_rows_max = 1000;
// The most stages one tab may define (stage 0, the base, not counted).
inline constexpr std::size_t warehouse_stages_max = 32;

struct warehouse_stage_entry
{
	std::uint16_t slots = 0;          // slots this stage adds (stage 0: the base size)
	std::uint32_t cost_item_id = 0;   // hb_world items.id paid for it; 0 for stage 0
	std::uint32_t cost_quantity = 0;  // how many; 0 for stage 0
};

struct warehouse_tab_state
{
	warehouse_tab tab = warehouse_tab::character;
	std::uint8_t bought_stage = 0;                    // 0 = base only
	std::vector<warehouse_stage_entry> stages;        // [0] = base, then 1..N; bounded by warehouse_stages_max + 1
	std::vector<inventory_item> rows;                 // the stored rows in the SQL load order (user ruling 2026-11-08:
	                                                  // no server-side sorting); bounded by warehouse_rows_max
};

// 0x024A server -> owner. Layout: u32 offering_id, tab_state character, tab_state shared.
struct warehouse_open { u32 offering_id; warehouse_tab_state character; warehouse_tab_state shared; };
// 0x0249 client -> server. Layout: u32 offering_id.
struct warehouse_open_request { u32 offering_id; };
// 0x024B client -> server. Layout: u64 guid, u32 quantity (0 = the whole stack), u8 tab.
struct warehouse_store_request { u64 guid; u32 quantity; warehouse_tab tab; };
// 0x024C client -> server. Layout: u64 guid, u32 quantity (0 = the whole row), u8 tab.
struct warehouse_take_request { u64 guid; u32 quantity; warehouse_tab tab; };
// 0x024D client -> server. Layout: u8 tab, u8 next_stage (must be bought_stage + 1; a stale click is refused, never
// double-charged).
struct warehouse_expand_request { warehouse_tab tab; u8 next_stage; };
// 0x024E server -> owner. Layout: tab_state, u8 stage_bought (0 = none; else the stage just bought: play Burst on it).
// Named warehouse_tab_update (2026-11-08): `warehouse_tab` is the enum above.
struct warehouse_tab_update { warehouse_tab_state state; u8 stage_bought; };
// 0x024F server -> owner. Empty payload.
struct warehouse_closed {};
```

`inventory_item` is the existing bag row (guid, item_id, quantity, colour, durability, ...); its `location` reads 2
and its position fields are ignored for storage rows.

### A.3 Refusals (`notice_code`, appended; never renumber)

| value | name | when |
|---|---|---|
| 85 | `warehouse_full` | a store needs a new row and the tab is at capacity |
| 86 | `warehouse_no_stage` | expand on a tab with no further stage, or `next_stage` is stale |
| 87 | `warehouse_cannot_afford` | the bag holds less than the stage's cost |
| 88 | `warehouse_bag_full` | a take has no bag room |
| 89 | `warehouse_not_open` | any request without an open warehouse interaction |

Each gets its `lang.json` entry in the same change (no raw keys). Equipped and held items are refused with the
existing codes the bag already uses.

## B. Schema contract (sql <-> server)

Schema is code in `src/schema/models/{world,player}_model.cpp`; data goes in `stage/server/db/*/data/` migrations with
the `-- release:` header (next numbers measured: world `0215`, player `0010`). Columns go inside their purpose group,
never appended.

- **`hb_world.warehouse_stages`** (new): `id` PK; `tab` (1 character, 2 shared; CHECK 1..2); `stage` (0..32; UNIQUE with
  `tab`); `slots` (> 0); `cost_item_id` (NULL on stage 0, else an `items.id` FK); `cost_quantity` (NULL on stage 0, else
  > 0). CHECK: stage 0 <=> no cost. Stages of a tab are contiguous from 0 (the server refuses a gap at boot).
- **`hb_player.characters.warehouse_stage`** (new, default 0, >= 0) and **`hb_player.accounts.warehouse_stage`** (new,
  default 0, >= 0): the bought stage of the Character and Shared tabs.
- **`hb_world.npc_offerings`**: `offering_kind` gains `warehouse = 10`; widen the kind CHECK to 1..10 with a
  `retire_check` for the old range, as the model already does. A warehouse offering carries no typed reference column.
- **`hb_player.player_items`**: no change. `location = 2` and a NULL `character_id` are already allowed.
- **Data** (world): seed `warehouse_stages` with placeholder values the user will tune - both tabs base 50, six stages
  of +25 costing gold 5,000 / 10,000 / 20,000 / 40,000 / 80,000 / 160,000 - and give Howard (creature 55) a Warehouse
  offering (`npc_offerings` id 4115, kind 10). Corrected 2026-11-08 (sql report): `npc_offerings` has no label column;
  the client labels offerings from its own lang keys (`npc.offering.*`, `npc_dialogue_bar.cpp`), so the client adds
  `npc.offering.warehouse` and a kind-10 case there.

## C. Rules (server)

- **C.1 Open**: as `handle_shop_open` - an open interaction with this NPC, the offering is kind 10. The warehouse lives
  inside the interaction: `end_npc_interaction` sends `warehouse_closed`. Every later request re-validates (as
  `validate_shop_action`) and refuses with `warehouse_not_open`.
- **C.2 Session**: storage rows never enter `session.inventory`. The character's location-2 rows and the account's
  NULL-character rows load into a session warehouse list (fix in the world session load, which today skips only mail).
- **C.3 Shared tab, one holder**: FIRST verify whether one account can have two characters in the world at once
  (unverified 2026-11-08). If it can, the Shared tab is held by the first session that opens it and refused to others
  until that session leaves; if it cannot, say so in the report and no lock is needed.
- **C.4 Store**: the bag item exists, is not equipped or held, `quantity` clamps to the stack. A stackable merges into a
  same-item same-colour row of the tab up to `max_stack`, the remainder takes a new row; capacity counts rows after the
  merge. One write unit: the row updates (`location`, `character_id`, `quantity`), `ledger_move(bag -> storage)` with
  kind `store` for a stackable, `provenance_handoff` + `watch_handoff` for a whole item, `must_match` conditions on the
  source row, `on_refused` restores memory. Then `warehouse_tab` + `inventory_update`.
- **C.5 Take**: the mirror, kind `take`; the server picks the bag position (as a mail take); `warehouse_bag_full` when
  none.
- **C.6 Expand**: `next_stage == bought_stage + 1` and it exists; the bag holds the cost; one write unit takes the cost
  (a `ledger_burn` to the world sink for a stackable cost; a whole-item cost is consumed with its provenance closed)
  and raises the stage column; then `warehouse_tab{stage_bought}` + `inventory_update`.
- **C.7 Over capacity** (a stage removed or shrunk, or overflow rows from a refused store) - REPLACED 2026-11-08
  (HB-0897, user: "if we detect a warehouse overcapacity, mail remaining contents"): when a character opens the
  warehouse, each tab's rows past capacity - the NEWEST, i.e. the tail of the SQL load order, never a server-side sort -
  are mailed to the opener as "Items returned" system letters (the HB-0893 split: five rows a letter, a gold row one of
  them), before the window is sent. The Shared tab is mailed only while the opener holds it. One atomic unit per letter,
  rows held until it lands, a refusal puts them back at the tail.
- **C.8 Ledger**: add `storage_of(account_id)` and a storage `ledger_actual`; new `ledger_move_kind` values `store` and
  `take` (append; `cause_of` maps them past the existing causes). The audit stops listing storage as an orphan.
- **C.9 Content reload**: `warehouse_stages` joins the `content_reload.cpp` table list; validation as at boot.

## D. Id allocation (measured 2026-11-08)

| what | value |
|---|---|
| message ids | 0x0249-0x024F |
| notice codes | 85-89 |
| `offering_kind::warehouse` | 10 |
| `warehouse_tab` | 1 character, 2 shared |
| `ledger_move_kind` | `store`, `take` appended |
| `dialog_id::warehouse` | appended to `dialog_id.h` |
| world migration | 0215; player migration (if any data) 0010 |

Every new value goes to the wiki session with its table, column and defining file (magic-values rule).

## E. Work split

- **sql**: B (models + the world data migration). Reports the schema it wrote; never touches gameplay code.
- **server**: A.1-A.3 server side, C.1-C.9, self-tests for store / take / merge / capacity / expand / stale expand /
  ledger and provenance; the session-load fix lands with its own self-test.
- **client**: A client side, `warehouse_dialog`, the stage-cell kit piece and Burst, Sort, the confirm popup, lang keys,
  routing (double-click a bag item to store while the warehouse is open; click a row to take; drag both ways; every
  stack move asks the amount, Shift moves the whole stack - F.2).
- Order: sql first (schema in the model), then server and client in parallel against A.

## F. Judgement calls (PM recommendations; the user may overrule)

- **F.1 Sort is a view order**, client-side only, by item type then name; not stored, no message (accepted). The
  default order is the SQL order the server sends the rows in (user ruling, 2026-11-08: "Order should be SQL order when
  bulk sent"); the server never sorts. The load SQL orders rows `ORDER BY stored_at, guid` (user, 2026-11-08: "when
  stored"; `player_items.stored_at` is Unix seconds, set on store and top-up, NULL outside the warehouse, indexed with
  `(account_id, location, stored_at, guid)`), so the most recently stored or topped-up rows sit at the end; memory keeps
  the same order (a store or merge moves the row to the tail; a partial take leaves it in place), and "newest" for C.7
  is that tail.
- **F.2 Every stack move asks for an amount** (user ruling, 2026-11-08, replacing the PM's "click takes the whole
  stack"): store and take, by any gesture (double-click, click, drag), open the amount prompt for a stack of more than
  one. Holding **Shift** with the gesture moves the whole stack with no prompt. Whole items never prompt.
- **F.3 Stage cells and Burst are a kit piece** (`stage_cells` in `ui_layout`), not dialog-local: any future upgradable
  container (bag size, a guild vault) would use them (kit rule: the test is future use).
- **F.4 Placeholder prices** in the seed (B) are examples to tune in the table, not a balance decision.
- **F.5 The expand sound** reuses an existing purchase or level-up sound; the client agent proposes which and the user
  picks.
