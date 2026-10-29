# inventory limit - plan (HB-0282)

**Status: BUILT (HB-0282 done, verified in game 2026-10-14).** Read-only scope by the server agent, 2026-10-01 (as written then: nothing built). Line
numbers are the tree at `b31297f` (branch `dev-08-fonts-and-config`); database numbers were read from the dev
schemas the same day.

## 1. Intent

The user's ruling (2026-10-01):

> "I would also like to control max inventory"
>
> "The game should be able to send more than 256. Total quantity, and stacked items should count as a
> single item up to it's max stack size, which should be added if not already."

Read as four requirements:

1. The bag limit counts **slots**. A stack is one slot up to the item's max stack size; quantity past it is
   another slot.
2. The limit is a config key the operator controls.
3. The wire carries more than 256 inventory entries.
4. Every item has a max stack size as data, enforced wherever a stack can grow.

## 2. What exists today

### 2.1 The cap and its five sites

`ground_items.inventory_item_max` (`world_config.h:32`, default 50; key table `world_config.cpp:377`, class
`live`; read `world_config.cpp:622`). The dev override `bin/server/worldserver.local.json:26` sets **1000**.

It is measured by `bag_item_load` (`world_runtime.cpp:2880`): the **sum of quantities** of bag-located rows
(`location == 0`), skipping any row whose definition is `item_type::currency`. An unknown definition counts.
Worn and storage rows never count.

| # | Site | Line | Check today | On refusal |
| --- | --- | --- | --- | --- |
| 1 | Pickup | `world_runtime.cpp:3376` | `!is_currency && load + ground quantity > max` | all-or-nothing, `inventory_full` notice, item stays on the ground |
| 2 | Self-grant spell (release gate) | `:6369` | sums every `create_item` outcome on self (largest of each roll group), currency and unknown items skipped at `:6350`; `load + sum > max` | cast refused BEFORE mana is spent, `inventory_full` |
| 3 | Spell grant at impact | `:8367` | `!is_currency && load + outcome.quantity > max` | whole grant skipped, `inventory_full` to the receiver, the cast is already paid |
| 4 | Shop buy | `:10454` | `load + quantity > max` (quantity clamped 1..99, `shop.h:21`) | refused before the charge, `inventory_full` |
| 5 | Buy-back | `:10590` | `load + pooled quantity > max` | refused before the charge, row stays in the pool |

Gold is exempt three ways: `bag_item_load` skips currency rows; sites 1 and 3 skip the check for a currency
definition; site 2 drops currency outcomes from the sum. Sites 4 and 5 have no exemption because currency is
never stocked (`buy_price < 0`) and cannot be sold (`:10502`), so it never reaches the pool.

Paths that put a row INTO the bag with **no** check: unequip (`:2721`), equip displacing the old piece
(`return_to_bag`, `:2680`), a piece breaking (`:10966`), the broken-piece fix at load (`:910`), and sale
proceeds (`grant_gold`, `:10824`, currency).

Paths that do not exist: trade, bag split/merge, quest reward, creature loot. `spawn_ground_item` has two
callers only - a player drop (`:3287`) and a spell conjuring onto a tile (`:7527`).

### 2.2 Max stack size

It exists, end to end. Nothing needs adding as a column.

- Schema: `hb_world.items.max_stack`, `bigint NOT NULL DEFAULT 1` (`src/schema/models/world_model.cpp:154`).
  Items live in `hb_world`, not `hb_gamedata`. There is **no CHECK** on it.
- Server: `item_definition::max_stack` (`item_service.h:27`, loaded `item_service.cpp:41`): 1 = no stacking,
  N = stack to N, -1 = unlimited (merges to `unlimited_stack_cap` 1,000,000,000, `world_runtime.h:307`).
- Client cache: `item_cache_row::max_stack`, an `int16` (`protocol.h:1182`, written `protocol.cpp:1816`).
  The client does not read it anywhere (`grep max_stack src/client` is empty).
