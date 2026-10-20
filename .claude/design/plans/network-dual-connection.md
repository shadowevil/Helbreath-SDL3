# World traffic on two connections - plan (queued; the branch number is no longer 06)

**Status: QUEUED - no code written.** The user decided the shape on 2026-09-15 and queued it as a branch of
its own, to be opened when they call for it. It was to be `dev-06-network`; the user gave 06 to database
tooling the same day (`dev-06-database-tooling`), so this work keeps its plan and waits for a later number.
A draft contract is in sect. 3, not yet agreed with the user. Sort by the code, not by this line
(`.claude/docs/documentation_standards.md` sect. 7).

Read this before changing how the world server and client exchange messages, or before opening
that later branch. How the transport is measured is `.claude/docs/performance_measurement/server-latency-load-probe.md` (the second
instrument, `load_probe`).

## 1. Why, and why only this much

Measured 2026-09-15 with `load_probe` against a Release world server on the dev laptop:

- **TCP is not the bottleneck.** After the world loop's timer fix, an idle crowd of 1000 bots answered
  the clock probe at p50 2.5 ms. What saturates the server is broadcast fan-out: a crowd walking together
  climbs with the square of its size (25 -> 100 bots: 13x the messages; 100 -> 250: 6x), and one core runs
  out between 250 and 500 walking players (250: p99 6.5 ms at 92% of a core; 500: p99 454 ms at 99%).
- **So no transport rewrite.** UDP, QUIC or a reliable-UDP library would not move that wall. A comparison
  with another Helbreath remake on ENet (2026-09-15) found it sends every message reliable and ordered, so it
  uses none of UDP's latency tools either.
- **The one upside worth taking** is per-connection loss recovery: each TCP connection resends on its own,
  so with game state and background traffic on separate connections a lost chat line or cache bundle can no
  longer freeze movement while it is resent. It helps only when packets are lost (Wi-Fi, mobile); on a
  clean link it changes nothing, and within one connection a loss still stalls what follows it.

## 2. The decided shape (user, 2026-09-15)

1. **Two TCP connections per player to the WORLD server.** Login traffic is untouched.
   - `play` - game state whose timing a player feels: movement, combat, confirms and rejects, entity
     streams, spells, statuses, hp.
   - `background` - everything else: cache sync bundles (up to `max_payload_size`, 48 KB), chat,
     clock and weather, bulk and snapshot traffic that is not timing-critical.
2. **One packet sorter.** Game code hands every outgoing message to the session's sorter; no call site
   ever chooses a socket. The sorter reads the message's type and queues it on that channel's connection.
3. **A one-byte channel category on every frame.** It lives in the frame header's reserved flags byte
   (`connection.h`: `u16 payload_size | u8 protocol_version | u8 flags`), so frames grow by zero bytes.
   `0` = play, `1` = background, room for 256. `message_id` stays u16 - it is a different thing (93 message
   types today, values up to 0x0102).
4. **One classification table** - message_id -> channel - in `src/shared/net`, shared by client, server
   and tools. It is exhaustive over the enum: an unclassified message fails a check, never falls back to a
   default. Adding a message means classifying it there and nowhere else.
5. **Receive is the same funnel reversed.** The channel byte is checked before the payload is parsed: it
   must equal the connection the frame arrived on and the table's channel for its message_id, or the session
   is dropped. Frames from both connections then merge into the existing dispatcher unchanged.

## 3. The contract - DRAFT, not yet agreed with the user

From a planning review on 2026-09-15 (read only; nothing edited, built or run). It is agreed with the user before
the client and server agents write anything (the packet contract rule, `.claude/docs/team_workflow/4-coordination-pairs.md`). Line
numbers were taken while `world_runtime.cpp` held uncommitted edits, so this section cites names, not lines;
re-measure when that branch opens.

### 3.1 Frame and channel byte

