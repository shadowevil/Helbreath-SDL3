# enter-game handoff, db roles, and map pipeline (2026-06-13)

_Split out of `docs/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves._


The character enter-game feature (login -> world handoff) drives these decisions and the
first implementation slice. Where they revise earlier sections, they supersede them.

**DB roles (settled here, 2026-06-13).** This enter-game work finalized the three-database
roles - `player.db` (durable player data: accounts, characters, sub-tables), `world.db`
(developer-authored static definitions + the map registry), `gamedata.db` (live runtime state,
regenerable). The canonical table is in *server data architecture* above (it already
incorporates this correction). Key rule retained here: every `player.db` child table carries
`<parent>_id ... ON DELETE CASCADE`.

**Schema as versioned `.sql` files (user directive).** All schema (and required seed data)
lives in versioned `.sql` files under `assets/server/db/<database>/` (e.g. `0001_accounts.sql`).
The migration runner applies every file whose version exceeds the database's stored version,
each in a transaction, stamping the version after. Inline C++ DDL is retired. Publishing
condenses the chain into a minimal seed set (that tooling is deferred).

**Map registry in world.db (user directive).** Every map is registered in `world.db` with an
internal name and an **active/inactive flag** (admin-togglable; the world server loads and
admits players only to active maps). Initial spawn points live in their **own table** keyed
by map id (a map may carry several indexed points, like the original). Map entry-requirement
data (level gates, etc.) is deferred.

**Character spawn position.** Stored per-character in a `player.db` `character_position`
sub-table (map internal name + x/y + direction). A freshly created character stores a
sentinel position meaning "use the map's initial point", resolved by the world server at
entry (mirrors the original's loc x/y == -1, and fixes its broken fresh-character
default-map case).

**Enter-game handoff = server-to-server pre-validation (user choice).** The client asks the
login server to enter as a chosen character; login verifies credentials AND that the account
owns the character, then asks the world server over a dedicated internal channel to
**preload** that character with a single-use ticket. The world server resolves + validates
the spawn tile against the loaded map, reserves a slot, and replies accept/reject; the login
server relays one clean result to the client (world endpoint + ticket, or a generic "unable
to enter" code). The client then disconnects from login, connects to the world server, and
presents the ticket. Orphaned reservations are reclaimed by a pending-entry TTL (~30s) swept
on the world tick; an explicit cancel frees them immediately on early client drop. The login
server applies its own timeout while waiting on the world server. The world server is
authoritative for the spawn decision.

**Map pipeline - first slice BUILT.** The compiled `.map` format ("HBM1") is implemented: a
shared reader + map repository in `shared/`, and a general `.amd -> .map` converter in
`assetc` (`assetc map <input.amd> <internal_name> <output.map>`). The converter bakes the
attribute byte into named flags (blocked / farm, plus **water** derived from the floor-id
rule - the magic number now lives only in the converter), drops the object plane and teleport
bit into JSON sidecars (`<name>.mapobj.json`, `<name>.maptele.json`), records a provenance
section, and stores every section deflate-compressed via a shared `compression` wrapper over
the vendored stb zlib (zero new deps; compiled with internal linkage so it never clashes with
the client/assetc stb implementations). The header carries an FNV-1a-64 content hash over the
raw planes (for join-time cache verification). Identity is the in-file internal name; the
repository indexes name -> file and treats a duplicate name as fatal; out-of-bounds tiles read
as blocked. The converter self-verifies a full round-trip against the source, gated by
`projects/tools/scripts/map_convert_verify.ps1`. `default.amd` (170x170) is the first map
converted -> `assets/shared/maps/default.map` (283 KB -> 14.2 KB, ~95% smaller, now HBM1 v2 - see
*map tile registry + single tile_id encoding*); the remaining 78 maps are added one at a time
later (the code is general, only default is exercised now). The
earlier "mapinfo.json sidecar" idea was dropped (identity is in the header; spawn points are
authored as world.db seed data).

**Enter-game - BUILT end to end (2026-06-13).** Every phase of the hand-off is implemented
and covered by automated tests: a per-phase script each (map convert/round-trip, .sql
migrations, world boot + spawn validation, world self-test of the reservation logic) plus a
full integration test (`handoff_verify.ps1`) and a client end-to-end test
(`client_enter_verify.ps1`) that drives the real client through account create -> login ->
character create -> enter-game -> world preload/validate/reserve -> client connects to the
world -> single-use ticket claimed -> player spawned at the validated tile, ending with a
screenshot. The character-select Start button drives it; on success the client drops the
login connection, opens a persistent world connection, claims the ticket, and lands on a
minimal in-world screen that renders the spawned character as a real shared entity (via
entity_renderer, NOT the UI doll) centered in the view. The login server's link to the world
is synchronous for now (enter-game is rare and the world is co-located); the async path is
the seam if worlds move off-box.

Known follow-ups, separate from the enter-game logic: (1) full map-tile rendering - DONE (now
BUILT; see *map tile registry + single tile_id encoding*, H1-H3); (2) a player-sprite
layer-offset in the shared entity compositor at certain stand frames (a rendering/asset detail
surfaced on the in-world screen - the test screen validates general player rendering); (3)
save-on-logout position writeback - DONE (see *player position persistence*); duplicate-login
enforcement - still open; (4) login<->world channel auth hardening (shared secret) - still open.
