## Database tooling branch opened, the networking split renumbered, and the game databases rebuilt on stricter rules

### SQL

**Added**
- Code-first schema models for all three databases under `src/shared/db/models/` (`world_model.cpp`, `player_model.cpp`, `gamedata_model.cpp`, with the `table_builder` DSL in `models.h`), which `schemata::ensure_schema` builds from an empty file and heals on open.
- `table_builder` declares uniqueness, CHECKs (`check()`, `table_check()`, `flag()`), `autoincrement()` and `references_composite()`, is STRICT by default, and `take()` refuses a nullable `unique()`/`unique_index()` column or a foreign key whose leading column leads no index; Schemata's `validate()` already refuses a keyless table and a nullable primary-key column.
- `schema_change_policy` on `database::open`: `allow_destructive_dev_only` is honoured only on the DEV channel, runs `verify_schema` first, logs every destructive operation and takes a `VACUUM INTO "<file>.pre_destructive_<UTC>.bak"` backup before applying; the default still refuses.
- Baseline data migrations: a `-- baseline` header makes `open` skip every older data file (left on disk, never edited), which is how a seeded table changes shape without breaking a fresh build.
- world.db `stage/server/db/world/data/0002_seed_world_content.sql`, a delete-first baseline of all 26 content tables (53,243 rows, content sha256 `32aa5631...`) that supersedes `0001_seed_world_content.sql`.
- `src/tools/scripts/extract_world_seed.py` extracts that seed from a backup-API snapshot of the live world.db, with per-table shape adapters, a required `--out`, `npc_offerings` ordered after `spell_shops`, and a `--hash` mode for the content hash.
- `schema_kind` on `database::open`, replacing the directory name as the statement of which database is being opened.
- `data_migration_checksums` in all three models, recording the FNV-1a of each data migration's file bytes as last accepted, so a recorded file that has not changed is never split into statements; a missing or stale row costs exactly one split and is rewritten.
- A frozen `code_first_baseline` row in `schema_migrations` on a database with no legacy history, so `migration_history()` answers the same schema version (world 118, player 13, gamedata 8) either way.
- `data/` migration directories under `stage/server/db/<database>/`, each with a README; world's states the baseline rule for shape changes to seeded tables, player's and gamedata's that those databases are rebuilt fresh.