- `hb_player.player_items`: `quantity bigint NOT NULL DEFAULT 1`, `pos_x/pos_y/pos_z bigint`, `location bigint`.

Authored values (16 items):

| id | item | max_stack | observed bag quantity per row (hb_player) |
| --- | --- | --- | --- |
| 3 | small_health_potion | 50 | 13 rows, 4-5 |
| 10 | slime_jelly | 100 | 13 rows, 9-10 |
| 11 | mushrooms | 100 | none owned |
| 12 | gold | -1 | 13 rows, 9,880-10,000 |
| 13 | meat | 100 | 13 rows, 5 |
| 14 | bread | 100 | none owned |
| 1,2,4-9,15,16 | dagger, wooden_shield, shoes, longboots, shirt, trousers, knee_trousers, skirt, cape, wizard_hat | 1 | 1 each |

`hb_player.player_items` holds 105 rows for 13 of 19 characters. The fullest character has 6 bag rows and 3
worn. No stored stack is over its max. `hb_gamedata.ground_items` is empty.

**Enforcement gaps** (ticket item 3):

- **G1 - a grant mints an over-max stack.** `grant_item` tops up existing stacks to the cap, then mints the
  whole leftover as ONE row (`world_runtime.cpp:10883`: `mint_quantity = def.max_stack != 1 ? remaining : 1`).
  An empty bag buying 99 small_health_potion (max 50) gets one row of 99. Reachable today.
- **G2 - a pickup mints an over-max stack.** Same shape at `:3420-3447`: the leftover of any ground quantity
  becomes one row.
- **G3 - no CHECK on `max_stack`.** 0 or -5 is accepted; 0 behaves as "never tops up, any quantity in one row".
  Above 32,767 the client cache's `int16` truncates.
- **G4 - the client ignores `max_stack`**, so it cannot show "20 / 50" or predict a refusal.
- Ground stacks are unbounded by design and stay so; the bag is where the cap applies.

### 2.3 Where 256 lives

| Where | File:line | What |
| --- | --- | --- |
| The constant | `protocol.h:206` | `max_inventory_items = 256`, "worn items count" |
| Serialize | `protocol.cpp:2629` | `min(items.size(), 256)` - **entries past 256 are dropped silently** |
| Deserialize | `protocol.cpp:2642` | u16 count clamped to 256 |
| Count field | `protocol.cpp:2630` | already a u16 |
| Entry | `protocol.cpp:275-286` | 26 bytes: guid 8, item_id 4, quantity 4, location 1, pos_x 2, pos_y 2, pos_z 1, durability 2 + 2 |
| Layer | `world_runtime.h:241`, `inventory_dialog.h:80` | `pos_z` is a u8: 255 layers, both sides clamp to it |
| Frame | `connection.h:21` | `max_payload_size = 48 * 1024 = 49,152`; the frame length is a u16 (65,535) |

The snapshot is the ONLY inventory packet: `send_inventory_snapshot` (`world_runtime.cpp:2472`) copies the whole
`session.inventory` (bag + worn + storage rows) and is called at entry and on every change - 14 call sites,
including **every hit that wears a piece** (`wear_item`, `:10978`).

Byte arithmetic today: payload = 2 (id) + 2 (count) + 26 x N. At 256: 6,660 bytes. One frame fits
floor((49,152 - 4) / 26) = 1,890 entries.

Is 256 reachable today? Yes, with the dev override: the cap counts quantity, so 1000 non-stackable items are
1000 rows. The server holds and saves all of them; the client receives the first 256 and cannot see, drop,
sell or equip the rest. Nothing logs it.

Not capped anywhere else: `session.inventory` is a `std::vector`; the entry read (`:874`) loads every row; the
client's `m_owned_items` / `m_equipped_items` are vectors (`in_game_screen.cpp:9125`); persistence is one row
per item with per-row updates, no whole-bag blob.

Client UI (read-only look; the client agent must confirm and measure):

- The bag is a **free-floating chest panel**, not a grid: items sit at server-stored pixel positions with a
  draw layer (`inventory_dialog.h:18`). No paging, no scroll (`page_content_height` returns 0, `:50`).
