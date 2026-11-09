# HB-0898 design draft: item uiid split from the player_items row id

Tags: **[V]** verified by reading code/docs or arithmetic this session, **[L]** located (seen, not traced end to end),
**[G]** guess / to be measured. Rulings are from `.claude/tickets/HB-0898.json` (body + 4 comments).

## 0. Today, in one paragraph

`player_items.guid` is the bag row key (`rowid()`, server-numbered from `row_id_sequence m_item_guids`, never by MySQL) [V
`player_model.cpp:375`, `world_runtime.h:7370`, `world_runtime_inventory.cpp:1322`]. A whole item's identity
`item_provenance.item_uid` (PK, no AUTO_INCREMENT) equals the bag row's guid, because a hand-off back into a bag mints the
new bag row WITH the carried uid as its guid (`new_guid = keeps_uid ? *identity.uid : guids.take()`) [V]. One sequence
numbers bag rows, ground uids and provenance (seeded MAX over player_items.guid, item_provenance.item_uid,
item_quarantine.item_uid) [V `world_runtime_persistence.cpp:212-224`]. Holders of the uid: `ground_items.item_uid`,
`buyback_history.item_uid` (both FK -> item_provenance.item_uid, NO ACTION, nullable = stack) [V `gamedata_model.cpp`],
`item_quarantine.item_uid` (FK, NOT NULL) and `flag_events.item_uid` (no key) [V `player_model.cpp:466-640`]. Mail
attachments are `player_items` rows at location 3 [V], so they need nothing beyond player_items. The stack ledger
(`stack_balances`, `stack_corrections`) keys on holders (character/account/letter/ground pile/buyback row) and item_id,
never on the item guid [V] - its tables are untouched; only its S6 boot code path changes (sect. 4.5).

## 1. Schema contract (sql <-> server)

### 1.1 The central decision: provenance `id` keeps today's item_uid values

`item_provenance.item_uid` is renamed to `id` (`renamed_from("item_uid")`) and stays the PK; a NEW column `uiid` is added
and backfilled with the same value. Every holder column `item_uid` is renamed to `item_provenance_id` with
`renamed_from`, values unchanged, so every existing link already points at the right `item_provenance.id` the moment the
rename lands. No link is rewritten, no row is re-keyed. [V the mechanism exists; G that it applies in one ensure, 1.4]

Rejected alternative: number `item_provenance.id` fresh 1..N and rewrite every holder. Same end state, but it rewrites
every link in four tables across two schemas - the data-loss risk this ticket must avoid.

Consequence to accept: for legacy rows `item_provenance.id == uiid` numerically. Harmless if code keeps them apart by
type (2.4, a strong `item_uiid` type). Self-tests seed the two sequences far apart so a mix-up fails a test.

### 1.2 Per-table changes

| Table (schema, owner) | Change |
|---|---|
| `player_items` (hb_player, login) | `guid` -> `id`: `t.integer("id").key().rowid().renamed_from("guid")`. NEW `item_provenance_id` BIGINT NULL; FK -> `item_provenance(id)` NO ACTION; index `idx_player_items_item_provenance_id` (FK columns must lead an index, `model_rules.foreign_keys_indexed`). NEW `table_check("ck_player_items_affixed_has_provenance", "affix_id IS NULL OR item_provenance_id IS NOT NULL")`. Index `idx_player_items_account_stored` becomes `{account_id, location, stored_at, id}`. NOT UNIQUE: a nullable unique column is refused by `model_rules.unique_columns_not_null` [V `models.h:105`]; two rows naming one provenance row is a dupe the verdict quarantines, as today. |
| `item_provenance` (hb_player) | `item_uid` -> `id`: `t.integer("id").key().renamed_from("item_uid")` (server-minted, no AUTO_INCREMENT, like `item_quarantine.id`). NEW `uiid` INT UNSIGNED NOT NULL UNIQUE (`UX_item_provenance_uiid`), `CHECK (uiid >= 1)`. `holder_kind` widens to `BETWEEN 1 AND 6` (6 = folded into a stack, 4.5) with `retire_check("holder_kind BETWEEN 1 AND 5")`. Comment block rewritten (no "equal to player_items.guid"). |
| `item_quarantine` (hb_player) | `item_uid` -> `item_provenance_id` (`renamed_from`), FK -> `item_provenance(id)`; index renamed `idx_item_quarantine_item_provenance_id`. `source_row_id` comment: "player_items.id". |
| `flag_events` (hb_player) | `item_uid` -> `uiid` (`renamed_from`), INT UNSIGNED NULL, no key: a flag is a record that must outlive a removed provenance row, so it stores the identity VALUE, not a link. |
| `chat_command_log_items` (hb_player) | `player_item_id` stays (already a row link). Comment "player_items.guid" -> "player_items.id". (Open Q5: add a `uiid` copy.) |
| `ground_items` (hb_gamedata, world) | `item_uid` -> `item_provenance_id` (`renamed_from`), FK `references_in(..., "player", "item_provenance", "id")`, index renamed. |
| `buyback_history` (hb_gamedata) | same as ground_items. |
| `spawned_creatures.guid` (hb_gamedata) | NOT an item; out of scope (Open Q1). |

