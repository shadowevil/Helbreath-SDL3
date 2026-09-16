## Database tooling branch opened, the queued networking split renumbered, and Schemata vendored

### Project

**Added**
- `external/schemata/` vendors our own Schemata library prebuilt at tag `v0.1.0-rc.1` (commit `09900071`), SQLite backend only, as `sch_core[d].lib` + `sch_sqlite[d].lib` under `lib/x64/<config>/` with the public headers under `include/schemata/`.
- `external/schemata/schemata.props` is the opt-in import; unlike `hba.props` it selects library names per `Configuration` because Schemata carries a `d` debug postfix (`CMAKE_DEBUG_POSTFIX`).
- `external/schemata/refresh.md` records the pinned commit, the exact CMake configure/build commands, what is copied in and what deliberately is not - the regeneration note `external/hba` never got.

**Changed**
- `external/readme.md` gains the `schemata` inventory row (`Ships in: server`, licence "ours; links nothing third-party") plus the two ways it departs from every other row: SQLite-backend-only, and it brings no SQLite of its own.

Notes
- `sqlite3_amalgamation.lib` is deliberately NOT vendored: `sch_sqlite.lib` holds only `sqlite_driver.obj`, and `shared.vcxproj` already compiles `external/sqlite/sqlite3.c`, so vendoring Schemata's copy would put a second SQLite in `server.exe`.
- Verified by compiling and linking a smoke program against the vendored archives in both configurations - `/MDd` + `sch_*d.lib` and `/MD` + `sch_*.lib` - which opened a database, created a table, inserted and read back a row, exit 0 in both; `server_version` reported 3.53.2, confirming it bound to this repo's own amalgamation.
- Schemata's driver uses only stock SQLite APIs (no `SQLITE_ENABLE_COLUMN_METADATA`, FTS5 or JSON1) and its newest call `sqlite3_changes64` needs 3.37 against the 3.53.2 vendored here, so no define was added to `sqlite3.c`.
- No `THIRD-PARTY-NOTICES.txt` change: that generator covers the client binary and this ships in the server, as `sqlite` already does.
- `design/plans/network-dual-connection.md` and `claude_docs/performance_measurement.md` no longer call the queued two-connection work `dev-06-network`: the user gave 06 to database tooling on 2026-09-15 (`dev-06-database-tooling`), so the plan keeps its contract and waits for a later number, and its sect. 4 is "the rest of the network queue" rather than a numbered branch's.

Summary: the branch was cut for database tooling, the queued networking split gave up the 06 number, and Schemata was vendored prebuilt under `external/schemata/` (SQLite backend only, linking this repo's own amalgamation) and proven to link and run in both configurations. (2026-09-15)
