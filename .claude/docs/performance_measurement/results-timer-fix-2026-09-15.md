# performance measurement: results, 2026-09-15: the world loop's timer fix, before and after

*Part of [`../performance_measurement.md`](../performance_measurement.md) (the index). Read before quoting any figure from the timer-quantum fix; the tables were measured on the SQLite servers, so re-measure before calling them current.*


"Before" is commit 6cb594a; "after" adds `precise_sleep_until`. Walking crowd; the clock-probe round trip p50 /
p99 in ms and world CPU as a percent of one core. Full tables: `build/loadtest_results/results-<label>-<config>.txt` (gitignored,
regenerable with the command above). Measured on the SQLite servers, before the MySQL switch (2026-09-29):
re-measure before quoting these as current.

| bots | Release before | Release after | CPU before -> after | Debug before | Debug after | CPU before -> after |
|---|---|---|---|---|---|---|
| 5 | 8.73 / 22.6 | 1.38 / 3.0 | 0.9 -> 2.1 | 8.22 / 23.9 | 1.73 / 8.3 | 19 -> 18 |
| 25 | 7.55 / 15.9 | 1.43 / 3.2 | 3.1 -> 6.5 | 8.00 / 28.3 | 1.79 / 19.6 | 26 -> 36 |
| 100 | 6.14 / 16.8 | 1.39 / 4.4 | 21 -> 36 | 33.1 / 116 | 42.6 / 130 | 96 -> 97 |
| 250 | 2.64 / 18.5 | 2.13 / 6.5 | 76 -> 92 | saturated | saturated | 97 |
| 500 | 57.3 / 287 | 35.1 / 454 | 99 -> 99 | saturated | saturated | 98 |

Reading it:

- **Below saturation the fix removes the timer quantum.** Release p50 falls from 6-9 ms to about 1.4 ms and
  p99 from 16-23 ms to 3-6.5 ms; Debug p50 to about 1.7 ms.
- **Saturation does not move.** One core runs out between 250 and 500 walking bots in Release and by 100 in
  Debug, before and after alike. On a pegged core the two builds' numbers are not comparable - the after build's
  worse 500-bot p99 says "saturated", not "regressed".
- **The fix costs CPU when little is happening.** The 2 ms poll now really runs 500 times a second and reads
  every socket each pass: 1000 IDLE bots took 46% of a core before and 80% after (p50 10.0 -> 2.5 ms). Queued
  for the queued networking branch (readiness-based reads, `.claude/design/plans/network-dual-connection.md` sect. 4;
  it was to be dev-06, which is now `dev-06-database-tooling`).
- **Rows not to trust:** 1000 walking in every build (the probe's own mean pass is 60-78 ms); idle rows that
  show step times (spread moves still queued behind a saturated world - Release before at 1000, Debug from 250);
  Debug from 500, which lost replies and logged hundreds of tick hitches; and the Release after 250-idle p99 of
  59 ms, a possible periodic stall that is also queued.

