## Player statistics (server)

Design: `.claude/design/plans/player_statistics.md`. Ticket HB-0794. Built as the "ledger", renamed to statistics before merge (user, 2026-10-30).

### Server

**Added**
- HB-0794: `player_statistics` (new). One file per character, `<assets>/data/statistics/players/<character_id>.json` (tab JSON, `format` 1), holding:
  - `character_created_at`;
  - `lifetime` totals;
  - the open `session`;
  - `recent_sessions`, newest first, capped by the live `statistics.sessions_kept` (default 5).
- HB-0794 counters: 36 stats (`statistic`) and 8 per-id tables (`statistic_table`: kills / damage / deaths by creature, item uses, spells cast, gathered, crafted, seconds per map), each counted with an O(1) tap where the outcome is final.
  - Kills count for the credited player only.
  - Experience counts what was banked from play.
  - Mail counts once the database accepts the letter.
  - Play time accrues on the steady clock and the per-map seconds sum to it.
  - Rates are derived, never stored.
- HB-0794 writes: the tick keeps only the unflushed delta. The writer thread folds it into lifetime and session in one atomic rewrite, every live `statistics.flush_seconds` (default 60), at logout and at shutdown (after the script state drain).
- HB-0794 crash safety:
  - a leftover session closes at the next entry as of its last flush;
  - a replayed close is a no-op;
  - each connection closes only its own session.
- HB-0794 unreadable or mismatched files:
  - a file that cannot be read keeps that session in memory and is never overwritten;
  - a broken file, or one whose `character_created_at` differs from the database (an id reused after a reset), moves aside to `.broken.json` / `.broken1.json` / ..., never over an earlier one.
- HB-0794 boot sweep: removes the files of deleted characters. It is skipped when the characters read fails, or when it finds none while files exist.
- `atomic_file_writer` (new): the tmp-then-rename writer thread lifted out of `script_state`, now shared by the script state and the statistics.
- Self-tests for:
  - the taps;
  - session close, replayed close and crash close;
  - the kept cap and play time;
  - the sweep and its guards;
  - broken and reused-id files;
  - the second-connection guard.
  The world self-test passes (`world_self_test_verify.py`, after the rename).

### Tooling

**Added**
- `src/tools/scripts/statistics_tool.py` (read-only) has three commands:
  - `show <id> [--sessions]`: one character with stat names and per-hour rates;
  - `mart [--out]`: every character rolled up into world totals, per-id usage and per-character rates (the data mart);
  - `verify`: format, kills-by-creature against total kills, and seconds-by-map against seconds played.

**Changed**
- `deploy_assets.py` mirrors `stage/server/data` with `/XD statistics`, so a deploy never copies over or purges the runtime-written statistics.
