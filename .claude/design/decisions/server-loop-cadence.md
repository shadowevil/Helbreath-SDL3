# world server main loop: what runs on the 2 ms poll, what runs on the 20 Hz tick, and why

_Part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`.
Moved (condensed) from `world_runtime.cpp` / `world_runtime.h` comments by the 2026-09-28 short-comments sweep
(server batches G3 and G4); the code keeps a one-line summary. The per-mechanism detail lives in the docs
named in each item; this file carries only the cadence rule that decides where a piece of work is scheduled._

## the split

`world_runtime::run` loops on the 2 ms poll and hangs three kinds of work off it. **NETWORK runs every
iteration** - accept links, read and dispatch requests; `service_clients` then flushes the replies. It is
decoupled from the sim, so a request waits on the simulation, never on the socket read. **SIMULATION runs on
the fixed 20 Hz tick (50 ms)**, gated by `m_last_sim_seconds`: the animation clock, NPC AI/movement, corpse and
summon reaping, resurrection-offer expiry, creature respawn (on its own interval), base HP/pool regen, the
status sweep, the ground-field sweep and ground-item despawn. Only the world STATE advances at 20 Hz; the wire
stays responsive, and NPC broadcasts queued on the tick flush in the `service_clients` pass immediately after.
**Self-paced services** (the cache recheck slice, the sky clock and weather, the chat-log flush) are called
every iteration and pace themselves against their own interval.

**The rule for where a job goes: does the player see the latency as a hitch, or is the deadline long against
50 ms?** A 50 ms wait is a visible extra stride or a visible gap between animation and effect, so those run on
the POLL, in the resolver block just before `service_clients`; anything whose own period dwarfs 50 ms runs on
the TICK, where the sampling jitter is invisible.

| job | clock | why |
|---|---|---|
| teleport whose mover finished sliding | poll | otherwise a ready teleport waited up to a full tick for the warp to land; cheap (a timestamp check per session) |
| the stop for a player whose last streamed step finished | poll | a stop that waits a full tick is a visible extra stride on every observer's screen |
| resolving a cast whose wind-up elapsed, and draining its beats | poll | a resolve that waits a full tick is a visible hitch between the charge animation ending and the spell landing |
| resurrection offer expiry | tick | the window is 30 s, so 50 ms of jitter is 0.17% of it (`creatures-and-npcs/resurrection-and-revival.md`) |
| ground-field sweep | tick | a cell's cadence is a full second, so 50 ms is 5% of one interval; it also has an ordering argument against the status sweep (`ground-field-mechanics.md`) |
| status sweep | tick | walks only entities that carry a status, so it costs nothing while nothing is afflicted |

The poll-side resolvers are timed as one phase for the hitch report; the cast/teleport/stop flushes they queue
go out in the `service_clients` pass directly below them.

## the player stop signal

The move stream carries steps, not stops, so without an explicit `entity_stopped` a remote that stops
mid-journey keeps walking on every other screen. The 1999 server broadcast `DEF_OBJECTSTOP` for exactly this;
players never had it in the remake until `settle_stopped_players`. It sends the stop once
`settled_at_seconds` passes, and only when no further step arrived within `player_stop_grace_seconds` - a
player walks CONTINUOUSLY, so without the grace the sweep would fire between every pair of steps. It mirrors the
creature-side `npc::moving_streamed`, and `kill_player` clears `moving_streamed` (the corpse holds its dying
pose). Runs on the poll for the reason in the table.

## the animation clock runs first, and on real elapsed time

`advance_entities` is the world's animation clock: it hands every entered player and every creature an
`entity::advance()`, the same call the client makes each frame. It runs FIRST in the sim block because
everything below it that changes an action asks `can_start()`, and `can_start`'s one release (a finished
one-shot, in practice `dying`) is set here. It is fed the REAL elapsed since the last sim step, not the nominal
tick, so the server walks the same milliseconds the client does; the elapsed is clamped, and the sweep is
skipped on the very first pass, when `m_last_sim_seconds` still holds its 0.0 seed and the "elapsed" would be the
machine's uptime.

**It is the whole sweep, not a one-shot-only slice, because the cost is negligible:** measured at 1.5 us/tick for
500 entities and 77 us/tick for 10,000 in Release (2.2x that in Debug), i.e. 0.003% and 0.15% of the 50 ms tick.
A narrower sweep would duplicate `advance()`'s own early-out as a predicate that can drift from it and save
nothing measurable. It also repaired a latent trap: with no `advance()` the render slide clock never moved
either, so a server-side entity that had ever stepped reported `is_sliding()` true and `move_progress()` 0.0
for the rest of its life. The incident that exposed the missing clock (a resurrected player streaming
`running = 0`, user report 2026-09-09) is in `world-self-test.md` and `world-objects/movement-and-pathfinding.md`.

## the cache recheck: one whole sweep a minute, off the loop

Superseded 2026-09-29 (db_off_tick P5): the recheck no longer slices one resource per pass. Every
`cache_recheck_interval_seconds` (60 s; user: "cache only needs to be checked efficiently every 60 seconds or
so") each server rebuilds its whole set on its own "cache reader" thread and connection, with one localization
read per locale, and the loop only swaps the finished result in, so no tick pays for the read at all. The world
does it through `world_runtime::refresh_cache(reason)`, the single call a future admin command will use; the
login server through `cache_reader::request_sweep`. On the world a changed resource is pushed to every connected client (entered or on the
loading screen) and re-parsed exactly as a `cache_sync_response` refresh would be. The driver is on the
loop rather than a server console command because the dev servers run headless under the supervisor (no
interactive console). Design: `plans/partial/cache-system.md` phase 4.

## the hitch report's clocks

`m_now_seconds` is the tick's time, stamped once per iteration. Every simulation path still takes `now` as a
parameter (passing it is what makes a beat's time explicit and testable); the member exists only for
`stream_to`, `stream_ground_fields` and `accept_clients`, reached from call sites that carry no clock (the older
"for stream_to alone" wording was false; corrected in the header 2026-09-29). `m_phase_sim_seconds` holds what
the last tick spent per phase before it got round to servicing clients, and only the hitch warning in
`service_clients` reads it. It exists because the fault it was added for - a repeating stall that surfaced as
spurious movement rejections - could not be attributed from the log at all: every line in it was on time, and
only arithmetic across two of them showed the loop's own clock had fallen behind. The phase costs (sim, cache, sky, resolvers) are
cleared at the top of every loop iteration, so a phase that did not run reports 0 rather than the last time it did. The incident
and the request-timing rule are in `enter-game-handoff.md` and `server-tuning.md` ("movement floor is a token
bucket").
