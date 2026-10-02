# enter-game handoff, db roles, and map pipeline (2026-06-13)

_Split out of `.claude/design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._


The character enter-game feature (login -> world handoff) drives these decisions and the
first implementation slice. Where they revise earlier sections, they supersede them.

**DB roles (settled here, 2026-06-13).** This enter-game work finalized the three-database
roles - `player.db` (durable player data: accounts, characters, sub-tables), `world.db`
(developer-authored static definitions + the map registry), `gamedata.db` (live runtime state,
regenerable). The canonical table is in `server-data.md` (it already
incorporates this correction). Key rule retained here: every `player.db` child table carries
`<parent>_id ... ON DELETE CASCADE`.

**Schema as versioned `.sql` files (user directive).** All schema (and required seed data)
lives in versioned `.sql` files under `stage/server/db/<database>/` (e.g. `0001_accounts.sql`).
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
`src/tools/scripts/map_convert_verify.ps1`. `default.amd` (170x170) is the first map
converted -> `stage/shared/maps/default.map` (283 KB -> 14.2 KB, ~95% smaller, now HBM1 v2 - see
`tile-registry.md`); the remaining 78 maps are added one at a time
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
BUILT; see `tile-registry.md`, H1-H3); (2) a player-sprite
layer-offset in the shared entity compositor at certain stand frames (a rendering/asset detail
surfaced on the in-world screen - the test screen validates general player rendering); (3)
save-on-logout position writeback - DONE (see `world-objects/movement-and-pathfinding.md`);
duplicate-login
enforcement - still open; (4) login<->world channel auth hardening (shared secret) - still open.

## login -> world link: asynchronous, coarse reconnect (2026-09-17, recorded 2026-09-28)

The login server never blocks its serve loop on the world server: presence and enter-game preload
are asynchronous request/reply pairs correlated by the `query_id`/`ticket` the wire already echoes,
and the connect is non-blocking. Since 2026-09-30 (HB-0155) the loop waits on its sockets
(`socket_wait_set`, WSAPoll) for at most the 50 ms interval, so a request or a world reply is handled on arrival
instead of at the next tick: grant latency after the world answers fell from ~45 ms to ~2 ms. A failed connect is retried no sooner than every 2 s
(`world_link::reconnect_interval_seconds`), deliberately coarse: the link is only dialled because a
client request needs it, so one request's reply window buys two or three attempts rather than one per
50 ms tick - which, against a refused port, would print a winsock error line twenty times a second for
as long as the request waited. Measurements and the stalls this replaced: `dev-changelog.md`, branch
`dev-06-database-tooling`.

**A retried connect failure is a warning; a link down past the bound is an error** (HB-0281, user 2026-10-01:
"a refused first connection that the login server retries anyway shouldn't be logged as an error"). A socket
cannot know whether its owner retries, so `tcp_socket` no longer decides the level alone: it records the reason
(`connect_failure()`, read from `SO_ERROR`, e.g. `connect failed: connection refused (winsock error 10061)`) and its
owner picks who reports it (`connect_failure_report`). `log_error` is the default - the socket logs at error, for
an owner that logs nothing itself (both client callers today); `caller` keeps the socket silent, and the world link
uses it. `link_outage` (`world_link.h`) rations the link's lines: the first failure of an outage is ONE warning,
later failures are silent, a link still down `world_link::link_down_error_after_seconds` = 12 s after that first
failure (connect settle 5 + hello answer 5 + reconnect interval 2: one whole attempt and the wait before the next)
is ONE error, logged at the first failed attempt at or past the bound, and the link being verified again is ONE
info line with the downtime. The retry timing and the boot order are unchanged. Why it mattered: under load the
Debug world server listens 2.7-4.4 s after the login server does, so the login server's first dial is refused and
the verify scripts, which fail on any `[ERROR]` line, failed on a healthy pair. `self_test_async_world_requests`
pins the ration.

The stall this replaced (server batch G4, 2026-09-28): the synchronous link blocked the login loop for 4.03 s behind ONE character delete. `world_link::poll` now advances a background connect and routes replies, while callers (`service_enter_game_requests` / `service_delete_requests`) hold their own deadlines. `pending_replies` is socket-free, and `accept_reply` only applies to a still-registered key with `take()` single-use, so a stale or duplicate reply cannot match; `self_test_async_world_requests` drives the races that only exist since the loop stopped blocking.

## the world server's message router (BUILT; restructured 2026-09-28)

`world_runtime::service_clients` routes each inbound game message in four ordered steps, and the order is
the design. Moved from source comments by the 2026-09-28 short-comments sweep, which turned the in-world
branches into a `switch` on `message_id` (`dispatch_entered_message`).

1. **The inter-server block never arrives on a game socket.** A client sending a preload or a presence
   query is forging the login server's half of the protocol: it is refused before any branch can interpret
   it, and never answered. The connection stays open - dropping it would be a new behaviour for a message
   that simply has no meaning here.
2. **`cache_sync_request` is answered in either state.** It is the world-enter cache phase - the client's
   hash validation for the in-world resources (loc_item / effect / map / creature). It is stateless, so it
   is allowed before OR after entry: the client primes its cache during the loading screen, before the
   first inventory snapshot.
3. **Entered sessions** reach the per-message handlers. Two of them record incidents:
   - `stance_change_request`: until it existed the pose was client-local and the server could only infer it
     from a swing, so a player who drew and then stood still stayed in a peace pose on every other screen.
   - `facing_change_request`: facing only ever reached observers as a field on `entity_moved`, so a turn in
     place (right-hold to face the cursor) went nowhere and other clients kept drawing the player facing the
     way they last walked.
   - `resurrect_answer` is NOT gated on `dead` in the router: the handler re-checks everything, because a
     player who revived by their own hand while the prompt was up gave an answer that stopped applying,
     not a forged one, and the two need different treatment.
   - `debug_kill_request` (debug builds only, both sides) exists so anything gated on death can be reached;
     only an entered, living session may ask - a corpse asking to die again is ignored.
4. **Pre-entry accepts only a valid world-enter**; anything else is ignored. `enter_request_received` is set
   by the id-peek the moment the message is seen in the batch, and a malformed body does not un-set it:
   receipt alone retires the fixed deadline, and whether entry succeeds is `handle_world_enter`'s business.
   On success the entry snapshot follows (`send_entry_snapshot`):
   - **the spell book**, as one `spell_learned` per known spell. This closes a hole in the frozen contract
     (`plans/spells.md` 4.32), which had no "here is your book" message: the spells cache says what spells
     EXIST, and nothing said which ones this character knows, so the book could not gate a row and the
     client could not arm a cast. Reusing `spell_learned` keeps the contract frozen - each line still means
     "you have this spell". It does not break 4.17 (never revokes): a spell whose `required_int` is no longer
     met is still sent and greyed by the client from its own INT; castability stays derived, never stored or
     transmitted.
   - **the sky as it stands**: the world clock plus this map's weather, so the newcomer's first frame is
     already under the right light and rain; the phase durations ride along so the client paces its own
     advance from the first frame instead of waiting for the first periodic push.

## handle_world_enter and service_clients: further rationale (server batch G2, 2026-09-28)

_Moved verbatim (condensed) from `world_runtime.cpp` comments by the 2026-09-28 short-comments sweep._

- **A no-free-tile refusal answers `server_error`, not a dedicated code.** No existing wire result value
  means "the tile is taken" (adding one is a wire change, out of scope for this pass), so `handle_world_enter`
  refuses with `server_error` - the value an internal fault already uses, and this genuinely is one: the
  world has nowhere left to put this character right now.
- **Nobody enters dead: a death state is never persisted** (`save_player` writes the revived state on
  logout), but as insurance against a crash between death and save, a loaded HP of 0 auto-revives to full -
  so a player who died and dropped is always alive again at their next login.
- **The player-entered log line prints current/maximum, in that order, and says so.** It used to print
  `hp {} mp {} sp {}` while actually printing the MAXIMA, which produced one confident wrong reading of a
  live session's mana (2026-09-06). The label now matches what is printed.
- **`service_clients`' hitch report exists because `tick_now` is sampled at the top of the loop, before the
  simulation tick, cache recheck, and pending-cast/teleport resolvers run** - so on a tick that does real
  work it is stale by the time a request is dispatched, and every gate asking "how long since the last
  one?" measured against it, making requests on a slow tick look like they arrived at the START of the
  stall. This was not a rounding error: a 5-second periodic stall was refusing a normally-walking player's
  steps as `too_fast` with real gaps of 363-588 ms against a 180 ms floor (user report, 2026-09-08), because
  both timestamps in that subtraction came from the tick and only one of them was actually late. The
  simulation still runs on the tick's own stamp (a fixed-step sim must), but a REQUEST is now timed by when
  it was serviced - measured per message, not once per drain, so two requests drained together after a
  stall no longer share a timestamp.
- **The pre-entry deadline is peeked before it is checked, not after.** A `world_enter_request` that arrives
  in the same tick the fixed deadline trips must still count as received; checking the deadline first would
  drop a connection whose request genuinely made it in time. No other message in the batch retires the
  deadline - only this one.
- **A nameless pre-entry close is deliberate, for now.** `tcp_socket` exposes no remote-address accessor
  (checked - nothing in the codebase logs a peer's IP at any layer), so there is nothing truer to print than
  the session count. Queued for the networking split
  (`.claude/design/plans/network-dual-connection.md` 3.11) rather than fixed here - the session count is
  fine for now (PM ruling, 2026-09-15).

## rationale filed from server code (2026-09-28)

_Moved verbatim from source comments by the 2026-09-28 short-comments sweep (server batch G1); the code keeps a one-line summary._

### self_test_async_world_requests intro (`src/loginserver/app.cpp`)

The races the asynchronous world link has to survive, driven with no socket and no world server: the
correlation store (world_link.h's pending_replies) plus the two pure rules the pending service leans on -
the reply deadline's boundary, and 'which client asked for this'. None of these races existed under the
old blocking round-trip (exactly one request outstanding, matched exactly one reply); they are new state
that only exists because the loop no longer waits, so the assertion has to be made here.
