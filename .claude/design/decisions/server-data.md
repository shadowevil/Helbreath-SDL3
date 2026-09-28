# server data architecture (settled 2026-06-11; db roles corrected 2026-06-13)

_Split out of `.claude/design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._


**Three SQLite databases** (vendored amalgamation in `external/sqlite`, public domain). The roles
below reflect the 2026-06-13 correction that swapped the earlier `world.db`/`gamedata.db`
responsibilities:

| database | owner / writer | contents |
|---|---|---|
| `player.db` | loginserver (accounts), world server (characters + sub-tables) | durable player data: accounts, characters, and per-character/per-account sub-tables (position now; items/skills/stats later). Child tables carry `<parent>_id ... ON DELETE CASCADE`; ACID transactions make character saves atomic (kills dupe/corruption classes by construction) |
| `world.db` | edited rarely (admin/dev); servers read at boot | durable developer-authored static definitions: item store, NPC store, the **map registry** + spawn points, and the map-derived **game objects** (`gameobjects` table, seeded from a pipeline-generated migration derived from the analysis sidecars - see `world-objects.md`). Teleport tiles are not yet in `world.db` (the `.maptele.json` layer is unported) |
| `gamedata.db` | world server | live runtime world state: currently spawned NPCs, ground items, current server time â€” a cache/override layer over `world.db` definitions, **regenerated from `world.db` when absent** (safe to delete) |

- WAL mode; one writer per table domain; same-host multi-process access is safe.
- **Schema versioning from day one**: every db carries a stored schema version
  (`PRAGMA user_version`); idempotent migrations run at boot from versioned `.sql` files under
  `stage/server/db/<database>/` (see `enter-game-handoff.md` â€” inline C++ DDL
  retired).
- **Access layer (user spec)**: no raw SQL at call sites â€” a structured wrapper
  (`shared/db`) with explicit insert/update/remove/select methods taking field maps and
  condition structures; SQL is constructed internally with bound parameters (DDL lives in
  versioned `.sql` migration files under `stage/server/db/`, not in code).
- **Passwords**: industry-standard one-way hashing â€” PBKDF2-HMAC-SHA256 (high iteration
  count) with per-user salt + server-side pepper (pepper lives in config, separate from
  the db); Argon2id is the sanctioned upgrade path if we ever vendor it. Wire format
  stays 1999-compatible (plaintext in the packet); storage never is.
- **Password verification cost (2026-06-12)**: the hash's slowness must come from its
  iteration count, never from build flavor â€” `password.cpp` compiles optimized in every
  configuration (per-file overrides in `shared.vcxproj`; debug runtime library unchanged),
  and the PBKDF2 loop reuses precomputed HMAC pad states (bit-identical output, gated by
  the startup self-test). Because the protocol re-authenticates statelessly on every
  request, the login server keeps an in-memory verification cache (account id -> cheap
  salted+peppered proof, established only by a successful full verify, constant-time
  compared, erased on password change, never persisted) so only the first login per
  server process pays the full cost.
- **No artificial connection delays (user directive, 2026-06-12)**: connection stages
  advance the moment the real event lands (socket established, response received); the
  shared timing constants (`shared/net/timing.h`) are real timeouts only â€” the request and
  interserver-request timeouts and the world preload-claim window â€” never staged delays.
  Players feel genuine network and server time, nothing staged.
- **Configuration = JSON** (`<app>.json` in each server's working directory): bind
  address, port(s), database paths, limits; `//` comments allowed (nlohmann
  ignore_comments); servers self-provision a default config on first boot.
- Server tick architecture + GM/admin design: discussed soon, not yet decided. Direction
  (user): stay close to the original's cadence but fix its "time-steppy" feel; ~20 TPS
  (Minecraft-like) is the working reference point.
