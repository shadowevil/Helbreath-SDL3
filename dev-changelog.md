## Adopt Schemata rc.23: one-call startup, bounded chat purge, batched social-list reads

### SQL

**Added**
- `database::remove(table, where, less_than, delete_batch)` bounded delete (Schemata R47 `DeleteLimit`): ascending order, empty order = primary key, a non-empty order must end on the primary key or the call refuses (-1, logged), unmodelled tables refused; returns rows deleted, 0 when done, -1 on failure.
- `one_of{column, values}` IN-list filter on `database::select_rows` / `for_each_row`; an empty list matches no rows, never "no filter".
- Data migrations accept `-- phase: after_columns` (Schemata R46 hold-back) alongside `before_schema` / `after_schema`; `any` is still refused.
- Facade self-test covers the bounded delete (limit, order, refused out-of-key order), the empty IN list, and the plain `remove(table, row) == 1` overload.

**Changed**
- Vendored Schemata rc.23 (`3e898d7`, was rc.20), headers + libs, hashes in `external/schemata/refresh.md`; adds `query/join.h`.
- `src/schema/ensure.cpp` boots through one `migrate_and_ensure` call with `StartupOptions{migrate, schema, before_seed}`; the environment stamp is written in `before_seed`, the stamp check before any write and the DEV-only destructive/`__pd_` backup policy are unchanged.
- Hot reload refuses every phase but `after_schema` ("restart required").

### Server (login/world)

**Fixed**
- The chat log's 7-day purge now deletes `hb_logistics.chat_messages` rows past retention on the persistence writer, in batches of 1000 ordered `sent_at, id`, at most 20 batches a pass, a backlog's next pass 5 s later, otherwise hourly; the "cannot be purged yet" boot warning is removed.
- The purge job catches its own exceptions and always returns a failed result, and a pass with no result after `chat_log_purge_stale_seconds` (15 min) is logged once and replaced; a late result from a replaced pass is ignored by pass id.

**Changed**
- Loading a character's friend and ignore lists reads each list's names in one `characters` IN read (2 statements a list instead of 1+N), padded to fixed IN lengths 8/32/50 (`social_name_buckets`, static_assert ascending) and chunked past 50 so the shared statement cache sees at most 3 shapes.
- `row_source` gains an IN-list `select` overload (live connection, memory store, probe).

**Added**
- World self-tests cover the purge pass, its tick cadence, timeout recovery and late results, and the social list load's order, read count and chunking.

### Project

**Changed**
- `.claude/docs/team_workflow.md`: every Schemata request states how Helbreath uses the library (runtime `add_table` models, no entity types, `information_schema` sessions with qualified tables); R46-R48 marked shipped, R49 (typed-free joins) filed as SCH-0051.
- `.claude/docs/versioning/database_versioning.md` documents the `before_schema` / `after_columns` phase lines; `mysql_transition.md` records that sessions stay on `information_schema` (2026-10-18).

Summary: Schemata rc.23 vendored and adopted in the schema startup, the database facade (bounded delete, IN lists), the world chat-log purge and the social list load. (2026-10-18)