| offset | size | field | change |
|---|---|---|---|
| 0 | u16 LE | payload_size (cap 48 KB) | unchanged |
| 2 | u8 | protocol_version | 1 -> **2** |
| 3 | u8 | **channel_id** (was flags, written 0 and never read) | new meaning, same size |
| 4 | u16 LE | message_id (payload bytes 0-1) | unchanged |

- Every world message already writes its u16 `message_id` first; the id-less `payload_writer()` only builds cache
  blobs that travel inside a message. So no frame lacks a type.
- `shared/net/message.h`: `using channel_id = std::uint8_t;`, `channel_play = 0`, `channel_background = 1`,
  `world_channel_count = 2`. `frame_flags_none` goes.
- **Why version 2:** byte 3 changes meaning and `world_enter_response` grows, so a version-1 client is refused at
  its first frame with a logged reason instead of entering and timing out 10 s later. Login and the inter-server
  link share the constant and ship in the same build; they stay on channel 0.
- **`delivery_class` is retired**, not derived: nothing reads it, and a per-message tag could disagree with the
  table. `message::channel` is filled on receive only (for the journal). Needs a decisions-ledger entry.

### 3.2 The classification table

- New header-only `src/shared/net/message_routes.h`: `route_of(message_id) -> std::optional<message_route>`
  where a route is `{ link mask (login / world / interserver), world channel, direction }`.
- One `switch` with a `case` per enumerator and **no `default`**; `nullopt` only for values outside the enum.
  Compile-time exhaustiveness through `#pragma warning(error: 4062)` around the function (the project builds
  `/W4` without warnings-as-errors). **Acceptance: delete one case and see the build fail.**
- `nullopt` is never a channel: on send the sorter fails; on receive the session drops.
- `self_test_message_routes()` (DEF_CLAUDE_TESTING, worldserver `--self-test`) walks all u16 values and pins
  0x00BA as unrouted, `move_request` play, `cache_update` background, `cache_sync_request` on login + world.

### 3.3 The message table

80 world ids (78 today plus the two bind messages); **10 background, 70 play**.

- **background:** `background_bind_request` (new, 0x0072), `background_bind_response` (new, 0x0073),
  `cache_sync_request`, `cache_sync_response`, `cache_update`, `chat_send_request`, `chat_message`,
  `chat_rejected`, `world_clock`, and `map_weather` - the last only if the weather fix in 3.4 D4 lands with it.
- **play:** everything else - entry, movement, combat, entity / object / ground-item / field streams, warps,
  inventory and equip, spells, statuses, vitals, stats and experience, NPC dialogue, shops, death and
  resurrection, the debug kill.
- **Kept on play on purpose:** `server_time_request/response` (it is the ping the player sees and
  `load_probe`'s probe - on background it would time the wrong socket); `inventory_update` (the answer to
  pickup, equip, use and shop requests); `spell_learned` and `spell_scan_result`; every `npc_*` and `shop_*`.
- `cache_sync_request/response` are the one pair on two links: channel 0 on the login link, background on the
  world link.

### 3.4 Ordering dependencies

**Must share a channel (all play unless noted):**
- D1 `entity_appeared` before any moved / stopped / vanished / facing / equipment / hp / attack / spell message
  for that id (the client ignores unknown ids); D2 statuses right after appeared.
- D3 `world_warp` before the new map's streams, and move confirm/reject discarded during the fade.
- D7 `inventory_update` after pickup / drop / equip / use; pickup and drop after the step before them.
- D8 `shop_open_request` only after `npc_interact_request` is processed; `shop_state` with `inventory_update`.
- D9 death before `resurrect_offer`; D10 the cast sequence (arm, begin or notice, release, resolved, hit or
  cancelled); D11 `spell_learned` before an arm of it; D12 stats and experience with hp and vitals.
- D15 `background_bind_response` before `cache_sync_response`, and D16 `cache_update` after an older
  `cache_sync_response` for the same resource - both background.