`models.h` gains `table_builder::unsigned32(name)` -> `schemata::ColumnType::uint32` (INT UNSIGNED; Schemata adds the
range CHECK on SQLite) [V type in Schemata `03-types.js`; L the helper copies `small_unsigned`]. The header comment
"every integer is a signed BIGINT (small_unsigned is the one exception)" is updated.

### 1.3 What Schemata does on a rename [V]

`ColumnBuilder::renamed_from(old)`: where the live table has `old` and not the new name, `ensure_schema()` runs
`ALTER TABLE ... RENAME COLUMN`, keeps every row, and classifies it additive; other changes to the column (type, CHECK)
are applied after it (`entityframeworkcpp/include/schemata/model/entity.h:218-231`). One step only; safe to leave in the
model. Without `renamed_from` a rename IS a drop + add and loses the column's data (docs `05-schema.js`: "a rename is
indistinguishable from a drop plus an add"). Precedent: `dodge` / `dodge_min` / `dodge_max` [V]. The R51 defect
(renaming a column in an FK AND a CHECK fails 1846 on MySQL; why `affixes.effect_id` was dropped+added) is SCH-0061,
status done, and the vendored Schemata is rc.28 [V `external/schemata/refresh.md`]. Our renamed columns:
`player_items.guid` (PK, no FK, no CHECK), `item_provenance.item_uid` (PK, inbound FKs from 2 gamedata tables plus
quarantine), the holder columns (FK, no CHECK). None carries a CHECK, so R51 is off the path, but a cross-schema
inbound-FK rename has no precedent here [G: measure].

### 1.4 Boot order and migration order

hb_player is owned by the login server, hb_gamedata by the world server [V `database_versioning.md`]. The login server
must boot first so `item_provenance.id` exists before the world's gamedata pass renames its FK columns.

Player schema (login boot, once, DEV opt-in `--allow-destructive-schema`, after
`db_snapshot.py save --label hb0898-before`):
1. Schema pass: the renames (additive), `item_provenance.uiid` added, `player_items.item_provenance_id` added. The new
   column's FK and the affix CHECK are held back for the backfill (SCH-0044: a new column's key/CHECK waits for
   `after_columns`) [V `schemata/schema/manage.h:119-135`]. Narrowing `flag_events.uiid` BIGINT -> INT UNSIGNED is
   destructive, hence the opt-in.
2. `stage/server/db/player/data/0011_item_uiid_split.sql`, `-- release: 0.4.5-alpha`, `-- phase: after_columns`:
   - `UPDATE item_provenance SET uiid = id WHERE uiid = 0;` (legacy uiids carry over, 2.2)
   - `UPDATE player_items pi JOIN item_provenance p ON p.id = pi.id AND p.holder_kind = 1 AND p.item_id = pi.item_id
     SET pi.item_provenance_id = p.id WHERE pi.item_provenance_id IS NULL;` Valid because today a whole bag row's guid
     IS its uid [V `mint_item_rows`] and the one shared sequence never gave a stack row a live provenance id [L].
   - Re-running converges (both are guarded).
