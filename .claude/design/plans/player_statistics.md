# Per-player statistics (HB-0794) - server built, client view designed

**Renamed 2026-10-30 (user: "rename it ... but then also rename the logistics to statistics"):** the feature was the
"ledger"; it is now **statistics** everywhere: `src/server/player_statistics.{h,cpp}`, files in
`<assets>/data/statistics/players/<character_id>.json`, config `statistics.flush_seconds` / `statistics.sessions_kept`,
tool `src/tools/scripts/statistics_tool.py`. "Ledger" and "logistics" below are the historical names. The MySQL
`hb_logistics` schema (the chat log) and the client's `client_logistics` (emoji usage) are different things and keep
their names.

**Client view, user rulings 2026-10-30:**
- "We want to restrict the statistics to single dialog, don't add to others unless I ask." Statistics appear in one
  place only. No creature-hover counts, spell-book tooltip counts, logout summary or character-select line unless the
  user asks for them.
- "They only need to see the session, the recent is for us": `recent_sessions` is developer data (the data mart and
  `statistics_tool.py`) and never goes on the wire. The player sees the current session; whether Lifetime stays beside
  it is awaiting the user (assumed yes, from "see session ledger as well as whole ledger").
- The proposed place is a fourth **Statistics** tab on the Character Info window, with a This session / Lifetime
  switch, four summary tiles (time played, experience, gold, tiles walked, each with its per-hour rate), and a section
  dropdown (Bestiary, Combat, Economy, Professions, Travel) over a list. Mocked up in game style on 2026-10-30.