**Made robust instead of shared:**
- **D4 `map_weather` after `world_warp`.** The client drops weather whose map name is not the current one, and
  the name only changes at the fade midpoint - **so arrival weather sent with a warp is dropped today (an
  existing bug).** Fix: keep the latest levels per map name and apply them in `apply_warp` / `apply_spawn`.
- **D5 `world_clock`** needs the entered phase; **D6 `cache_sync_response` before `inventory_update` and the
  entity streams** (a missed item definition draws a placeholder) - both fixed by the client buffering every
  non-handshake message until the cache is applied, then replaying it (4.2).
- D13 say chat needs the speaker known - an early line ages out harmlessly; D14 nothing background before
  `world_enter_response` - held server-side by construction; D17 brand-new content ids before their
  `cache_update` - development-time only, no regression.

### 3.5 Second-connection handshake

| message | payload | size |
|---|---|---|
| `world_enter_request` | unchanged | 44 B |
| `world_enter_response` | existing + `char[32] background_token` after `damage_allowed` (zeroed unless ok) | +32 B |
| `background_bind_request` 0x0072 | u16 id + `char[10]` character + `char[32]` token, on channel 1 | 44 B |
| `background_bind_response` 0x0073 | u16 id + u8 result: `ok = 0`, `bad_token = 1`, `server_error = 2` | 3 B |

- Token: 32 hex characters from `hb::shared::password::generate_salt_hex()` minted in `handle_world_enter`,
  single use, and the bind must also match the session's character name.
- Same game port; the first frame's channel byte and id decide a socket's role.
- `shared/net/timing.h`: `background_bind_timeout_seconds = 10.0` (both sides; expiry drops the session through
  normal teardown) and `unbound_link_timeout_seconds = 5.0` for an accepted socket's first frame - **today a
  socket that never enters has no timeout at all.**
- **A drop on either connection drops both** and tears the session down.
- Nothing in-world is accepted before the bind; the client enters only after the bind ack and the applied
  cache. A wrong channel or unknown id drops the session - it is no longer ignored.

### 3.6 Server

1. `client_session::conn` becomes `packet_sorter link` (an array of optional connections per channel) with
   `queue`, `pump` (merged and validated), `flush`, `attach`, `is_attached`, `close`.
2. `accept_clients` feeds a new `m_unbound_links`; `service_unbound_links` routes each by its first frame -
   `world_enter_request` on 0 creates the session, `background_bind_request` on 1 attaches by token, anything
   else closes. Frames reassembled behind an accepted first frame are dispatched in order, not dropped; a bad
   token closes only that socket, so a guess cannot disconnect a real player.
3. Background messages queued before the bind wait in a backlog capped at `4 * max_payload_size`; overflow fails
   the sorter. The ack goes out first, then the backlog.
4. All ~70 `conn.queue_message` sites become `link.queue`; no call site names a channel. Broadcasts keep their
   shape - one message type per broadcast, so every observer gets it on the same channel.
5. **Polling cost:** each 2 ms pass does at least one `recv()` per socket, so a second socket doubles the
   syscalls (at 500 players, up to 500k a second). Ship with both pumped every pass and measure; fallback is
   pumping background every 5th pass; the real fix is readiness polling (one `WSAPoll` a pass), a separate change.

### 3.7 Client

- `world_connection` wraps the sorter; `begin_background()` connects channel 1 to the same endpoint; the
  journal's `net.packet` rows gain a `channel` field.
- Entry becomes `connecting -> binding -> entered`: the ok enter response stores the spawn, opens background,
  sends bind then cache request; the bind ack plus the applied cache call `apply_spawn` and replay the entry
  buffer. The clock probe waits for the entered phase.
- The D4 weather fix; the agent bridge needs no code change (its socket is its own).

### 3.8 Tools and tests

