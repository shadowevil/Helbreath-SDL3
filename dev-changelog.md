## Ticket sweep: open tickets audited, decided and worked in parallel worktrees

### SQL
**Added**
- `drop_table_entries.chance` DECIMAL(5,4) (0 < chance <= 1, nullable until the next baseline) with UNIQUE (`drop_table_id`, `item_id`); world migration `0219_drop_table_chances.sql` states all 178 fishing, mining and wood chances, within about 0.4 points of the old odds, the most common entry of each table at 1.0. `drop_tables.rolls`, `drop_table_entries.weight` and `always_drops` are retired and unread (baselines 0162 / 0201 still write them); DEV needs one `--allow-destructive-schema` boot (HB-0841).
- World migration `0217_gm_kill_command.sql`: chat command 22 `/kill` (GM, role 50) with its required `--radius` flag parameter (uint, 1-40) and five enUS texts (HB-0882).

**Changed**
- World migration `0216_role_name_keys.sql`: role localization keys take the `role.<x>.name` shape and `roles.name_key` is repointed, so the boot key-shape warning is gone (HB-0575).
- `stage/server/db/world/authoring/object_footprints.json` synced to the live table: 40 types added (1033-1056, 1063-1078, `reviewed: false`) and type 44 updated (HB-0756).
- `gen_object_footprints_migration.py` refuses to drop footprint types missing from the JSON (`--drop-type ID` names an intended removal) and tolerates a predecessor with no content hash (HB-0756).

### Server (login/world)
**Added**
- One character in the world per account (HB-0900): entry is refused while any character of the account is online, and the refusal names it; an entry sent with `force_logout` logs the old character out (normal save) only after the new entry's own checks pass, holds the entry up to 2 s, then re-reads it as a plain entry behind the old save. Wire: `enter_game_request` +u8 `force_logout`; `enter_game_response` result 5 + `in_use_character`; `preload_request` +u8 flags (required, bit 0 force); `preload_response` result 5 + name; new `session_ended` 0x0250 (u8 `session_end_reason`, 1 = `logged_in_elsewhere`). Client and both servers ship together.
- Login password queue: at most 4 password jobs per IP address inside the 16-job queue, refusal warnings rate-capped; account-create no longer re-checks the name on its second pass (HB-0550).
- GM `/kill --radius N` (1-40, required; `chat_command_id::kill = 22`, `cmd_kill.cpp`, `kill_creatures_near`): kills every living creature in range, never players, summons or invulnerable creatures, crediting the GM so drops, kill statistics and death hooks fire (HB-0882).
- Bag overflow at entry (`mail_bag_overflow` / `revert_bag_overflow`, end of `finish_mail_load`): rows past the 1.5x slot ceiling, newest first, go out in system letters of up to 5, one atomic unit per letter with `on_refused`; uiids and provenance kept; currency, bound, frozen and ledger-uncovered rows stay (HB-0536).

**Changed**
- Fishing, mining and wood drop tables roll rarest first through `drop_list_catalog::make_list` / `roll` (one roll code for every drop); a table grants at most one stack (HB-0841).
- A summon's kill on a creature credits its present, living summoner in full (experience, kill statistics, drops, hooks); a summon's blow, miss or affliction on a player is judged as its summoner's (aggression mark, murder / PK brand) via `summoner_standing_in`; a dead summoner gets neither (HB-0431).

### Client
**Added**
- Entering a character whose account already has one in the world opens a kit choice popup naming the character in use (raw) with Force logout (bold) and Cancel; Force reruns the entry login and `enter_game_request` with `force_logout = 1`, only on the click. `overlay` gained a two-button `show_choice` state. `session_ended` reason 1 shows `world.logged_in_elsewhere` on the connection-lost dialog; the client never auto-retries. lang.json: `entergame.already_in_game`, `entergame.force_logout`, `entergame.force_cancel`, `world.logged_in_elsewhere` added, `entergame.failed_already_in_game` removed (HB-0900).

### Project
**Added**
- Agent MCP: `hb_widgets` `screen` / `prefix` / `contains` filters (HB-0693); `hb_batch` `terse` and per-step `return` (HB-0694); `hb_cast_at` takes a `name` resolved at call time, pins the id for the post-wind-up lookup and answers an unknown id with a stale-id hint and the nearest names (HB-0706); `hb_journal_drain` accepts `limit` as `max`, `hb_key` aliases (Enter, Return, Esc, PgUp...) and the full key list, `hb_flow` lists its flows (HB-0696).
- `db_migrate_verify.py` checks the world `-- content sha256:` header (step 1) and the booted schema's hash against it (step 3) via shared `verify_servers` helpers (HB-0553).
- `dev_servers.py` refuses to launch when exactly one of login / world lacks the current hb_schema hash, naming the stale exe (HB-0731).
- Worktree workflow: parallel tasks in `build/worktrees/<task>/` off one integration branch; the PM commits and merges back (`team_workflow/2-project-manager.md`).

**Changed**
- Agent MCP: registering a held port under another handle returns the existing handle; the default client skips one never seen listening (HB-0695); `hb_widgets` / `hb_entities` descriptions say how to find one thing (HB-0697); compact `hb_probe` drops `draw_stats` unless asked (HB-0698).
- `db_snapshot.py` restore refuses `hb_verify_*` names the sweep cannot drop (HB-0599).
- Footprint editor seed loader names the missing column instead of a bare ValueError (HB-0345).
- `creature_drops.md` sect. 4.3: the drop-list entry chance is the 1999 valuable-drop gate (HB-0847).

Summary: The open-ticket sweep: decisions recorded on 36 tickets, agent bridge and dev tooling fixes, and the worktree workflow. (2026-11-08)
