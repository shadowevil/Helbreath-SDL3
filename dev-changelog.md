## Working rules brought up to date, the Wizard Tower magic shop built, and server latency fixed and load-tested on this branch

### SQL

**Added**
- `stage/server/db/world/0118_wizard_tower_spell_shop.sql` (release 0.1.2-alpha) adds `spell_shops` (`id`, `internal_name`) and `spell_shop_spells` (`spell_shop_id`, `spell_id`, `sort_order`, unique per shop, indexed), seeds shop 1 `wizard_tower` listing all 64 spells ordered by circle, required INT and id, and gives Gandalf (creature 54) `npc_offerings` row 3980 of `offering_kind` 5 pointing at it.
- `stage/server/db/dev/player_recall_spell_fixture.sql`, the first dev fixture for `character_spells`: a re-runnable `NOT EXISTS`-guarded grant of `recall` to the botprobe character Botfighter (INT 200 against the spell's 20), so the Recall spell that replaced the Escape-key recall has a test character able to cast it.

**Changed**
- `player_chat_faction_fixture.sql` and `player_multi_client_sync_fixture.sql` no longer describe Escape as recalling a character home: they name casting Recall, or a position update, as what re-homes a test character now.

**Fixed**
- `src/shared/db/database.cpp` `database::open` sets `sqlite3_busy_timeout` (`busy_timeout_ms` = 5000) right after `sqlite3_open`, so a connection that finds the file locked waits instead of failing - the login server had died at startup with "player.db: exec failed: database is locked" when the world server opened the same data dir at once (written by the server agent as a one-off exception to the SQL write area, at the user's direction, 2026-09-15).

### Server (login/world)

**Added**
- `src/server/spell_shop_service.h/.cpp` loads `spell_shops` / `spell_shop_spells` at boot against `spell_shop_world_schema` 118 (logged "spell shops: loaded 1 spell shop(s), 64 listing(s)") and backs Gandalf's `offering_kind::spell_shop` (5, `dialogue.h`) offering.
- Three messages: 0x00F5 `spell_shop_open_request` (u32 npc_guid, u32 offering_id - 10 bytes), 0x00F6 `spell_shop_open` (u32 npc_guid, u32 spell_shop_id, then u16 spell_id + i32 price per row with -1 for not for sale - 12 + 6 per row, at most `max_spell_shop_rows` 128) and 0x00F7 `spell_learn_request` (u32 npc_guid, u16 spell_id - 8 bytes), answered by `spell_learned` with `spell_learn_result` values 2-8 added in `spell.h`.
- `world_runtime::spell_learn_gate` refuses in a fixed order - not_available (no shop open, out of range, or not listed), already_known, not_for_sale, int_too_low, spirit_too_low, not_enough_gold - and `grant_spell` debits the gold and inserts the `character_spells` row in one `player.db` transaction, sends the gold through `inventory_update` and writes a `shop audit` log line; 17 learn-gate and 8 wire `--self-test` cases cover it, and five learns were seen in game 2026-09-15.

**Changed**
- `spend_gold` is split into plan / write / apply helpers so `grant_spell` can write its debit inside its own transaction, and the NPC range check both shops use is `in_range_interaction_partner`.

**Fixed**
- World and login loops wake on their deadline instead of up to a Windows timer quantum late: new `src/shared/util/precise_sleep.h/.cpp` (`hb::shared::util::precise_sleep_until`, a thread-local high-resolution waitable timer with a restored `timeBeginPeriod(timer_resolution_ms)` fallback; `winmm.lib` in `server.vcxproj` / `loginserver.vcxproj`) replaces `std::this_thread::sleep_until` / `sleep_for` in the world server's 2 ms network poll, the login server's 50 ms tick and `world_link`'s 2 ms preload poll - measured with `load_probe` against Release at 5 bots, clock-probe round trip p50 8.40 -> 1.25 ms and p99 15.3 -> 3.3 ms.
- No two players share a tile: world entry, warp arrival (teleport tiles, the home-town revive, Recall) and resurrection in place all go through `world_runtime::resolve_landing_tile`, which keeps the requested tile when it is free and otherwise takes the nearest free tile within `tile_recovery_radius_tiles` (30); with none free, entry is refused with `server_error`, the warp aborts and the resurrection is refused - covered by nine `--self-test` cases and seen in game 2026-09-15 (a character whose saved tile was taken entered one tile away, logged).
- A world socket that never enters is closed: `world_enter_deadline_seconds` (20, `shared/net/timing.h`) runs fixed from accept and stops only when a `world_enter_request` arrives, so neither silence nor trickled bytes hold a session open - pinned by `world_runtime::pre_entry_timed_out` and five `--self-test` cases, and seen closing a silent and a byte-trickling socket at 20.0 s (2026-09-15).
- The login server closes a connection that sends no complete request: `login_first_request_deadline_seconds` (20) runs fixed from accept and stops at the first message, with the client loop's entries now `login_client_session`s and four startup self-test cases under `DEF_CLAUDE_TESTING` - seen closing a silent socket at 20.1 s (2026-09-15). A connection that has had its answer still has no deadline, on either server.
- A `protocol.h` comment that still quoted a 16 KB payload names `max_payload_size` instead.

**Removed**
- `recall_request` (0x00B5), the retired Escape-key recall: its struct, serialize/deserialize and `service_clients` handler are gone and the id is marked permanently dead like 0x00BA, so the Recall spell's teleport outcome is now `recall_player`'s only caller.

### Client

**Added**
- The spell book's study mode (`magic-shop.md` sect. 5c.1): Gandalf's "Study" offering (`npc_dialogue_bar` kind 5) sends `spell_shop_open_request`, and `spell_shop_open` opens the book - or switches an open one - titled "Spells - studying with <npc>", disarming any readied spell, hiding the Debug dev tabs and opening on the lowest circle holding a learnable spell, with known, learnable, not-for-sale and short-of rows and the unmet INT, spirit or gold in red - verified in game 2026-09-15.
- A learnable row confirms through `shop_confirm_dialog` (new `subject_name`) and sends `spell_learn_request`; the result shows as a ground notice from the new `spellbook.learn.*` lang keys, `spell_learned` plays `ui_success` through a new `sounds.hba` `event_sounds.json` binding, and the row flips to known in place.
- Ending the study - closing the book, `npc_interact_end` or walking out of range - sends `npc_leave_request`, closes the confirm and closes a book the study opened, while a book that was already open comes back in normal mode at its position however the study ended (`end_spell_study` re-mints it on the player's own X / Escape / right click too).
- Bridge surface under `DEF_CLAUDE_TESTING`: `spell_book.study_<internal_name>` widgets whose value names the row state (`known`, `learnable`, `not_for_sale`, or `short_of:` with the unmet `int` / `spirit` / `gold` joined by `+`), `shop_confirm.yes` / `no`, `npc_dialogue.offeringN`, journal events `spell_study_opened` / `spell_study_ended` / `spell_learn_requested`, and journal names for 0x00F5-0x00F7.

**Fixed**
- Weather after a warp or world entry: `in_game_screen` keeps each `map_weather` by map name and applies it once `apply_spawn` / `apply_warp` set the new map name, where the push used to arrive under the old name and be dropped - verified in game 2026-09-15.
- A world connection lost after entry, mid-warp included, now puts the entering popup up with `world.connection_lost` (`phase::disconnected`, the world frozen) and Escape returns to the main menu, where the world used to freeze with no word - verified in game 2026-09-15.
- A failed world entry is no longer a dead end: in `phase::failed` Escape calls `switch_character()` back to character select, still logged in, and `world.enter_failed` now reads "Could not enter the world. Press Escape to return to character select." - verified in game 2026-09-15.

**Removed**
- The journal's name entry for `recall_request`, and two `in_game_screen.cpp` comments that still described Escape as a recall.

### Project

**Added**
- `design/plans/magic-shop.md` plans the Wizard Tower magic shop - today's state, 1999's `DrawDialogBox_MagicShop` / `RequestStudyMagicHandler`, the user's decisions (confirm before learning, shortfalls and refusal reasons shown, reward-only spells listed as not for sale), five layout candidates with 5c - the spell book in a study mode - chosen (user, 2026-09-15) and its study mode spelled out in sect. 5c.1, plus the `spell_shops` schema, wire and learn-gate contracts the build follows - every proposal confirmed by the user 2026-09-15.
- `design/decisions/agent-messaging.md`, indexed under tooling and testing in `design/decisions.md`, records the return to `SendMessage` / `ListAgents` with the round trip verified 2026-09-11, what replaced each mailbox job, and the mailbox's history and retirement.
- The server latency and load-test work landed on this branch by user decision (2026-09-15), not as magic-shop work; its follow-up - two connections per player behind one packet sorter and a u8 channel byte - is queued for a later `dev-06-network` branch in `design/plans/network-dual-connection.md`, with the crowd-scaling findings and a draft contract (frame byte, exhaustive route table, message table, ordering dependencies, bind handshake, phasing) still to be agreed.
- `src/tools/load_probe` (`load_probe.exe`, Debug-only under `DEF_CLAUDE_TESTING`, listed in `helbreath.slnx` under `/tools/`) logs N headless bots in on worker threads, forms them into a crowd over a shared occupancy grid, and times `server_time_request` and `move_request` round trips over an idle then a walking phase, with jittered intervals so the OS timer quantum is sampled evenly.
- `src/tools/scripts/load_measure.ps1` runs a bot-count ladder against an isolated login + world pair under `build/loadtest` (ports 18196 / 18296 / 18396, world started before login, world at High priority, `-WorldExe` / `-Label` for a saved pre-change binary) and writes per-phase round-trip percentiles, messages per second, world CPU and tick-hitch counts to `results-<label>.txt` / `.csv`.
- The spell book's two font sources are tracked with their licences: `external/fonts/black_chancery.ttf` with `black-chancery-public-domain.txt` (the font's own public-domain notice) and `external/fonts/avqest.ttf` with `avqest-freeware.txt` (GemFonts, freeware as FontSpace lists it, accepted by the user 2026-09-15), each with a row in `external/fonts/readme.md` and an entry in `gen_third_party_notices.py`, so `THIRD-PARTY-NOTICES.txt` now lists 11 components.

**Changed**
- `claude_docs/performance_measurement.md` gains a second instrument section for `load_probe` / `load_measure.ps1` and the traps it caught: interval jitter against the OS timer quantum, millisecond sleeps rounding to 15.625 ms on Windows, starting the world before the login server, and a walk that cannot move; plus the timer fix's before/after ladders in Release and Debug, the idle-CPU cost of a poll that really runs every 2 ms (1000 idle bots 46% -> 80% of a core), and which rows not to trust.
- Pushes and pull requests happen only when the user asks in chat, never on the PM's own initiative: `CLAUDE.md`'s git rules and `claude_docs/team_workflow.md` lifecycle step 7 (user rule, 2026-09-11).
- `claude_docs/team_workflow.md` Dispatching picks each agent's model by the job - Sonnet 5 for contained work with a concrete lead, Opus 5 for genuinely hard reasoning - and keeps briefs token conscious (user rule, 2026-09-11).
- The PM's duties in `team_workflow.md` add restarting the dev servers at every session start; `claude_docs/environment.md` records that the supervisor dies with the session or a reboot and that there is deliberately no Windows autostart (user rule, 2026-09-11).
- `claude_docs/agent_bridge_playbook.md` warns that `hb_clients discover` attaches to any client on 8791-8798, the user's included, so an agent drives only a client it launched, and that two clients share `bin/client/client.log`.
- `claude_docs/agent_bridge_playbook.md` adds five traps test runs hit on 2026-09-15: a minimized client returns a stale `hb_screenshot` with no error and also mis-reports coordinates (`hb_probe` giving `ui_width` 640 and tiles that match no arrival, so click-to-move wanders until the window is restored), `hb_journal_drain`'s `types` matches `packet_in` / `packet_out` rather than a wire message name, movement is `state.player` / `player_moved` with its field list, not `state.entity`, an aim click that lands on an open dialog records nothing at all, and a ground notice (a learn's "You have learned X.") is journalled on no channel.
- `.claude/agents/test.md` drops its `effort: medium` header line, the likely reason the `test` agent type failed to load (it was the only agent definition carrying one); unconfirmed until a new session lists the type.
- Agents and the PM message each other with `SendMessage` again (user direction, 2026-09-11): `claude_docs/team_workflow.md` and `.claude/agents/{client,server,sql,test}.md` drop the claim-and-poll routine for agents writing to `main`, the PM writing to an agent id, STOP / SOON / FYI as a message's first word, agent-to-agent through the PM, and a `ListAgents` check before dispatching a role.

**Removed**
- The pull-based agent mailbox: `src/tools/scripts/mailbox.py` is retired to `reference/historical/scripts/` and its message store under `working/.claude-working/mailbox/` is deleted, now that the desktop app no longer blocks `SendMessage`.

Summary: working rules brought up to date and the Wizard Tower magic shop built - `spell_shops` in world.db 0118, the 0x00F5-0x00F7 learn flow behind an ordered gate, and the spell book's study mode; server latency work landed on this branch by user decision - precise loop sleeps in world and login, a SQLite busy timeout, and a `load_probe` / `load_measure.ps1` load test - with its two-connection follow-up queued for `dev-06-network`; plus no two players on one tile, weather on arrival, lost and failed world connections handled, `recall_request` retired and the spell-book fonts licensed. (2026-09-15)