- `handoff_probe`: bind after spawn and expect `BACKGROUND BOUND`, then cache sync on background; negative modes
  `token_reuse`, `wrong_channel_message`, `wrong_frame_byte`, `no_bind`. `handoff_verify.ps1` asserts them and
  runs ~60 s to fit the timeout case.
- `load_probe`: bots bind background; probes and steps stay on play so results compare with today's; new
  `--cache-flood-interval` and `--background-stall` modes. `load_measure.ps1` passes them through.
- Self-tests: the route table, frame-header validation as a pure function, token bind and expiry, the backlog cap.
- Compare against today's build at 1, 100 and 500 bots in Debug and Release; under flood and stall, play
  `step_p99` must not move. In game: enter, walk, fight, cast, chat, warp (weather now right on arrival), die and
  resurrect, shop, drop and pick up, a `cache_update`.
- **Loopback never loses packets**, so the headline claim - a lost background packet does not stall movement -
  needs loss injection below the application (the packet-loss test in sect. 4). The flood and stall modes show
  socket independence, not retransmission.

### 3.9 Risks

1. A wrong classification is a hard disconnect - loud on purpose; the test agent exercises every feature.
2. The entry-order change could show placeholder items - test with the client cache deleted.
3. **Outbound buffers are uncapped today**: a client that stops reading while repeating `cache_sync_request`
   grows server memory 48 KB a request. Ship a per-connection outbound cap and one cache sync per session with
   the change.
4. Version 2 locks out old clients and tools, intentionally.
5. The split fixes head-of-line blocking, not bandwidth; C4062 counts only once seen failing.

### 3.10 Phasing

- **Phase 0 (PM):** agree this section with the user; ledger entry retiring `delivery_class`; clean tree; backup.
- **Wave A (server, `src/shared/net`):** message / protocol / connection / timing, the new routes and sorter
  files, `shared.vcxproj`. PM builds.
- **Wave B, concurrent:** server - `world_runtime` and its self-test; client - `world_connection`,
  `in_game_screen`; PM - `handoff_probe`, `load_probe`, both scripts, `agent_bridge_playbook.md`, docs.
- PM builds, runs `handoff_verify.ps1`, dispatches test; commit only once both sides are verified.

### 3.11 Found while reading (not this branch's work unless chosen)

- The arrival-weather bug (D4) and the missing timeout for sockets that never enter (3.5).
- `protocol.h` says "16 KB payload" where the cap is 48 KB.
- A connection lost after entry is silent on the client - the world just freezes; a "connection lost" return to
  the menu wants a follow-up (and a lang string).
- `recall_request` had a server handler and no client sender; it was retired on `dev-05-magic-shop`
  (2026-09-15) and 0x00B5 is permanently dead, so the message table above counts one id fewer.
- The world server's pre-entry timeout warning cannot name the peer: nothing in `tcp_socket` exposes a remote
  address, so no network log line anywhere prints one.

## 4. The rest of the network queue

Found by the same measurements; not decided, listed so they are not lost:

- **Crowd scaling, the real wall:** batch movement per viewer per tick; review the entity interest radius;
  read only sockets that have data; take networking off the game thread.
- **Idle connections now cost a core.** The timer fix made the 2 ms network poll really run 500 times a second,
  and every pass reads every socket, so idle world CPU with 1000 connected bots rose from 46% to 80% of a core
  (Release, 2026-09-15; 100 idle bots 1.7% -> 5.1%). Readiness-based reads (one `WSAPoll` a pass) are the fix,
  and the second connection in sect. 3 doubles the cost until they land.
- **DONE 2026-09-29 (user: "Thread it"):** the client's world connection runs on its own network thread
  (`world_connection`, `select()` on the socket plus a loopback wake socket), and the probe is stamped there;
  Debug localhost ping p50 17 ms -> 1.4 ms. Login/char-select traffic (`server_request`) stays one-shot. The
  original finding follows.
