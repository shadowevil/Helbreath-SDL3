# performance measurement: the second instrument: server latency against player count (`load_probe`, `load_measure.ps1`)

*Part of [`../performance_measurement.md`](../performance_measurement.md) (the index). Read before measuring world-server latency or CPU against bot count, changing `load_probe` or `load_measure.ps1`, or comparing two server builds.*


`src/tools/load_probe` (`load_probe.exe`, Debug-only under `DEF_CLAUDE_TESTING`) driven by
`src/tools/scripts/load_measure.ps1`. Added 2026-09-15.

- **load_probe** logs N bots in through login + world (worker threads, 125 bots each, up to 8, so its own
  polling stays well under a millisecond), then runs an IDLE phase (server clock probes) and a WALK phase
  (east-west steps plus probes). Each phase prints a `RESULT` line: p50/p90/p99/max of the probe and step
  round trips, lost replies, move rejects by reason, messages received per second, and the tool's own loop
  period - its measurement floor, which belongs next to any number it reports.
- **load_measure.ps1** runs a bot-count ladder against an isolated pair under `build/loadtest` (ports
  12196 / 12296 / 12396, never the dev pair), records world CPU per phase and tick-hitch warnings, and writes
  `results-<label>.txt` / `.csv`. The world is `-WorldConfiguration Debug|Release`, or
  `-WorldExe <copy> -Label <name>` for a saved pre-change binary. **Login runs the world's configuration by
  default** (2026-09-29, MySQL switch): it used to run Release always, since PBKDF2 is not what is measured,
  but the login <-> world link now refuses a peer whose `hb_schema` library hash differs and Debug and Release
  hash differently, so a Debug world needs a Debug login. `-LoginConfiguration` overrides it, and a mismatched
  pair fails at the link check. The pair runs on its own MySQL schemas,
  `hb_verify_load_<UTC stamp>_{world,player,gamedata}`, built cold by the first bot count's boot, reused by
  the later counts (the bots' accounts accumulate across the ladder) and dropped at the end; the live
  schemas are never touched. The world runs at High priority, since the bots share its machine.
- The bots form a CROWD - the case where every step is broadcast to everyone. They spread from the spawn point
  into a disk sized for 50% occupancy, claiming tiles on a shared occupancy grid, and walk only to free tiles.
  load_probe logs the spread and how many bots each bot can see (`load: crowd:`), so the crowd is checked, not
  assumed.

```
.\src\tools\scripts\load_measure.ps1 -WorldConfiguration Release -Bots 5,25,100,250,500,1000
```

Traps it has already caught:

- **Jitter every interval.** A server that sleeps in OS timer quanta (15.625 ms) sampled at a fixed 0.5 s
  cadence - exactly 32 quanta - reports ONE phase of that sleep as the whole distribution. The first run
  read p50 11.6 ms idle against 1.8 ms walking, from alignment alone. Each wait is drawn from [0.5, 1.5) of its
  interval instead, so the average rate is unchanged and the phase is sampled evenly.
- **A millisecond sleep is not a millisecond on Windows.** MSVC's `std::this_thread::sleep_until` loops on
  a millisecond `Sleep`, which rounds to the timer quantum. Measured 2026-09-15 against a world server that
  did not raise its timer resolution: the "2 ms" poll gave clock-probe round trips spread evenly over
  0-16 ms (p50 7-9 ms) at both 1 and 5 bots.
- **Start the two servers TOGETHER, not one after the other** (changed 2026-09-29, MySQL switch). The old
  SQLite advice was world first (two writers on one `player.db` gave `database is locked`). Now each server
  waits, bounded, for the schemas the other ensures - the world waits for `player`, which only the login
  server builds - so "world first, wait for it to listen, then login" deadlocks on a cold start. The script
  starts both and waits for both to listen.
- **A walk has to be able to move.** Bots that all spawn on one tile and step east-west reject almost every
  step (99.6% in the first walk run) and measure the reject path, not movement. A walk row is only valid with
  `rejects` near zero; the crowd formation above is what makes it so.
- **Only a same-session A/B compares two builds** (measured 2026-09-29). The unchanged P2 Debug world gave
  100-walk p50 45 ms at 15:16 and 636 ms at 19:00 the same day, with the probe's own floor doubled - this
  hybrid-core laptop's speed drifts, and a pegged Debug world turns that into queueing. Save the "before"
  exes and run both arms back to back with one probe: `load_measure.ps1 -WorldExe -LoginExe -ProbeExe -Label`.
  Check builds with `powershell -ExecutionPolicy Bypass -File src/tools/scripts/build_status.ps1` and running clients with `Get-Process` as its own call (its exit code is 1 when nothing matches), before and after every arm; a contended run is invalid.

### Why load_probe is built the way it is (filed 2026-09-29 from its code comments)

- **Why no simpler walk.** The first ladder stepped each bot east and west from a spawn where the server had
  stacked them 38 to a tile, and 99.6% of 1000 bots' steps were refused - it timed the refusal path, not a
  crowd. The second gave every bot a fixed home tile to walk to; crossing a crowd to a PARTICULAR tile
  gridlocks, and only 148 of 500 got there in three minutes. A bot that only ever needs SOME free tile cannot
  gridlock. Every step goes only to a tile the tool knows is free, claimed first in the shared occupancy grid,
  so no two bots ever head for the same tile.
- **Phases.** LOGIN (account + character created on first use, world ticket claimed), SPREAD (wander into the
  crowd disk, about half its tiles holding a bot, ends once no tile holds two bots and the crowd has settled),
  SETTLE (a short pause with nothing sent, so the last in-flight steps are answered), IDLE (clock probes only),
  WALK (the same free-tile wander plus probes; steps are accepted and every one is broadcast to every bot in
  view). Each measured phase logs one RESULT line; the spread logs how many bots each bot can see, so "near
  each other" is measured, not assumed.
- **Why worker threads.** Bots are served by worker threads, one per `bots_per_thread` up to
  `max_worker_threads`, each owning its slice from login to the end. One thread polling a thousand sockets takes
  milliseconds per pass - the size of the thing being measured. Every worker runs the timed phases against the
  same absolute clock.
- **The measuring loop never sleeps.** A sleep on Windows is only as fine as the timer resolution (about 15.6 ms
  unless raised), which would bury the milliseconds this tool exists to measure; it yields instead, and reports
  its own loop period so the measurement floor is on the record.
- **The login port has NO default on purpose.** A probe that quietly falls back to the dev pair's port walks
  into the live world (`.claude/design/bugs/0011`, the same lesson `handoff_probe` learned; see
  `.claude/design/decisions/verification-probes.md`).
- Internals (shared-state ordering, receive draining, phase offsets):
  `.claude/design/decisions/verification-probes.md`.