- New items are placed by the SERVER in a 5-column fan around (157,125), 16 px apart, one row down per 5 bag
  rows (`next_bag_slot`, `world_runtime.cpp:2902`). The y is never wrapped: bag row index 50 lands at y = 253,
  index 1000 at y = 3,293 - off the chest. Stored positions today span x 125-207, y 93-162.
- `set_items` copies every `panel_item` (three `std::string` each) into the dialog every frame
  (`inventory_dialog.h:89`), `render_contents` sorts by layer every frame, and `item_at` sorts on every mouse
  move. Fine at 9 items; unmeasured at 1,000.

## 3. The rule

**A slot** is one bag row holding at most the item's `max_stack`. For a row over its max (legacy data from G1
/ G2) the row counts `ceil(quantity / max_stack)` slots, so no data rewrite is needed and the count is honest.
An unlimited item (`-1`) is always one slot per row. Currency rows count zero, as today.

**Slots a grant needs** = after topping up existing partial stacks of that item, `ceil(leftover / max_stack)`
(leftover itself for a non-stackable). One shared function, `bag_slots_needed(session, def, quantity)`, replaces
the five `bag_item_load(...) + quantity > max` expressions; `bag_item_load` is retired.

**Minting obeys the cap**: `grant_item` and the pickup mint split the leftover into rows of at most `max_stack`
(closes G1, G2, and buy-back restores through `grant_item`).

**Worn -> bag is never refused** (unequip, displacement, a piece breaking): gear is never trapped on the body.
The bag may sit over the limit by at most the 11 pieces one body wears; intake is refused until it is back
under. (Alternative in question Q3.)

## 4. Config

- Key: keep `ground_items.inventory_item_max` (the dev override keeps working) with a new description: "The
  most SLOTS a bag holds. A stack is one slot up to the item's max stack; gold is exempt." Renaming it to
  `inventory.slot_max` is cleaner and costs one edit to the two json files - PM's call (Q7).
- Range: 1 .. 1,500 (today 1 .. 1,000,000). The upper bound is what one frame carries (section 5).
- Reload class: **`live`**. The client holds a copy of the limit once it is on the wire, which by the table's
  own convention would make it `deferred`; it stays `live` because `apply_config` re-sends the snapshot header
  to every entered session when the value changes, so the copy is refreshed.
- Default stays 50. Under the slot rule 50 means 50 stacks, far more goods than 50 units - the default is a
  gameplay number for the user (Q4).

### Lowering it

Nobody is locked out by a lower bag limit (a stat cap refuses the character at login; a bag limit only refuses
intake). Two buildable rules:

- **A - mirror the stat cap (as briefed).** `held_maxima` gains `bag_slots`; `held_floor_of`
  (`world_config.cpp:526`) returns it for the key; a reload below it logs `REFUSED: a character holds N` and
  keeps the old value. Unlike a stat it must be the CURRENT maximum, not a high-water mark (bags empty), so it
  needs a `character_id -> slots` map seeded at boot from every bag row (`seed_held_maxima`,
  `world_runtime.cpp:222`, today reads `characters` only) and updated at each change and logout. Boot reads
  `player_items` (guid, character_id, item_id, quantity, location) whole: 105 rows today, linear in players.
- **B - accept and warn.** The reload is applied; the log names how many ONLINE characters are now over and
  the highest count. Over-limit characters keep everything and cannot take more until under. No boot scan.

At BOOT either way the configured value is taken as is - the same as today.

### Existing characters

- Nobody is affected by the switch: the fullest stored bag is 6 slots; no stack is over its max.
- The dev override 1000 becomes 1,000 slots - legal under the proposed 1,500 bound, and the first time the dev
  server can actually show what it holds.
- A legacy over-max row (creatable today through G1 / G2) is left alone: it counts `ceil(q / max)` slots, takes
  no top-ups, and shrinks by use, sale or drop. No migration, no login rewrite.