- **The CLIENT reads its socket once per rendered frame, which floors the ping it shows.** `in_game_screen::
  poll_network` queues the clock probe and pumps in the same call (`in_game_screen.cpp:10992`), so the reply can
  only be read on the NEXT frame's pump: the Settings System tab reads about one frame plus the real latency -
  ~16 ms with vsync at 60 Hz, which is what the user sees, while the wire itself measures 1.25 ms p50 (Release,
  load_probe, after the timer fix) and the server answers `server_time_request` the moment it arrives
  (`world_runtime.cpp:1103`). Taking the client's socket reads off the render loop is the fix; until then the
  displayed ping is a frame-quantised figure, and turning vsync off should visibly drop it (user, 2026-09-15).
- **Maps simulated on a thread pool, and only when there is something to do** (user direction, 2026-09-15).
  Today the world server runs every map and all networking on ONE thread (the only other thread compresses chat
  logs, `chat_log.cpp`), so one core is the ceiling for every player online. The decided shape:
  - a map is the unit that owns its simulation, and a worker pool sized to the cores runs map updates - not one
    OS thread per map (world.db has 79 maps);
  - a map is scheduled only when it has work: a player is on it, its NPCs are due on a schedule (respawns,
    timed events), or something wakes it on demand. An empty map with nothing due costs nothing.
  - Dormancy is per NPC, not per map. Since 2026-09-30 (HB-0248) `tick_npcs` walks an awake list and
    per-map rosters keyed by map id exist (`creature_activity`), so an empty map already costs no creature
    work; before that it walked every NPC of every map each tick.
  - To design: handing a player across map owners on a warp, chat and faction broadcasts that cross maps, the
    world clock and weather, content cache pushes, what a scheduled wake looks like, and which thread reads and
    writes the databases.
- **Take persistence off the game thread.** `save_all_players` runs inside the world loop on the periodic save
  (`world_runtime.cpp`, after `service_clients`); at thousands of players that is a stall on every save.
- **Measure before sizing any of it (the 10k question, user, 2026-09-15).** Per-phase timers in the world loop -
  socket reads, dispatch and simulation, per-viewer message building, flush, saves - in Release at 250 walking,
  to show how much of that 92% core a network thread would actually remove. Then a SPREAD scenario in
  `load_probe` - bots in groups on separate maps, only part of them walking - since total players matter far
  less than players in view of each other, and a spread bot receives a fraction of a crowd bot's messages, so
  the tool can go well past its 1000-bot crowd limit.
- **The interest radius is a scaling lever.** `aoi_radius_tiles` is 20 (a 41x41 square, `world_runtime.cpp`);
  movement fan-out grows with the players inside it, so any tightening must still cover the widest window the
  client supports.
- **A packet-loss test.** Per-connection recovery can only be shown with loss injected below the
  application (the kernel does TCP's resends) - that needs a tool such as clumsy / WinDivert, a download the
  user has to approve. The ENet project is a natural second subject for the same test.
- **`load_probe` at 1000 walking bots saturates itself** (a 60 ms mean pass while decoding ~250k messages a
  second in Debug), so walking numbers above 500 bots are not trustworthy until its message handling is
  lighter. Its occupancy grid also overcounted by ~9% at 1000.
- **A recurring world-loop stall, now seen directly:** a test run on 2026-09-15 found 94 `world: tick hitch`
  warnings in the dev world log, 50-90 ms each and almost all of it `cache recheck`, every 5-20 s, with no
  client connected. It is the likeliest source of the 59 ms p99 below. Find what the recheck does per tick.
- **A possible once-a-minute stall:** the 250-bot idle run showed a 59 ms p99 that 500 bots did not.
  Unconfirmed guess: the periodic `save_all_players`, which runs inside the world loop after
  `service_clients` and so never trips the tick-hitch warning.
- **Client follow-up from the tile-stacking fix:** `world_runtime::revive_player_in_place` nudges a player
  off an occupied death tile with a same-map `world_warp`, which may show a reload blink; a lighter
  reposition message may be wanted.
