# server data architecture (settled 2026-06-11; db roles corrected 2026-06-13)

_Split out of `.claude/design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._


**Current state (2026-10-01): three MySQL schemas, not SQLite files.** `hb_world` (content, built from the
C++ model in `src/schema/models/` plus the data migrations in `stage/server/db/world/data/`), `hb_gamedata`
(live world state) and `hb_player` (accounts and characters), reached through Schemata (`external/schemata`,
pinned in its `refresh.md`). SQLite and `external/sqlite` were removed in MySQL plan P6 (2026-09-30); the
owner / writer roles in the table below still hold, read `world.db` as `hb_world` and so on. Everything from
here down that speaks of files, `ATTACH`, or SQLite behaviour is history: `plans/mysql_transition.md` is the
record of the move.

**Three SQLite databases** (history; vendored amalgamation in `external/sqlite`, public domain). The roles
below reflect the 2026-06-13 correction that swapped the earlier `world.db`/`gamedata.db`
responsibilities:

| database | owner / writer | contents |
|---|---|---|
| `player.db` | loginserver (accounts), world server (characters + sub-tables) | durable player data: accounts, characters, and per-character/per-account sub-tables (position now; items/skills/stats later). Child tables carry `<parent>_id ... ON DELETE CASCADE`; ACID transactions make character saves atomic (kills dupe/corruption classes by construction) |
| `world.db` | edited rarely (admin/dev); servers read at boot | durable developer-authored static definitions: item store, NPC store, the **map registry** + spawn points, and the map-derived **game objects** (`gameobjects` catalog of object types + `gameobject_spawns` placements + `gameobject_footprints`, HB-0321; seeded from a pipeline-generated migration derived from the analysis sidecars - see `world-objects.md`). Teleport tiles are not yet in `world.db` (the `.maptele.json` layer is unported) |
| `gamedata.db` | world server | live runtime world state: currently spawned NPCs, ground items, current server time — a cache/override layer over `world.db` definitions, **regenerated from `world.db` when absent** (safe to delete) |

- WAL mode; one writer per table domain; same-host multi-process access is safe.
- **Schema versioning from day one**: every db carries a stored schema version
  (`PRAGMA user_version`); idempotent migrations run at boot from versioned `.sql` files under
  `stage/server/db/<database>/` (see `enter-game-handoff.md` — inline C++ DDL
  retired).
- **Access layer (user spec)**: no raw SQL at call sites — a structured wrapper
  (`shared/db`) with explicit insert/update/remove/select methods taking field maps and
  condition structures; SQL is constructed internally with bound parameters (DDL lives in
  versioned `.sql` migration files under `stage/server/db/`, not in code).
- **Passwords**: industry-standard one-way hashing — PBKDF2-HMAC-SHA256 (high iteration
  count) with per-user salt + server-side pepper (pepper lives in config, separate from
  the db); Argon2id is the sanctioned upgrade path if we ever vendor it. Wire format
  stays 1999-compatible (plaintext in the packet); storage never is.
- **Password verification cost (2026-06-12)**: the hash's slowness must come from its
  iteration count, never from build flavor — `password.cpp` compiles optimized in every
  configuration (per-file overrides in `shared.vcxproj`; debug runtime library unchanged),
  and the PBKDF2 loop reuses precomputed HMAC pad states (bit-identical output, gated by
  the startup self-test). Because the protocol re-authenticates statelessly on every
  request, the login server keeps an in-memory verification cache (account id -> cheap
  salted+peppered proof, established only by a successful full verify, constant-time
  compared, erased on password change, never persisted) so only the first login per
  server process pays the full cost.
- **No artificial connection delays (user directive, 2026-06-12)**: connection stages
  advance the moment the real event lands (socket established, response received); the
  shared timing constants (`shared/net/timing.h`) are real timeouts only — the request and
  interserver-request timeouts and the world preload-claim window — never staged delays.
  Players feel genuine network and server time, nothing staged.
- **Configuration = JSON** (`<app>.json` in each server's working directory): bind
  address, port(s), database paths, limits; `//` comments allowed (nlohmann
  ignore_comments); servers self-provision a default config on first boot.
- Server tick architecture + GM/admin design: discussed soon, not yet decided. Direction
  (user): stay close to the original's cadence but fix its "time-steppy" feel; ~20 TPS
  (Minecraft-like) is the working reference point.

## the gen_*_seed.ps1 generators - RETIRED (2026-09-29)

`gen_map_seed`, `gen_gameobjects_seed`, `gen_map_teleports_seed`, `gen_creatures_seed` and
`gen_creature_spawns_seed` (`src/tools/scripts/`, last at `ef5b0d1`) translated the 1999 configs into world
chain files `0003`, `0005`, `0007`, `0009` and `0010` by OVERWRITING them - which the append-only rule forbids
once a file is frozen. The chain is frozen (code-first, sect. above), world content now changes through
`world/data/` migrations and baselines written by `extract_world_seed.py`, so they had no safe use left. The
user left the call to the PM (2026-09-29: "Your choice"); copies are in
`working/reference/historical/scripts/`. Their translation rules (e.g. keeper facing, spot-mob display
remaps) stay recorded in the creatures-and-npcs, world-objects and tile-registry decisions that cite them.

## a service's schema gate asks the table, not a migration number (2026-09-16, recorded 2026-09-28)