3. The held-back FK + CHECK are applied by the second ensure (`migrate_and_ensure`).
4. To measure on a throwaway `hb_verify_*` copy FIRST [G]: whether the UNIQUE index on `uiid` is created in step 1, before
   the backfill - every row would read 0 and the index would fail on duplicates. If so, fallback: this commit declares
   `uiid` NULL with a plain index; a second model commit (same release, next boot) makes it NOT NULL UNIQUE. Or file a
   Schemata requirement "hold back a UNIQUE on a new column for after_columns".

Gamedata schema (world boot): renames only, no data migration. `db_migrate_verify.py` X27/X28 become
`item_provenance_id -> item_provenance.id` [V lines 134-135].

Census before and after (sql agent, on the DEV copy; numbers go into the review): whole rows with no provenance,
provenance holder 1 with no bag row, stack rows that would link, counts of ground/buyback/quarantine links,
MAX(item_uid) (must be < 2^32; ~6.9 M on DEV per HB-0892's comment [L]).

## 2. The uiid

### 2.1 Minting
- Only the world server mints; the login server never does (it only settles on character delete) [V `loginserver/accounts.cpp:810`].
- Three sequences replace `m_item_guids`: `m_item_row_ids` (player_items.id, MAX+1), `m_provenance_ids`
  (item_provenance.id, MAX+1) and `m_uiids` (2.3).
- One helper, e.g. `mint_whole_identity(unit, def, creation, holder) -> whole_identity{provenance_id, uiid}`, enqueues the
  provenance insert; every whole path calls it. Stack paths take only a row id. Each `m_item_guids.take()` site gets
  classified [V list: inventory 1324, ground_items 397/692, ledger_open 227, mail 688/1554, provenance
  332/362/462/585/625, shops 1174, warehouse 918/1040].
- A hand-off back into a bag no longer reuses the id as the row key: it takes a fresh row `id` and copies
  `item_provenance_id`. The compare-and-swap `provenance_handoff` keys on provenance `id`.

### 2.2 Existing values carry over: yes
Legacy `item_uid` (= guid, ~6 M) becomes `uiid` unchanged. It is already in logs, flags, quarantine rows and GM output;
renumbering would break that trail. All fit 32 bits [L; the census confirms].

### 2.3 Sequence source and exhaustion
- Recommended: MAX+1 over `item_provenance.uiid` and `flag_events.uiid` (today's pattern), PLUS (Open Q3) a persistent
  high-water mark so a removed top uiid is never re-issued after a restart: `provenance_row_remove` deletes the rows of
  destroyed non-equipment, so MAX can fall [V]. Option: a one-row `item_uiid_watermark`, reserved in blocks of 4096 at
  boot and when a block runs out (gaps allowed, no reuse, no write per mint).
- Range 1..4,294,967,295; 0 = "no identity" (a stack) on the wire and in memory.
- Near the end: boot logs WARN under 1% (~43 M) left and ERROR under 0.1%. Past the end `take()` returns nullopt; the
  mint is refused (mint_item_rows already returns "what does not fit is not granted" [V]), logged ERROR rate-limited, and
  the player gets the existing could-not notice. Never wraps, never reuses. Only whole items consume uiids (stacks never
  do); at 10 M whole items a year it lasts centuries [G].

### 2.4 Types
`enum class item_uiid : std::uint32_t {}` in `shared/game/item.h`; row ids stay `std::int64_t` (server) /
`std::uint64_t` (wire). That makes id/uiid confusion a compile error - the real guard behind 1.1's numeric equality.

## 3. Wire contract (client <-> server)

- The client keeps naming rows by the **row id**: a stack has no uiid, so the uiid can never be the client's handle. This
  departs from the ticket body ("the wire item reference changes from the row guid to the uid"), which ruling 4 (stacks
  stay NULL) overtook. Open Q2 confirms.
- Every field that names a player_items row is renamed, bytes unchanged (u64): `inventory_item.guid` -> `id`; request
  fields `guid` -> `row_id`; `tool_guid` / `target_guid` / `rod_guid` / `bowl_guid` -> `tool_row_id` etc.; durability
  entries `guid` -> `row_id`. (`item_id` is taken: it is the definition id.)
- The uiid rides rows the client already gets; no new message, so the no-floods rule holds by construction:
  - `inventory_item` APPENDS `std::uint32_t uiid = 0` (0 = stack). That covers bag, worn, mail and warehouse rows, which
    all use `inventory_item` [V]. Row 37 -> 41 bytes.
  - `shop_sold_row` APPENDS `std::uint32_t uiid` (buy-back rows are tipped) [V protocol.h:1470].
  - Not on ground messages (ground labels draw no item tooltip) [L].
  - Sent in every build, drawn only in Debug: compiling the field out would split the wire between builds.
- Frame bounds after +4 bytes [V arithmetic]: `max_inventory_items` 1328 -> 1198 (still far above inventory_max).
  **`warehouse_open` overflows**: 6 + 2 x (5 + 33 x 10 + 600 x 41) = 49,876 > 49,152 (`max_payload_size`), so its
  static_assert fails. `warehouse_rows_max` must drop to <= 591; content today is 200 rows a tab (0215: 50 + 6 x 25) [V].
  Proposed 590.
- `protocol_version` stays 1 (a framing byte; client and server ship together) [L connection.h:21].

## 4. Enforcing the stack rule

Rule: `item_provenance_id IS NULL` <=> stack (world `max_stack > 1` AND no affix). `is_whole(def, affixed)` is the one
predicate [V world_runtime_provenance.cpp:24-36].

1. **Database**: `ck_player_items_affixed_has_provenance` (1.2) plus the FK. Only the affix half can be checked
   (max_stack lives in hb_world).
2. **Server writes**: `item_row_insert` / `item_row_update` take the link as a typed argument, never a free `fields`
   entry, through one guard `check_link_rule(def, affixed, item_provenance_id)`. A violation refuses the unit, logs ERROR
   with row id, item_id and uiid, and writes no fix-up. Updates that cannot change the rule (durability, position) carry
   no link argument [G shape].
3. **Boot sweep** (world, after S6, before serving): two targeted reads with the catalog's whole/stack id lists, so only
   violators come back: (a) `item_provenance_id IS NULL AND (affix_id IS NOT NULL OR item_id IN (<whole types>))`,
   (b) `item_provenance_id IS NOT NULL AND affix_id IS NULL AND item_id IN (<stack types>)`. Each violator is quarantined
   and flagged as the HB-0892 entry checks do, logged ERROR, and the world serves. A failed READ refuses the boot, as
   every integrity read does. Recommendation: quarantine, not refuse (Open Q4).
4. **Self-tests** (memory_row_store): stack + NULL accepted; whole + NULL refused; stack + link refused; affixed stack
   (max_stack > 1 with an affix) needs the link; a planted violation of each kind caught and quarantined by the sweep.
5. **Content changes max_stack** (S6, `world_runtime_ledger_open.cpp`, the HB-0892 boot split) [V]:
   - stack -> whole: `record_turned_whole_rows` already mints provenance and splits stacks one row a unit; it now also
     sets each row's `item_provenance_id`, in the same unit.
   - whole -> stack (the type joins the ledger, `m_ledger_joined`): NEW - in the same S6 unit, unlink every unaffixed row
     of the type (player_items, ground, buyback: `item_provenance_id = NULL`) and set provenance `holder_kind = 6`
     (folded into a stack): the uiid is retired, never re-issued, its trail kept. Affixed rows stay whole and linked.
   - The sweep then never sees a content edit as a violation; anything it finds is a fault. If the S6 unit is refused
     (`arm_boot_fallback`), the sweep skips the fallback's types (logged) rather than quarantine legitimate rows.

## 5. Rename scope

Measured (lines, whole word, `src/`): 1,591 lines with `guid|item_uid` in 121 files [V]: schema 21, server 1,150 (468 of
them in self-tests), loginserver 3, shared 60, client 356, tools 3. Compound names come on top: `m_item_guids` 68,
`item_guid` 43, `row_guid` 30, `m_drag_guid` 35, `worn_item_guids` 18, `*_uid(s)` ~220 lines in server [V tally].

| Kind | Where | Becomes | Size |
|---|---|---|---|
| Row id | server persistence, inventory, warehouse, mail, shops, sessions; protocol fields; nearly all client (dialogs, drag_broker, panel_item, in_game_screen_*) | `id` on the row struct, `row_id` / `<x>_row_id` elsewhere | ~1,250 lines [G from counts] |
| Identity | provenance.cpp, ground_items, ledger_open, persistence_provenance, `item_identity`, `m_frozen_item_uids`, `m_ground_item_uids`, logs, GM output | `uiid` / `*_uiid`; DB links `item_provenance_id` | ~250 lines [G] |
| Entity ids (NOT items) | `npc_guid` 264, `creature_guid*` ~230, `keeper/pet/victim/caster/...` ~300 occurrences, `spawned_creatures.guid`; ~100 whole-word `guid` lines (73 server, 31 client) | unchanged here (Open Q1) | [V tally, L split] |
| Real GUIDs | `shared/net/machine_profile.cpp` OS install ids | stay `guid` - correct under the ruling | [V] |

Method: NOT a blanket script. A bare `guid` is an item row id, an item identity, a creature id or a real GUID depending
on the file. Hybrid:
1. By hand first, the semantic changes: mint split, hand-off no longer reusing the id, the verdict and presence reads by
   `item_provenance_id`, login `settle_deleted_items`, S6, the sweep, the write guards.
2. Then rename the struct members (`inventory_item::guid`, `panel_item::guid`, `tooltip_key::guid`, request fields) and
   let the compiler list every use.
3. A reviewed Python script for the residue, driven by an explicit `(file glob, identifier) -> new name` table with a
   dry-run diff. It refuses any file on the entity list and never touches a bare `guid` outside the allowlisted files.
4. Gate: `grep -rnw "guid\|item_uid" src/` leaves only entity ids (pending Q1) and machine_profile.

## 6. Work split and order

0. **Contract sign-off** (this doc): sql + server agree sect. 1; server + client agree sect. 3.
1. **sql agent**: model edits (1.2), `unsigned32`, migration 0011, `db_migrate_verify.py` X27/X28, the measurement on a
   `hb_verify_*` copy (1.4 item 4), census, snapshot. Done when: `db_migrate_verify` PASS on a fresh build AND on an
   upgrade of a DEV copy; census link counts equal before and after; the model self-test (model_rules) PASS.
2. **server agent** (world + login, owns `protocol.h/.cpp`): sequences, `mint_whole_identity`, hand-off, verdict reads,
   write guard, boot sweep, S6 unlink, login `settle_deleted_items` (delete the character's player_items rows BEFORE
   removing provenance - the new FK refuses today's order [V accounts.cpp:810-925]), wire fields and
   `warehouse_rows_max`, the rename. Done when: world self-test all PASS including the new ones; `world_boot_verify`
   PASS; `handoff_verify` PASS; DEV boot with 0 ERROR.
3. **client agent**: rename, `panel_item::uiid`, `tooltip_key` gains uiid (the layout cache must re-key), a Debug-only
   last row in `build_rows` (`#ifdef _DEBUG`, the project's guard [V connection.cpp:358, log.cpp:165]) in a `ui_colors`
   grey (`secondary_ink` [V ui_colors.h:187], the reviewer picks), sized by the tooltip scope like every row; label key
   e.g. `item.tooltip.uiid` = "UID: {}" in `lang.json` (inside `stage/client/data/general.hba` [V check_lang_keys.py]).
   Done when: Debug and Release build clean; `check_lang_keys.py` PASS; screenshots of a whole item's tooltip with the
   grey line and a stack's without, at two UI scales; Release shows no line.

Self-tests to add (server): the 5 rule cases (4.4); the sweep catching each planted kind; S6 stack -> whole links and
whole -> stack unlinks with holder 6; a hand-off mints a new row id and keeps the provenance id and uiid; uiid exhaustion
refused past 2^32 - 1; sequences seeded apart; login delete order; wire round-trip of `inventory_item` and
`shop_sold_row` with uiid (and the size static_asserts).
Live tests (agent bridge, DEV): pick up / drop / sell / buy back / mail / warehouse a whole item - the tooltip uiid stays
constant while the row id changes across ground and buy-back; a stack shows no line; re-run the HB-0892 dupe sim test 6
(a forged row with no link is quarantined); delete a character holding whole items.

## 7. Risks

- **Data loss on migration**: avoided by renames over drop+add (1.3) and links keeping their values (1.1). Residual: one
  DEV opt-in boot; its `__pd_` copy is taken AFTER the before_schema migrations, so snapshot first [V
  database_versioning.md]. A forgotten `renamed_from` is silent data loss: the sql review checks every renamed column.
- **UNIQUE on a new column before the backfill** (1.4 item 4) [G].
- **Cross-schema FK under a renamed PK** (gamedata keys into hb_player) untested here [G]; the login server boots first.
- **Ledger / provenance**: the sequence split; the HB-0889 floors (`ledger_seed_floor`) cover buyback and letter ids,
  not items, and are unchanged [V]. `read_item_presence`'s "buy-back uids also held as a player_items guid" becomes a
  match on `item_provenance_id` [V persistence_provenance.h]. FK order inside units: a unit that removes a provenance row
  must remove or unlink its player_items row first (immediate FK checks) [L].
- **HB-0892 boot split**: the S6 unit gains the unlink; its fallback must stay consistent with the sweep (4.5).
- **Warehouse `stored_at` index** includes `guid`: MySQL carries a renamed column into the index; the model must name
  `id` in the same commit or the differ drops and recreates the index [L]. Order unchanged (same values).
- **Warehouse frame** overflow (3): a compile-time failure, so it cannot ship silently [V].
- **Scripts** keyed per item instance by guid (`scripts/script_host`) see a new row id after a ground round-trip [L]
  (Open Q7).

## PM decisions (2026-11-08; the user said "Start when you are ready. Don't wait on me" - each is overrulable)

1. Creature/NPC ids stay as they are in this ticket; a separate ticket covers them.
2. Yes: the client names rows by row id; the uiid is identity and display only.
3. Add the block-reserved high-water mark; a uiid is never re-issued.
4. Boot sweep quarantines and serves; a failed read still refuses the boot.
5. Yes: `chat_command_log_items` gains a `uiid` copy (NULL for stacks), so the audit trail survives hand-offs.
6. A stack's tooltip shows no uiid line.
7. Script state of a whole item keys on its uiid (it survived ground round-trips under the old shared guid); a stack keys on its row id.
8. The row handle is `row_id` (`<x>_row_id`), the struct member `id`.

## As built (review round 1, 2026-11-08)

- `item_provenance.id` is minted equal to its `uiid` (one sequence; legacy rows were already equal). The strong type
  covers both; `read_item_presence` logs a mismatch. The "sequences seeded apart" test is moot in production.
- `item_provenance.uiid` has a plain index, not UNIQUE, until Schemata R53 ships.
- The boot sweep reads per-type counts, then rows for breaching types only.
- A stack's script key is its row id with bit 63 set; whole items keep their key (legacy uiid = old row id).
- The login delete order has no unit test; the live test "delete a character holding whole items" covers it.

## Open questions as drafted

1. Creature/NPC ids (`npc_guid`, `creature_guid`, `spawned_creatures.guid`; ~800 occurrences) also break "guid = a real
   GUID". A separate ticket (recommended), or this one?
2. Confirm the client keeps naming items by row id (stacks have no uiid), the uiid being identity/display only.
3. Uiid reuse after a restart when the top one was destroyed: accept (as today) or add the block-reserved high-water mark
   (recommended)?
4. Boot sweep: quarantine and serve (recommended), or refuse the boot?
5. `chat_command_log_items`: add a `uiid` copy so a GM-made whole item's audit row keeps its identity?
6. "Every item tooltip": nothing for a stack (uiid 0, recommended), or a grey "UID: -"?
7. Per-item-instance script state: follow the live row (row id) or the item (uiid)?
8. The row handle's code/wire name: `row_id` (proposed) or `player_item_id`.