## 5. Packet contract (server <-> client) - PROPOSED, not agreed

Agree before either side is written; both land in one change set.

**`inventory_update`** (server -> client):

| Field | Today | Proposed |
| --- | --- | --- |
| message id | u16 | u16 |
| `slot_limit` | - | u16, the running config value |
| `slots_used` | - | u16, the server's count by the rule in section 3 |
| count | u16, clamp 256 | u16, clamp `max_inventory_items` = **1,600** |
| entry `pos_z` | u8 | **u16** (255 layers cannot order more than 255 items) |
| entry size | 26 | 27 |

Payload = 8 + 27 x N. At 1,600: 43,208 bytes, under the 49,152 frame cap (one frame fits
floor((49,152 - 8) / 27) = 1,820). Worst case rows with the limit at 1,500: 1,500 slots + 11 unequip overflow
+ 1 gold + 11 worn = 1,523. A `static_assert` ties `max_inventory_items` to `max_payload_size`. **No chunking
is needed at this bound.** A send that would exceed the constant logs an error naming the character and the
dropped count - never a silent clamp.

**`inventory_move_request`** (client -> server): `pos_z` u8 -> u16, payload 15 -> 16 bytes. Both sides raise
`inventory_pos_z_max` / `item_pos_z_max` from 255 to 65,535. `player_items.pos_z` is already a bigint.

**New-item placement**: the server wraps the fan (index modulo a fan the chest can hold) so a minted item
always lands on the panel. The client agent supplies the chest's usable rectangle; the constants stay in
`world_runtime.h:237-240`.

**Client duties**: show `slots_used / slot_limit` on the bag; read `max_stack` from the items cache for the
tooltip ("Quantity: 20 / 50"); measure the per-frame copy and the two sorts at 1,000 and 1,500 items in Debug
and Release (`performance_measurement.md`) and fix what the numbers show; propose how a bag that no longer fits
the chest is shown (Q5).

**If the user wants more than 1,500 slots** - chunk it: add `u8 part` (bit 0 = first, clears the client's
staging list; bit 1 = last, swaps it in), chunks of 1,024 entries = 9 + 27,648 = 27,657 bytes each. Not
recommended now: more protocol for a bag no chest can show.

**Later, separate change - deltas.** A 1,000-row bag is a 27,008-byte snapshot on every change, including each
wearing hit. `inventory_item_changed` (2 + 27 = 29 bytes) and `inventory_item_removed` (2 + 8 = 10 bytes) would
replace the snapshot everywhere but entry. Phase 4 below; not needed to meet the ruling.

## 6. Schema contract (server <-> sql) - PROPOSED, not agreed

No new column. The server asks the sql agent for:

- A CHECK on `hb_world.items.max_stack`: `max_stack = -1 OR max_stack BETWEEN 1 AND 32767` (closes G3; the
  upper bound is the client cache's `int16`). All 16 rows pass today.
- Confirmation of the authored values in 2.2, or the user's changes to them (Q6).
- Only for rule A in section 4: whether a per-character grouped count of bag rows is expressible through the
  access layer. If not it becomes a Schemata requirement and the server plans around it with the whole-table
  read described there.

The server requires no migration for phases 1-3 beyond that CHECK.

## 7. Behaviour at the limit

| Path | Today | Recommended |
| --- | --- | --- |
| Pickup | all-or-nothing by quantity | **partial**: fill existing stacks (no slot cost), fill free slots, leave the rest on the ground with its quantity reduced, `inventory_full` if anything stayed. Needs a `ground_row_update` op (only insert / remove exist, `persistence_player.h:66-67`) and a ground quantity refresh to observers |
| Self-grant spell, at release | refuse the cast before the cost | same, measured in slots |
| Spell grant at impact | skip the whole grant, notice | same, measured in slots (spilling on the floor would change what the spell means - the existing decision at `:8363`) |
| Shop buy | refuse before the charge | same, measured in slots; never a partial purchase |
| Buy-back | refuse before the charge | same, measured in slots |
| Unequip / displaced / broken piece | always succeeds, unchecked | always succeeds, may overflow by up to 11 (Q3) |
| Sale proceeds (gold) | exempt | exempt |
| Nothing is ever dropped to the ground by a full bag | | unchanged |

## 8. Open questions for the user

- **Q1. Should gold take a bag slot?** Today gold never counts. *Recommend: keep gold free* - otherwise a full
  bag could not be paid for a sale.
- **Q2. Picking up a stack that only partly fits: take what fits, or refuse it all?** Today it is refused
  whole. *Recommend: take what fits and leave the rest on the ground*, with the "bag is full" message.
- **Q3. Taking gear off with a full bag: always allowed, or refused?** *Recommend: always allowed* - the bag
  can run a few items over (at most the 11 pieces you can wear) and simply takes nothing new until it is back
  under. The 1999 game instead counted worn gear in the bag's 50.
- **Q4. What should the default limit be now that it counts stacks?** It is 50 today, counted per unit.
  *Recommend: keep 50* (50 stacks) and tune from play.
- **Q5. How high may the limit go, and how should a very full bag look?** The bag window is a chest the items
  lie loose on, with no pages or scrolling. *Recommend: allow up to 1,500 in the config, leave the chest as it
  is for now (a big bag is a pile), and treat bag pages as their own piece of work* if a large limit becomes a
  real setting rather than a dev convenience.
- **Q6. Are the stack sizes right?** Potion 50; slime jelly, mushrooms, meat, bread 100; gold unlimited;
  weapons and clothing do not stack. *Recommend: keep them.*
- **Q7. Lowering the limit while the server runs, below what someone carries: refuse the change (like the stat
  caps), or accept it?** Nobody is locked out either way. *Recommend: accept it and log who is over* - they
  keep everything and cannot pick up more until under. Refusing, like the stat caps, is buildable (rule A) at
  the cost of reading every stored bag at boot.
- (PM, not user) Keep the key name `ground_items.inventory_item_max` or rename to `inventory.slot_max`?
  *Recommend: keep.*

## 9. Phases, by owner

1. **sql** - the `max_stack` CHECK (section 6). Independent; can land first.
2. **server + client, one change set (the packet contract)** - section 5: header fields, `pos_z` u16, bound
   1,600, the `static_assert`, no silent clamp. Server: `protocol.h/.cpp`, `world_runtime.h:241`. Client:
   deserialize, layer ceiling, the slots read-out. Ships with the OLD quantity rule still in force so the wire
   change is verifiable alone.
3. **server** - the rule (sections 3, 4, 7): `bag_slots_needed`, the five sites, the split mint (G1, G2), the
   fan wrap, the key's new description and range, `apply_config` refresh, the lowering rule the user picks,
   partial pickup if Q2 says so. Self-tests: the slot count (stack, over-max legacy row, unlimited, currency),
   each site at limit - 1 / limit / limit + 1, the split mint, the reload plan line. Fixture comments that
   state the quantity rule go stale and need the sql agent's edit:
   `stage/server/db/dev/player_test_kit_fixture.sql:66`, `player_multi_client_sync_gear_fixture.sql:97,293`.
4. **client** - `max_stack` in the tooltip, the measured large-bag costs, the full-bag presentation from Q5.
5. **server + client, later** - delta packets (section 5), its own contract.

`test` verifies after 2 and after 3: a bag of more than 256 rows shown whole; each grant path at the limit;
a reload up and down.

## 10. Stale references found while scoping

- HB-0282's body cites `bag_item_load` at `world_runtime.cpp:2818`; it is at `:2880`.
- `worldserver_config_audit.md:152` cites the five sites at `:3298,6033,8011,10063,10199`; they are at
  `:3376,6369,8367,10454,10590`.
- `decisions/item-systems.md:76` and `world_config.h:32` describe the quantity rule and go stale with phase 3.
- The brief placed item columns in `hb_gamedata`; `items` is in `hb_world`.