Under code-first schema (Schemata, `dev-06-database-tooling`) the migration history no longer numbers
the structure - a database built from the models records none of the legacy migrations - so a gate like
`spell_shop_service::load`'s old `max(migration_history().version) < 118` would read 0 on a fresh
world.db and refuse to load tables that exist. A gate asks what it always meant: can the table be read
(`count()` returns -1 when the statement will not prepare). Its log line reports that observation, not
a schema verdict, because -1 conflates "no such table" with any other prepare failure. The gate stays
even though the world server, world.db's authority, should never reach it: nothing structurally
enforces that invariant, and a guard is not dead because today's call graph makes it unreachable.

## two clocks, and only one is ever persisted (server batch G2, 2026-09-28)

_Moved verbatim (condensed) from `world_runtime.cpp`'s file-scope comments by the 2026-09-28 short-comments
sweep._

Every timestamp `world_runtime.cpp` PERSISTS is whole Unix seconds (`shared/util/unix_time.h`); the only
millisecond wall clock left anywhere in the server is the in-memory item-effect cooldown
(`item-systems.md`'s effects-system rationale). The monotonic loop clock (`monotonic_seconds`, `now` in
every handler) is a different clock altogether and is never persisted - it is sampled once at the top of a
tick for the SIMULATION, and again per incoming request for that request's ARRIVAL time; the two readings
agree only on a tick that did no work, and the gap between them is exactly what the hitch warning
reports (`enter-game-handoff.md`'s `service_clients` rationale). An earlier `now_epoch_ms()` helper's
comment claimed "player.db stores ms", which was true of some columns and not others - the ambiguity the
2026-09-28 standards wave removed by settling on whole-second persistence everywhere.

## rationale filed from server code (2026-09-28)

_Moved verbatim from source comments by the 2026-09-28 short-comments sweep (server batch G1); the code keeps a one-line summary._

### delete_character, gamedata.db first (`src/loginserver/accounts.cpp`)

**Superseded 2026-09-29 (MySQL P5):** the delete is now ONE transaction across `hb_gamedata` and `hb_player` -
clear the ground item's owner and protection window, then delete the character; the cross-schema key X4 and the
player cascades remove position, items, spells and buy-backs, and any failure rolls all of it back. Plan:
`plans/mysql_transition.md` P5 ("C3 agreed"). The SQLite-era rationale below is history.

GAMEDATA.DB FIRST, IN ONE TRANSACTION (standards wave, 2026-09-16). The two databases are separate files,
so no single transaction spans the delete; the order is chosen so the failure left behind is the
harmless one. If this commits and the player.db delete below then fails, the character survives having
lost only its buy-back list and its claim on items it dropped. The reverse order could leave rows
naming a character that no longer exists - which the world's boot sweep would clean, but only at the
next boot. A gamedata.db that is not open refuses the whole delete.

### player.db authority / Schemata locking (`src/loginserver/app.cpp`)

player.db is the login server's OWN database - accounts and characters are created here - so it is
opened as an authority: schema_kind::player names the C++ models ensure_schema applies, and the
non-empty directory names the data migrations that follow.

The world server is an authority for this same file, and Schemata makes that safe rather than us: on
SQLite ensure_schema opens a BEGIN IMMEDIATE before it reads anything and re-checks the fingerprint
inside that lock, so a cold start of both processes at once cannot have the two of them computing the
same CREATE TABLE. The loser of the lock waits up to the Schemata busy timeout (5000 ms by default)
before raising lock_timeout, which player.db stays well inside because it is small and unseeded - the
seeded database, world.db, deliberately has only one authority (server/app.cpp says so at its opens).

### world server migration authority / Schemata, expanded (`src/server/app.cpp`)

THE WORLD SERVER IS THE MIGRATION AUTHORITY FOR ALL THREE DATABASES: every open below names a
schema_kind AND a non-empty data migrations directory, which together say 'apply this kind's
ensure_schema, then run the data migrations in here'. The C++ schema models are compiled into this
binary, so structure and server can no longer drift apart; the .sql files left are data only.

TWO AUTHORITIES FOR player.db, AND THE COLD-START RACE IS SCHEMATA'S TO LOSE, NOT OURS. The login
server opens player.db as an authority too (loginserver/app.cpp), so a cold start of the pair has both
processes creating one schema at once. schemata handles it: on SQLite ensure_schema opens a BEGIN
IMMEDIATE BEFORE it reads anything and re-checks the fingerprint inside that lock, so the second
process reads a schema that already exists rather than computing a duplicate CREATE TABLE; migrate()
takes the same one-transaction-is-also-the-mutual-exclusion route. This supersedes the old
'warm up single-threaded before starting the pair' workaround for schema creation.

WHAT IS LOAD-BEARING HERE IS THE WORK DISTRIBUTION, so do not change it casually: the loser of the
lock waits up to the schemata busy timeout (5000 ms by default) and then raises lock_timeout. That is
safe for player.db because player.db is the SMALL one - a handful of tables, no seed - and finishes far
inside the budget. world.db, which carries the 53k-row seed that could plausibly exceed it, has exactly
ONE authority: this process. Giving world.db a second authority means re-checking that timeout first.

THE DESTRUCTIVE OPT-IN APPLIES TO ALL THREE OPENS, because all three are databases this process is the
authority for. It is still only a request: the facade refuses it outside DEV.
