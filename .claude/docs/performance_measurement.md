# measuring performance on this project

Stable working knowledge, not a plan: how to get a trustworthy performance number here, and the
instrument that exists for it. Extracted on 2026-09-03 from the load-time optimization plan, whose
objective was met; that plan is retired to `working/reference/historical/docs/plans/load-time-optimization.md`
(gitignored, so local only). The METHOD outlived the job, so it lives here where working rules live.

The worked example behind every figure quoted below was the map-load optimization: 2987 ms -> 236 ms,
a 92% cut against a 50% target, landed in commit `e33ab7b`.

## The rule (binding method, user-directed)

**Never take one configuration as truth. Measure Debug AND Release, then read them together.**

The question that decides whether something MATTERS is only ever *is it slow in Release?* - that is
the build a player runs, so absolute Release time is the ranking authority. The Debug/Release ratio
answers a different question: what KIND of fix will work.

| ratio | Release time | reading |
|---|---|---|
| high | fast | Debug artifact. Ignore it. |
| high | still slow | Real, but the cost is in optimizer-sensitive code - **reduce work**, do not micro-optimize source. |
| low or inverted | slow | I/O, syscalls, allocations or algorithmic. Structural change pays off in both. |

The trap this exists to avoid: ratio and magnitude are INDEPENDENT. Filtering on "high ratio =
artifact" throws away real work - the tile decode is 11.3x (artifact-shaped) and still 127 ms in
Release, and it was the one route both configurations agreed on.

**A correction, recorded because it was stated wrongly once.** The effect lightmap bake was called
"a Debug phantom". It is not: 2329 ms Debug -> **293 ms Release**. Eight times smaller than it
looked, but still the largest single boot item measured. Do not dismiss it.


## Pin every timing run to the performance cores (binding method, HB-0166)

This machine's CPU is hybrid (6 performance cores with two threads each, 8 efficiency cores). Unpinned, the scheduler
can move a long run onto an efficiency core partway (a Debug map-entry replica slowed 1.6x that way). Pin every timing
run to the performance cores, and keep the same pin on both arms of an A/B. The mask, how to re-read it and how to
launch pinned: `performance_measurement/pin-to-performance-cores.md`.

## Contents (read the one you need)

- `performance_measurement/pin-to-performance-cores.md` - which cores are which (`GetSystemCpuSetInformation`), the `0xFFF` mask, launching and pinning a process. Read before any timing run or A/B, and before reusing the mask on another machine.
- `performance_measurement/map-timing-instrument.md` - `src/tools/map_timing`: phases timed apart, first vs warm, the split-group default, arguments, how to run it. Read before measuring map load, archive reads or tile-sheet decode.
- `performance_measurement/grass-timing-instrument.md` - `src/tools/grass_timing`: the grass chunk bake and per-frame blade fill on real data, the banded-matches-one-core check, what is GPU-side and Debug-only, the first figures. Read before measuring or optimizing the grass blades.
- `performance_measurement/server-latency-load-probe.md` - the second instrument: `load_probe` + `load_measure.py` (server latency against bot count), the traps it has already caught, and why it is built the way it is. Read before measuring world-server latency or CPU, or comparing two server builds.
- `performance_measurement/results-timer-fix-2026-09-15.md` - before/after tables for the world loop's timer fix, with the rows not to trust. Read before quoting those figures (measured on SQLite servers: re-measure first).