- **The client moves Time played itself** (user, 2026-10-30: "Server already sends server time, we just use that and
  let the client control it's time view movement. Then sync next time the user logs in."): the first snapshot after
  entering the world gives the base; the client advances it on the server time it already receives; later snapshots
  do not re-sync it; play time alone never triggers a push. "Sync to client, not client to server": the server's
  play time is the truth and flows only to the client; the client's movement is display only and is never sent back.
- **This session is the default selection** (user, 2026-10-30: "Also default tab is session not lifetime").
- Wire (agreed 2026-10-30, supersedes sect. 3's layout): `statistics_request` 0x023B (u8 subscribe) and
  `statistics_snapshot` 0x023C (session block then lifetime block; per block u8 stat count {u8 id, u64}, u8 table count
  {u8 table, u16 rows {u32 key, u64}}; zeros omitted, 200 rows per table at most). Pushed on subscribe, then every live
  `statistics.push_seconds` (10) only when changed. Id enums move to `src/shared/game/statistics.h`.
- Sections in the dropdown: General, Bestiary, Combat, Spells, Items, Economy, Professions, Travel.
- **The list under the dropdown scrolls** (user, 2026-10-30: "Just make sure the bottom section is scrollable"): mouse
  wheel plus the kit scrollbar, the same as the Character tab's Combat / General boxes; the tiles and dropdown stay
  fixed above it. A section with more rows than fit (the Bestiary will) never clips or grows the window.
- Sect. 3's send-only-while-open sync stands, since nothing outside the dialog reads the data.

User asks, 2026-10-30:
- "a per player logistics on the server side, which can sit inside bin\server\data\logistics\players\ ... Essentially a ledger. Synced periodically".
- "How many of a specific entity they have killed, and a grand total counter".
- "This should be easily done because we can leverage scripts ... Unless you think it should be built directly into the server".

This design came from a read-only Opus pass on 2026-10-30. Nothing is built. The open questions are in sect. 7.

**User rulings 2026-10-30 (supersede sect. 1 history and sect. 3-4):**
- Server side first; the client view comes later.
- One world server.
- Flat files: "A player gets 1 entry in the lifetime ledger. Then multiple sessions in the ledger but we only want to keep track of the last 5 sessions, anything after that can get dropped."
  - So it is one `players/<character_id>.json` holding `lifetime`, `session` (current) and `recent_sessions` (newest first, capped by live `logistics.ledger.sessions_kept`, default 5).
  - There is no jsonl.
- Play time is kept per session and accumulated.
- Rates (XP per hour, gold per hour) are derived, never stored.
- "Literally as much player action information as we can get", and every counter costs O(1).
- A Python roll-up tool builds a data mart across all players.

## 0. Scripts, built in, or hybrid

**Recommended: a hybrid that leans on the server.** C++ owns the core counters, the store, the flush and the wire. Scripts get a single write call (`script_world::ledger_add`) for counters of their own, kept in tables 100 and up. Scripts never feed the core counters, for these reasons:

- **Integrity.**
  - A script can `end_chain`, which skips later subscribers (hook_table.h:179-187).
  - A script that throws is disabled (script.h:27).
  - Either way the ledger stops counting without anyone noticing.
- **Most hooks fire before the outcome is decided.** Each of these can still be changed or refused after it fires:
  - `player_on_gain_experience` (world_runtime_leveling.cpp:73)
  - `player_on_gain_gold` (world_runtime_hook_points.cpp:219)
  - `item_before_use` (world_runtime_inventory.cpp:504)
  - `player_after_kill` (world_runtime_combat.cpp:2306) is the only one that fires after the fact.
- **Reach.** `script_world` is query-only (hook_context.h:58-115): it has no session, no character id and no writes.
- **Cost.** It does not decide anything: a C++ counter tap is one hash increment, and a script tap is one extra indirect call.
- **Adding a counter later** takes one enum value, one tap line and one lang key; the wire does not change.

## 1. Data model

The **aggregate counters are the record.** An event log per kill would mean replaying it to show totals and writing thousands of lines an hour. The user's jsonl-with-overflow idea becomes an optional per-session **history**, phase 4.

- **totals.json** lives at `bin/server/data/logistics/players/<character_id>/totals.json`.
  - It is tab JSON, rewritten whole and atomically.
  - Its content is `{"format": 1, "character_id", "updated_at", "stats": [[id, value]...], "tables": [[table_id, [[key, value]...]]...]}`.
  - Keys and values:
    - stat ids are u8: 1 total kills, 2 experience gained, 3 deaths by creature, 4 deaths by player, 5 deaths other; later 6 gold gained, 7 gold spent, 8 player kills;
    - table ids are u8: 1 kills per creature id, 2 uses per item id; later 3 casts per spell, 4 gathered per item, 5 crafted per item, 100 and up for script counters;
    - every value is u64.
- **History (phase 4)** is `history-00001.jsonl`, one line per session or flush holding that period's increments.
  - Each file is capped at 1 MiB (live setting), then rolls to the next number.
  - The newest N files are kept (live, default 8).

## 2. Write path

- **Store.** A new `player_ledger_store` (src/server/player_ledger.{h,cpp}): character_id -> stats array plus a `unordered_map<u16,u64>` per table, and a dirty flag. A tap is an O(1) add on the tick thread.
- **Writer thread.** The persistence worker speaks MySQL only. Lift `script_state`'s tmp-then-rename `jthread` writer (script_state.cpp:432-460) into a shared `atomic_file_writer`, used by both.
- **Load.** Loads are queued on the writer, in order, so a relog reads after its own logout write. Increments that arrive before the load lands are held as a pending delta.
- **Flush.** Dirty players every `logistics.ledger.flush_seconds` (live, 60), at logout beside `save_player` (world_runtime_sessions.cpp:625), and at shutdown after `m_script_state.save_and_drain()` (world_runtime.cpp:961).
- **Crash loss** is at most `flush_seconds`. Every write is a whole snapshot, so it is idempotent.
- **Several worlds (later):** move the backend to `hb_logistics.player_ledger(character_id, kind, key_id, value)`, behind an interface so the taps do not change. DEV only for now.
- **Deploy hazard:** `deploy_assets.py:143` mirrors `stage/server/data` with `/MIR`, which would wipe the ledger. Phase 1 adds `/XD logistics`.

## 3. Sync

The client asks when the view opens, and the server pushes the full snapshot while the view stays open, only when something changed. A snapshot is about 1.6 KB for 150 creature rows.

- `ledger_request = 0x023B`, client to server: `u8 subscribe` (1 when the view opens, 0 when it closes).
- `ledger_snapshot = 0x023C`, server to the owning client: `u8 stat_count, {u8 id, u64 value}..., u8 table_count, {u8 table_id, u16 rows, {u16 key, u64 value}...}...`. Unknown ids are ignored on both sides.
- Push cadence: `logistics.ledger.push_seconds` (live, 10), batched like `flush_combat_stats` (world_runtime_combat.cpp:398).

## 4. Client view

- **Where.** A fourth character-sheet tab, `ledger_page = 3` (character_sheet_dialog.h:222).
- **Sections.**
  - Summary.
  - Kills: the grand total first, then each creature, most kills first.
  - Items used.
  - Later: spells, gathered, crafted.
- **Names** come from the content cache (`creature_of`, loc_item, loc_spell), never lang.json. An unknown id shows `#<id>`.
- **Lang keys:** `charsheet.tab.ledger`, `ledger.section.*`, `ledger.stat.*`, `ledger.unknown`, `ledger.loading`, `ledger.empty`.
- **Caching.** The client keeps the snapshot in memory only; the server owns the data.

## 5. Retention and tools

- `totals.json` is bounded by the number of creature and item ids.
- **Character delete.** The world never hears of a delete (the login server does it), so a boot sweep removes `players/<id>/` folders whose id is not in `characters` (read at world_runtime.cpp:640). Ids are never reused.
- **Tool:** `src/tools/scripts/ledger_tool.py`, with `show <id>` (names from hb_world), `verify`, `prune-orphans`, `history`, `compact`.

## 6. Phases (each shippable, each reviewed)

1. The store, the shared atomic writer, totals.json, load, flushes, the deploy `/XD`, the boot sweep, both messages, the Ledger tab, and self-tests.
   - Counters:
     - kills per creature plus the total, at `credit_creature_kill` (world_runtime_combat.cpp:2288);
     - experience banked, after `advance_experience` (world_runtime_leveling.cpp:89);
     - items used per item id, after a successful `apply_item_effect` and consume (world_runtime_inventory.cpp:517-525, dye :590);
     - deaths by cause, at `kill_player` (world_runtime_death.cpp:22).
2. Gold gained (world_runtime_hook_points.cpp:216) and spent (`spend_gold`, `apply_gold_debit` world_runtime_shops.cpp:1086), spells cast, player kills (`judge_player_kill` world_runtime_combat.cpp:706).
3. Gathering:
   - fishing: `land_fishing_catch` (world_runtime_fishing.cpp:390);
   - mining: `rock_mined` (world_runtime_rocks.cpp:285), which needs the miner passed in;
   - woodcutting: `land_tree_strike` (world_runtime_trees.cpp:71);
   - cooking: `complete_cook_craft` (world_runtime_cooking.cpp:243).
   - Also `script_world::ledger_add` for script counters.
4. History jsonl with rollover, plus `ledger_tool.py history` / `compact`.

Distance walked is deferred: it would be a per-step tap on the hottest path.

## 7. Open questions (recommended answer first)

1. Aggregates first, with the capped jsonl history in phase 4 (recommended), or a per-event jsonl now?
2. A kill counts for the credited player only (recommended; the existing `credit_creature_kill` rule), or for everyone who did damage?
3. Spells count when they land (recommended) or when the cast starts?
4. A deleted character's ledger is removed at the next world boot (recommended), or archived?