**Changed**
- `database`'s internals run on Schemata - connection, prepared statements, schema management and data migrations - behind the same public facade.
- Every model table in all three databases is STRICT (Schemata's own `__schemata_meta` and `__schemata_migrations` are not), every on/off flag carries `IN (0, 1)` (including `characters.engagement` and `schema_migrations.backfilled`), and every foreign-key column is indexed.
- Every stored timestamp is INTEGER Unix seconds; `schema_migrations.applied_at` is converted from its old text form inside `open` before the schema pass, and `applied_migration::applied_at` is `std::int64_t`.
- world.db `npc_offerings`: `ref_id` is replaced by typed `talk_node_id` / `shop_id` / `spell_shop_id` foreign keys (NO ACTION, indexed) with per-kind CHECKs, and `kind` is limited to 1-5; `spell_outcomes`' typed references carry the same per-kind CHECKs.
- world.db `item_effects.id >= 1` (`items.effect_id = 0` stays, meaning no effect), and `status_effects.display_id` is nullable, NULL instead of `''` when unset.
- player.db `accounts.id` and `characters.id` are AUTOINCREMENT, so an id gamedata.db points at is never handed out again.
- player.db `is_criminal` is `criminal_count >= 0` (it counts kills); `cur_hp/mp/sp`, `last_login_at` and `current_durability` are NULL when unset; `accounts.email` has no default.
- player.db `character_spells` and `player_items` reference `characters(id, account_id)` through a composite key backed by `UX_characters_id_account_id`, replacing the single-column character keys.
- gamedata.db `ground_items.owner_id` is replaced by nullable `owner_character_id`, NULL together with `owner_protect_until`; `current_durability` is nullable throughout.
- `database::select` types a column from the model rather than from SQLite's per-value storage class, and `migrations_dir()` resolves to `<assets>/db/<key>/data`.
- Data migration files are split into statements with `sqlite3_complete()` rather than on `;`, which a semicolon inside a localization string used to break.
- Foreign-key names come from `schemata::generated_identifier()`, so the one 65-character key is `FK_status_effect_damage_modifiers_status_effects_status_b8afeeaa`.
- The `table_builder::check()` comment records how CHECKs are matched (two stored clauses and one AND compare equal; BETWEEN, OR and NOT are not split) and that every stored column-level `>= 0` CHECK must be declared, because an undeclared one is dropped as a widening change.
- Dev fixtures in `stage/server/db/dev/` use `criminal_count`, NULL pools and durability and Unix seconds, and the multi-client sync fixture writes `engagement = 1` itself.
- `database::open` decides which data migrations must run from the recorded history and the recorded file bytes before splitting any file, and calls `schemata::migrate` only when something is pending; a file whose bytes differ is still split and still refused when its statements changed.
- The `<file> is a baseline - N older data migration(s) superseded and not run` line dropped from INFO to DEBUG, so a boot with nothing to apply is quiet; every migration actually applied still logs one INFO line.

**Fixed**
- A boot that applies nothing no longer re-reads and re-splits both 2 MB world seed files: the whole data-migration phase on the live world.db is 7 ms against the 354-367 ms measured in Debug, and the read-and-split pair alone went from 162 ms to ~5 ms (36 ms to ~4.5 ms in Release).
- Migration files are read with one block read instead of a character-at-a-time `istreambuf_iterator`, which by itself cost 62 ms per 2 MB file in Debug; a short read now fails instead of yielding a silently truncated migration.
- An empty migration file is detected without splitting it, before the baseline is settled, so the superseded count is unchanged.

**Removed**
- Replay of the 139 legacy `.sql` migrations on open; the files stay in the tree as history and the schema they arrived at is declared by the models.
- The `player_force_combatant_engagement.sql` dev script and its whole-table trigger, and world.db `idx_spell_shop_spells_shop`, which the unique index covers.

### Server (login/world)

**Added**
- A boot reference sweep (`src/server/reference_sweep.*`) runs before sockets and spawns: dangling gamedata rows are deleted or their owner cleared, player.db and world.db findings are reported, and a column mismatch refuses the boot; `--self-test` runs it dry.
- `worldserver --allow-destructive-schema` passes `allow_destructive_dev_only` for player, gamedata and world and works with `--self-test`; the login server and the supervisor never pass it.
- Interserver `character_presence_request` / `character_presence_response` (0x0103 / 0x0104): the login server asks the world server whether a character is in play before deleting it; interserver ids are bounded to [0x0100, 0x0200) and dropped when they arrive on a client connection.
- `shared/util/unix_time.h`: strong Unix-seconds and milliseconds types, a rounded-up `deadline_after`, and database and wire conversions.
- Self-tests for the sweep classifiers, character presence and ground-item windows.
- `pending_replies<key, value>` in `loginserver/world_link.h`: socket-free correlation of inter-server replies by the `query_id`/`ticket` the wire already echoed, with a link generation counter so a request whose connection died is refused at once instead of waiting out its deadline.
- A per-character in-flight guard (`login_world_work::character_busy`): at most one world request per character, which is what keeps the delete guard sound now that the presence query no longer blocks; a second request for that character is refused with `server_error` and a log line.
- Abandoned and client-vanished enter-games send `preload_cancel`, freeing the world's reservation instead of waiting out its 30 s TTL.
- `cache_service::total_bytes()` / `entry_count()`, and a login-server WARNING when its char-select cache is under 64 bytes (measured: 5 unseeded, 2829 seeded).
- Login-server self-tests for the async request flow (duplicate, unknown, late and second replies, a lost link, the deadline boundary, a disconnected client) and the cold-start cache threshold and recheck cadence: 30 checks at debug startup.

**Changed**
- Character delete is refused with `server_error` when the character is in the world, being entered, or the world server is unreachable or silent for 5 s, and each refusal logs its reason.
- Character delete removes the character's buyback rows and clears its ground-item ownership in one gamedata transaction, then deletes the character by `(id, account_id)`; the login server opens gamedata.db as a data consumer and refuses deletes if it cannot.
- Every stored timestamp is written and read as Unix seconds, while the wire keeps epoch milliseconds and the use-item cooldown stays in milliseconds in memory.
- Ground items record their owner as `owner_character_id`, round their windows up to whole seconds, clamp them at load, and resolve the owner's live object id when streamed.
- NPC offerings use the typed keys, and the cache derives the wire `ref_id` from them with unchanged bytes.
- `criminal_count` replaces `is_criminal`; a NULL pool restores full and a NULL durability means the definition's maximum.
- World server opens player.db, gamedata.db and world.db through `database::open` with their `schema_kind` and data-migrations directory; the login server opens player.db as a schema authority and world.db as a read-only consumer.
- `spell_shop_service::load` gates on whether `spell_shops` can be read rather than on a migration number.
- Login client sessions carry a monotonic, never-reused id, so a request waiting on the world names its client by id rather than by a pointer into a vector that reallocates.
- `cache_recheck_interval_seconds` moved from `world_runtime.cpp` into `shared/net/cache_service.h` so both servers derive their sliced recheck cadence from one constant; the world server's cadence is unchanged.
- The three "the world did not answer" delete refusals - unreachable, link dropped, no reply in time - are distinct log lines instead of one.

**Fixed**
- A deleted character's buyback rows no longer outlive it, where the next character of the same account could have inherited them.
- The login server no longer blocks its accept/serve loop on the world server: a character delete used to stall every other client for up to 4.03 s waiting on `character_presence_response`, and about 2 s per delete on a blocking connect to a world server that was down. Both inter-server round-trips (presence and enter-game preload) are asynchronous, and the connect is non-blocking with a 2 s retry, all on the existing packets.
- The login server recovers a char-select cache built from an unseeded world.db: it reruns the sliced `cache_service` recheck instead of trusting one read at startup, so a cold start no longer serves near-empty blobs for the life of the process.
- A malformed or short inter-server reply on the login link is logged rather than silently skipped.
- Stale comments about offering references, ground-item ownership and stored time units now match the code, and the two that still called the queued networking split `dev-06-network` name it by its plan instead.

**Removed**
- `now_epoch_ms()`, the `durability_uninitialized` placeholder, and `spell_shop_world_schema`.
- `world_link::request_preload` / `request_presence`, the blocking round-trips, and their `precise_sleep` poll loops.

### Project

**Added**
- `external/schemata/` vendors our own Schemata library prebuilt at tag `v0.1.0-rc.5` (commit `3419710`), SQLite backend only, as `sch_core[d].lib` + `sch_sqlite[d].lib` under `lib/x64/<config>/` with the public headers under `include/schemata/`.
- `external/schemata/schemata.props` is the opt-in import; unlike `hba.props` it selects library names per `Configuration` because Schemata carries a `d` debug postfix.
- `external/schemata/refresh.md` records the pinned tag and commit, the CMake commands from a `git archive` export of the tag, what is copied in and what is not, the short-build-directory rule that avoids `FTK1011`, and the `HAVE_USLEEP=1` define our `sqlite3.c` would need off Windows.

**Changed**
- Schemata re-pinned from `v0.1.0-rc.1` (`09900071`) through `v0.1.0-rc.3` (`fbbbb1a`) and `v0.1.0-rc.4` (`a0c07d0`) to `v0.1.0-rc.5`, picking up inline UNIQUE matching, CHECK declarations and AND-splitting, truthful nullable SQLite keys, unique-index collation, shortened generated names, no-op runs that write nothing, and STRICT tables.
- `external/readme.md` gains the `schemata` inventory row plus the two ways it departs from every other row: SQLite-backend-only, and it brings no SQLite of its own.
- `shared.vcxproj`, `server.vcxproj` and `loginserver.vcxproj` import `schemata.props`; `shared.vcxproj` compiles the model files and lists `util\unix_time.h`, and `server.vcxproj` compiles the sweep.
- `.claude/agents/sql.md` carries the user's 2026-09-16 schema standards: a key on every table, no NULL key column, NULL only for unset with 0 kept for real states, Unix-second timestamps, flag CHECKs, indexed foreign keys, database-enforced redundant relationships, guarded cross-database references, and world.db as the only data that must survive a change.
- `src/tools/scripts/extract_world_seed.py` excludes `data_migration_checksums` alongside `schema_migrations`: both are a record of one database, never content.
- `src/tools/scripts/db_nudge_reset.ps1` is retired: it prints why and exits 1, because winding `user_version` back no longer re-arms anything and deleting a `schema_migrations` row would damage the preserved history.
- `.claude/agents/test.md` records that the `botprobe` fixture account was wiped by the 2026-09-16 rebuild, that an old `player.db` from `.backups/` cannot be restored over it, and how to recreate fixtures over the wire or the New Account page.
- `claude_docs/environment.md` (single-project `SolutionDir`) and `claude_docs/hba-workbench-mcp.md` (Workbench exe) point at the repo's new home under `source\Helbreath-SDL\` instead of the retired `source\repos4\`.

Notes
- `sqlite3_amalgamation.lib` is deliberately NOT vendored: `sch_sqlite.lib` holds only `sqlite_driver.obj`, and `shared.vcxproj` already compiles `external/sqlite/sqlite3.c`, so vendoring Schemata's copy would put a second SQLite in `server.exe`.
- Vendored prebuilt rather than through CMake `add_subdirectory` as Schemata's `HOW_TO_VENDOR.md` recommends, because this solution is MSBuild and `external/readme.md` governs how a library lands; the upstream constraints (tag not branch, link-time backend, `/MD` runtime, `d` postfix) are honoured.
- rc.5 was smoke-tested in both configurations (`server_version` 3.53.2, bound to this repo's amalgamation); the solution builds in Debug with no compiler warnings (the only warnings are LNK4099 for the vendored zstd archive's missing PDB), and the servers build clean in Release.
- The pilots (rc.3, rc.4) were verified by the test agent on snapshots of the legacy-migrated and live databases: no drift, 0 statements applied, empty files that verify, and identical constraint enforcement on both sides.
- The test agent verified the wave on copies: an ordinary boot refuses the old world.db unchanged, the one-time run keeps every world row (content `32aa5631...`, 118 history timestamps converted), a second run and a fresh build agree, 975 constraint probes behave identically on migrated and fresh files, the 12 world and 3 login cache hashes match the old build's, and character delete is refused in the world, while entering, and with the world server broken, dead or silent.
- The boot sweep over ~4.8k rows takes ~94 ms in Debug and ~7 ms in Release; every stored timestamp read back as an integer in the seconds range.
- Deployed 2026-09-16: the dev player.db and gamedata.db were deleted and rebuilt from the models, and `worldserver --allow-destructive-schema --self-test` ran once on world.db (2.7 s, 805 checks passed, backup `world.db.pre_destructive_20260916T211059Z.bak`, content still `32aa5631...` before and after); the supervisor then booted both servers with the schema matching and no warnings.
- A seed that fails partway leaves world.db in the new shape with the typed offering keys NULL until an ordinary boot applies it; the pre-destructive backup covers that window.
- The four follow-up fixes were verified after deployment: a second client's login behind an outstanding delete went from 4.03 s to 0.051 s (median of 5) against a silent world server and 0.035 s against a dead one, with the delete's own refusal landing at 5.6-6.0 s and paid only by that client; the per-character guard refuses a second request for the SAME character in 2-4 ms while leaving a different character's request outstanding; all 15 cache hashes and the five inter-server message sizes (0x0100-0x0104, presence 22 and 7 bytes) are unchanged; a cold start now warns and recovers in 5.1 s; an abandoned preload reservation is cancelled after 5.65 s instead of its 30 s TTL; and `worldserver --self-test` still passes 805 checks.
- A comment-only edit to a recorded data migration is still accepted, but costs one extra split, because the skip gate is the file's byte checksum; the boot after it is quiet again. In Release the skip is only visible as the absence of the applied line, since the new lines are DEBUG.
- Schemata's own `__schemata_migrations.applied_at` is library-owned text and stays outside the Unix-seconds rule; range CHECKs on enum codes and facing directions were left out as a standard the user has not set.
- `design/plans/network-dual-connection.md` and `claude_docs/performance_measurement.md` no longer call the queued two-connection work `dev-06-network`: the user gave 06 to database tooling on 2026-09-15, so the plan waits for a later number.

Summary: the branch was cut for database tooling and the networking split gave up the 06 number; Schemata was vendored prebuilt at `v0.1.0-rc.5`, all three databases take their schema from STRICT C++ models under the user's new key, NULL, time and relationship standards, world content ships as a baseline seed, and the servers gained a boot reference sweep and guarded character deletion. (2026-09-16)
