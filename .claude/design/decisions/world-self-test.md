# world self-test - why each check exists (BUILT)

_Part of the decisions ledger. Index: `.claude/design/decisions.md`. The checks live in `src/server/app.cpp` (`run_self_test`) and `world_runtime_self_test.cpp`; run them with `src/tools/scripts/world_self_test_verify.ps1`._

Each check below was added for an incident or a user report; the notes say which, so a failing check can be read as "that bug is back".

The pure checks in `world_runtime_self_test.cpp` (regen weights, multi-strike, status composition and ticks, landing tile, shop gates, and the rest) are in `world-runtime-self-tests.md`.

_Moved verbatim from source comments by the 2026-09-28 short-comments sweep (server batch G1); the code keeps a one-line summary._

### self-test: poison damage readout invisible until 2026-09-07 (`src/server/app.cpp`)

A PERIODIC STATUS TICK'S DAMAGE READOUT. Poison is the first periodic status ever shipped and its
damage was invisible until 2026-09-07: broadcast_spell_hit was reachable only from the spell
resolver, so a poisoned player's HP fell with no number over their head and the honest conclusion
from playing it was that the damage only happened inside the cloud. That is the failure this pins -
MISSING FEEDBACK for a mechanic that is working - and it cannot be told apart from a broken mechanic
by playing, which is exactly when a self-test earns its place. It also pins the three fields a tick
has no natural answer for (cast_id, spell_id, element), each a deliberate zero that would otherwise
read to a later reader as something nobody had got round to filling in.

### self-test: status magnitude floor, SQL agent writing 0115 (`src/server/app.cpp`)

A STATUS THAT AUTHORS A MAGNITUDE NEVER LANDS BELOW 1 (spells.md 4.78; found by the SQL agent writing 0115): a
sliver of a cast grazed a Burn to 0, which never ticks, binds no tooltip band, and - through the overwrite -
zeroed a poison or burn the target already carried.

### self-test: action break rules, breaks_on_cast moved SPEND->WIND-UP (`src/server/app.cpp`)

THE TWO ACTION BREAKS (world.db 0104). Invisibility stopped being a 60-second buff and became
indefinite, ended only by what its carrier does - so the four break conditions ARE the spell now,
and two of them are new columns. Three causes against three near-identical booleans is the shape a
copy-paste wires to the wrong one; the result compiles and produces a concealment that ends on the
wrong action, which a session experiences as 'invisibility is flaky' and rationalises rather than
reports. The 3x3 grid is the only thing that can tell the six wrong wirings apart.

IT PINS THE WIRING AND NOT THE MOMENT, which is worth knowing before trusting a green line here.
When breaks_on_cast moved from the cast SPEND to the WIND-UP (user, 2026-09-08) this test passed
unchanged, correctly - status_breaks_on is a pure column-to-cause map and has no opinion about when
a cause is raised. The moment is a call-site fact (handle_spell_arm for cast, handle_attack for
attack, apply_health_delta for damage) and nothing automated guards it.

### self-test: summon placement search, user hit it in live play (`src/server/app.cpp`)

WHERE A SUMMON'S BODY IS PLACED. It was conjured on the AIM tile, so casting it at your own feet -
the natural way to cast it - put the creature on top of you, which the user hit in live play. The
assertion that answers it is that the summoner's own tile is never chosen; the rest of the table is
unreachable in play (boxing a caster in needs terrain nobody has authored) and the nearest-first
ordering is the property that would degrade quietly rather than break - a wrong ring order still
finds a tile, just a needlessly distant one, which reads as a quirk of the spell.

### self-test: pre-entry timeout, found 2026-09-15, idle-reset reworked (`src/server/app.cpp`)

A SOCKET THAT NEVER ENTERS HAD NO TIMEOUT (found 2026-09-15): the pre-entry branch of service_clients
had no deadline at all, so an accepted world connection that never sent a valid world_enter_request
sat in m_clients forever - invisible to population() too, since that only counts entered sessions.
pre_entry_timed_out is the pure boundary check behind the fix; pinned here because it must refuse to
fire before the deadline (and exactly AT it), refuse to fire once a world_enter_request has landed no
matter how stale the accept stamp is left, and - reworked 2026-09-15 from an idle-reset design to this
FIXED one at the user's direction - refuse to let any OTHER traffic push the deadline out at all: a
socket trickling a byte every 19s stayed open forever under the idle-reset version, which is exactly
the gap this fix exists to close.

