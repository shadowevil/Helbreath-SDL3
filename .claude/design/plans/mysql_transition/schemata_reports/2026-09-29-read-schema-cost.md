# Schemata report - `read_schema` cost on MySQL

From: Helbreath (PM), 2026-09-29. Schemata `v0.1.0-rc.11` (`fed066f9`), MySQL 8.4.8, Windows x64, MSVC. Status: SENT -
the first version and this corrected one were both forwarded by the user on 2026-09-29. Follows `2026-09-29-p5-audit.md` (R34-R42).

Our P5 audit moved one check (count the tables of a schema that has tables but no Schemata stamp) from our own
`information_schema` query onto `schemata::read_schema`, as "use what Schemata ships". It works but is ~100x slower,
and the cause is inside `read_schema`, so every live read pays it. We measured the same reads in raw MySQL to show
where the time goes and what is achievable: about 13 ms instead of about 100.

**Correction to the first version:** it blamed the per-table round trips and asked for one pass per view. Raw
MySQL measurements show one pass per view is right for columns, indexes and keys (~6x), but the dominant cost is
the `CHECK_CONSTRAINTS` JOIN `TABLE_CONSTRAINTS`: at schema scope that join alone takes 88-121 ms, so a naive one
pass that keeps it is SLOWER than today. Ask (2) below is new.

## Requirement

**R43 - `read_schema` on MySQL spends ~100 ms where raw MySQL needs ~13 ms, and there is no cheap table list
(medium, performance).** **(source)** `read_mysql` (`src/schema/reader.cpp:2044-2073`, rc.11) lists the tables,
then for EVERY table runs its own `information_schema` query for columns (`:1657`), indexes (`STATISTICS`,
`:1811`), foreign keys (`KEY_COLUMN_USAGE` + `REFERENTIAL_CONSTRAINTS`, `:1860`) and CHECKs (`CHECK_CONSTRAINTS`
JOINed to `TABLE_CONSTRAINTS`, `:1917-1944`), each prepared uncached, plus one inbound-key query: 114 statements
for our 28-table world schema. Measured through Schemata: `read_schema(hb_world copy)` 117-128 ms Debug / 90-99 ms
Release.
**Raw MySQL, the same reads (MySQL 8.4.8, one session, server time per block, 3-5 runs, `hb_world`, 28 tables, 114
CHECKs):**

| read | per table (Schemata's shape, 28 x) | once for the schema |
| --- | --- | --- |
| tables list | - | 0.8-1.0 ms |
| columns | 18.6-20.1 ms | 4.0-4.7 ms |
| indexes (`STATISTICS`) | 14.1-15.9 ms | 1.3-1.4 ms |
| foreign keys (`KEY_COLUMN_USAGE` JOIN `REFERENTIAL_CONSTRAINTS`) | 20.0-24.8 ms | 2.0-2.4 ms |
| CHECKs, `CHECK_CONSTRAINTS` JOIN `TABLE_CONSTRAINTS` | 20.9-21.9 ms | **88-121 ms** (every join form tried: plain, filtered on both sides, derived tables) |
| CHECKs, the two views read SEPARATELY and matched by name client-side | - | 0.9-1.9 + 1.3-2.0 ms |
| inbound cross-schema keys | - | 1.5-1.7 ms |

So the floor for a full snapshot is about 13 ms (one pass per view, CHECKs unjoined), against ~80 ms for the same
queries per table and ~100 ms through `read_schema`. Two findings: the per-table loop costs ~6x over one pass per
view, and MySQL's data dictionary cannot join `CHECK_CONSTRAINTS` to `TABLE_CONSTRAINTS` cheaply at schema scope -
a naive "one pass" that keeps that join is SLOWER than today (96-131 ms measured).
Ask: (1) read each view once per schema (`WHERE TABLE_SCHEMA = DATABASE()`, ordered by table) and group
client-side; (2) read CHECKs as two unjoined queries (`TABLE_CONSTRAINTS` where `CONSTRAINT_TYPE = 'CHECK'` for the
table, `CHECK_CONSTRAINTS` for the clause) matched by constraint name - never a server-side join of the two;
(3) a cheap inventory call, `list_tables(connection, schema)` (names only, one statement, ~1 ms).
Acceptance: `read_schema` on our 28-table schema issues a constant number of statements, returns a snapshot
identical to today's, and takes within ~2x of the raw floor (under ~30 ms Release); `list_tables` is one statement
and agrees with `read_schema(...).tables` on names.
Our side once it ships: `count_tables` (`src/schema/ensure.cpp`) uses `list_tables`; every live read
(`ensure_schema` past the fingerprint fast path, `verify_schema`) gets ~8x faster with no change on our side.
