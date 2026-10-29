# 0009 - the world server accepts unlimited unauthenticated sessions, and answers them

> **Status (2026-10-29, HB-0773 sweep): OPEN (unverified) - the login server caps connections (`max_connections`), and HB-0573 caps the refusal log line; no cap on unauthenticated world-server sessions was found in `src/server`.**

Logged 2026-09-04, found by the server-side review of player-to-player streaming
(`.claude/design/plans/completed/player_interaction.md`, section G) and verified independently by the PM before
filing. Not a chat bug, not a PvP bug - a session-lifecycle bug, which is why it is here rather than
in either plan.

Nothing about this is exploitable by a player in normal play. It matters because DEV is the only
environment stood up today, and every additional pre-authentication message type makes it more
expensive to retrofit a fix later.

## what happens

A peer that has authenticated nothing can:

1. **hold unlimited concurrent sessions** on the world server's game port;
2. **make the server do work and allocate memory** for it, by asking for cache data; and
3. **never read the replies**, so the outbound queue grows without bound.

None of the three has a limit today. Each one alone is minor; together they are a memory-exhaustion
path that costs the peer almost nothing.

## what should happen instead

A session that has not entered the world should be cheap, capped and short-lived: a limit on total
accepted sessions, a limit on sessions per remote address, an idle deadline that closes a session
which has not entered, and a bound on the outbound queue so a peer that stops reading is dropped
rather than buffered forever.

## where it lives

**1. The accept path has no cap.** `world_runtime::accept_clients`
(`src/server/world_runtime.cpp:420-432`) pushes every accepted socket onto `m_clients`
unconditionally:

    m_clients.push_back(client_session{connection(std::move(incoming)), false, 0, 0, ...});

The only limit in the loop is `max_accepts_per_tick = 8` (`:36`), which is a **rate** limit per tick,
not a total. At a 2 ms poll that is still ~4000 accepted sessions per second.

**`m_max_players` does not guard this.** It is consulted in exactly one place -
`world_runtime.cpp:319`, inside the preload handler on the LOGIN-link path - where it gates the
reservation, not the socket:

    if (m_pending.size() + population() >= m_max_players)

`population()` (`:259-267`) counts only sessions with `entered == true`. So the world-full check
cannot see a single unauthenticated session, by construction.

**2. Cache requests are answered before the authentication check.** In `service_clients`
(`src/server/world_runtime.cpp:684-694`), `cache_sync_request` is handled ABOVE the
`if (client->entered)` branch:

    if (id == message_id::cache_sync_request)
    {
        // ... "Stateless, so it is allowed before OR after world entry"
        client->conn.queue_message(m_cache.handle(*request).serialize());
        continue;
    }
    if (client->entered) { ... }

The comment is right about WHY it is placed there - the client primes its cache during the loading
screen, before world entry - so the placement is deliberate and correct for the real client. The
defect is that nothing else bounds who may use it, or how often.

Each reply may be up to `max_payload_size = 48 * 1024` bytes (`src/shared/net/connection.h:25`),
which is the per-message cap the queue enforces.

**3. The outbound queue has no total cap.** `connection::queue_message`
(`src/shared/net/connection.cpp:22-37`) checks the size of the message being queued and then appends
to `m_outbound` with no test of what is already there. A peer that never reads accumulates 48 KB per
request indefinitely.

**4. There is no idle timeout on a non-entered session.** The only deadline anywhere near this is
`preload_claim_timeout_seconds` (`world_runtime.cpp:334`), which expires a pending RESERVATION on the
login link. It does not close a connected game socket. A session that connects and sends nothing is
kept until the peer closes it.

## how to reproduce

Not empirically reproduced - the four code paths above were each read and confirmed, but no attack
was run. Filed as confirmed on the strength of the code, with the reproduction stated as the check
someone should perform before fixing:

1. Start the dev world server (`.claude/docs/environment.md`).
2. Open N raw TCP connections to the game port. Send nothing.
   Expect: `client connected (N session(s))` logged N times, N unbounded, no session ever dropped.
3. On each, send a well-formed `cache_sync_request` in a loop and never read the socket.
   Expect: the server's resident memory grows roughly with requests x reply size; no throttle, no
   log line, no disconnect.
4. Confirm `population()` stays 0 throughout, and that a legitimate player can still enter - which
   demonstrates that `m_max_players` never saw any of it.

## what a fix involves

Server-side only. No schema, no wire change, no client change - which is what makes it cheap now.

- A total cap on accepted sessions, distinct from `m_max_players`, since the two count different
  things: sockets versus players in the world.
- A per-remote-address cap, so one peer cannot consume the total.
- An idle deadline on a session with `entered == false`, closing it if it has not entered within a
  configured window. This is the one that matters most and is the smallest.
- A cap on `m_outbound`, dropping the connection when it is exceeded rather than growing. Note that
  this changes behaviour for LEGITIMATE slow readers too, so the bound wants to be generous and the
  drop wants a log line saying which player it was.
- Decide whether `cache_sync_request` should be rate-limited per session. The chat system already has
  a token-bucket precedent (`take_chat_token`, `chat_rate_period_seconds`), so the shape exists.

Every one of those numbers is a config value, not a literal.

## what is NOT known

- **Whether the login server has the same shape.** Only `src/server/` was reviewed;
  `src/loginserver/` was not checked and may or may not cap its own accepts.
- Whether any other message is answered before the `entered` check. `cache_sync_request` is the only
  one found, but the search was for this bug rather than an exhaustive pre-auth audit.
- The actual memory cost per held session, unmeasured. The 48 KB figure is the per-message cap, not a
  measured reply size - a real `cache_sync_request` reply is probably far smaller, and the honest
  number needs measuring rather than assuming the cap.
- Whether the 2 ms poll interval is what `service_clients` actually runs at under load, which the
  ~4000/sec figure above assumes.