**The two deadlines are different timers, and the login one has the same shape** (filed 2026-09-30, from
`shared/net/timing.h`). The preload reservation timeout covers the gap BEFORE the world socket exists: a slow client
tearing down its login connection and opening a fresh world one, possibly across the internet, after which the world
tick sweeps the expired reservation. The pre-entry deadline starts when `accept()` hands back the socket, so that gap
is already closed and the ticket claimed (single-use); what it catches is what a reservation cannot see at all: a
connection that opens and sends nothing (a scan, a stalled client, one abandoned before `world_enter_request`). It is
FIXED FROM ACCEPT and only the RECEIPT of a `world_enter_request` stops the clock (`pre_entry_timed_out`), whether or
not the request then succeeds (`handle_world_enter` decides that separately). Nothing legitimate needs it to make
room: the client queues `cache_sync_request` and `world_enter_request` back to back as soon as the connect settles,
so cache sync never delays the REQUEST's arrival. The login server's first-request deadline is the same
fixed-from-accept shape for the same reason; a real client opens one connection per request and sends it the moment
the connect settles, so none is close to it.

### self-test: safe attack mode self-skip, user-reported Cancellation bug (`src/server/app.cpp`)

SAFE ATTACK MODE'S SELF-SKIP, which shipped testing the wrong question. It asked whether the SPELL
was categorised offensive; the question that matters is whether the OUTCOME can hurt the caster.
Cancellation is offensive (stripping an enemy's wards must go through attack_permission_of) and its
outcomes are all remove_status, so with safe mode defaulting ON every self-cast was skipped
silently - the user reported it as 'Cancellation still does not allow me to remove my own statuses'.
A category test is one boolean off a row and cannot be pinned by anything; the per-kind rule can be,
and this is it.

### self-test: death action lock, user report 2026-09-09 (`src/server/app.cpp`)

THE DEATH ACTION LOCK AND THE CLOCK THAT RELEASES IT (user report 2026-09-09). A resurrected player
ran at run cadence while every observer watched a WALK, and only a relog cured it: the server never
ticked entity::advance(), so action_finished() was false for the life of the process, player::can_start
refused every action change after a death, and is_running() kept reading the dying action - one wire
byte, on somebody else's screen, with nothing wrong anywhere in the log. It is pinned here because
the failure IS the rule working: a gate that never opens and a gate that correctly refuses are the
same function call. The test drives the whole death/revive cycle on a bare `player`, once without the
clock and once with it, so the fix is fixed as the CLOCK rather than as a special case in revive.

### self-test: stat gate notice, found 2026-09-09 (`src/server/app.cpp`)

THE CAST GATE'S STAT BACKSTOP AND THE ORDER IT REPORTS IN (2026-09-09). This is a self-test about a
SENTENCE, which is unusual here and is the point: the gate always refused the right casts, so the
server saw nothing wrong while it told players short on level or SPI that their intelligence was
insufficient. Resurrection (INT 100 / SPI 200) turned that from imprecise into absurd - INT 200 was
told 200 INT was not enough. The ORDER is pinned as hard as the verdicts because one code fits on
the wire: when a character fails two requirements, the order is the whole of what they are told.

### self-test: summon follow rule, user 2026-09-08 (`src/server/app.cpp`)

THE SUMMON'S HEEL AND ITS LEASH ANCHOR (user, 2026-09-08). A pet that follows *approximately* right
is the worst failure mode there is: a heel off by one reads as 'it follows a bit close', and a path
trimmed by the wrong number of steps leaves the follower trying to walk onto its owner's tile, where
the one-body-per-tile rule refuses the step and the summon simply stops - which looks exactly like a
pet that lost interest. The ORPHAN answer cannot be reached deliberately in play at all: it needs
the summoner to log out INSIDE the summon's own lifetime window.
