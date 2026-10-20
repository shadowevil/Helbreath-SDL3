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

## Pin the run to the performance cores (HB-0166)

This machine's CPU is hybrid (12th-gen Intel i7-12700H: 6 performance cores with two threads each, 8 efficiency
cores, 20 logical processors). Unpinned, the scheduler can move a long run onto an efficiency core partway: a Debug
replica of the map-entry load slowed **1.6x** mid-run that way (client agent, 2026-09-30). So pin every timing run to
the performance cores, and keep the same pin on both arms of an A/B.

- **Which cores are which** (measured 2026-10-06): `GetSystemCpuSetInformation` reports an `EfficiencyClass` per
  logical processor, and the higher class is the performance core. Here logical 0-11 report class 1 (the P-cores, two
  threads each) and 12-19 report class 0 (the E-cores). That makes the mask `0xFFF`; `0x555` is one thread per P-core.
  Another machine, or a BIOS change, can differ, so re-read it before reusing the mask. Save this to
  `working/.claude-working/<role>/cpusets.ps1` and run it with `powershell -NoProfile -File`:

```powershell
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class HbCpuSets
{
	[DllImport("kernel32.dll")]
	static extern bool GetSystemCpuSetInformation(IntPtr buffer, uint length, out uint returned, IntPtr process, uint flags);

	// one SYSTEM_CPU_SET_INFORMATION per logical processor: Size at +0, LogicalProcessorIndex at +14, EfficiencyClass at +18
	public static void Print()
	{
		uint length;
		GetSystemCpuSetInformation(IntPtr.Zero, 0, out length, IntPtr.Zero, 0);
		IntPtr buffer = Marshal.AllocHGlobal((int)length);
		GetSystemCpuSetInformation(buffer, length, out length, IntPtr.Zero, 0);
		for (int at = 0; at < length; at += Marshal.ReadInt32(buffer, at))
		{
			Console.WriteLine("logical {0} efficiency_class {1}", Marshal.ReadByte(buffer, at + 14), Marshal.ReadByte(buffer, at + 18));
		}
		Marshal.FreeHGlobal(buffer);
	}
}
'@
[HbCpuSets]::Print()
```

- **Launch pinned**: `cmd /c start "" /affinity FFF /wait /b [/d <dir>] <exe> <args>` (the mask is hex; `/wait` blocks
  until the run ends, `/b` keeps the output in this console). The mask is inherited by the child (checked: a child
  `powershell` reported `ProcessorAffinity` 4095). A process already running is pinned with
  `(Get-Process -Id <pid>).ProcessorAffinity = 0xFFF`. The `<exe>` path resolves against the directory the command
  is typed in, not against `/d`.
- `load_measure.ps1` does not pin anything (it only raises the world to High priority). Whether to pin a ladder is
  a per-run choice, not measured: the probe's up-to-eight worker threads would share the same logical processors.

## The instrument

`src/tools/map_timing` (`map_timing.exe`, built by `map_timing.vcxproj`). It exists because the
client's own map-load instrumentation is `DEF_CLAUDE_TESTING`-gated and therefore **vanishes in
Release**, which is the only build whose numbers rank anything.

- Times the phases apart: raw `.map` read, `load_map` parse, `hba` mount, and materializing every
  entry under a prefix. The client logs one conflated `read+pak` number covering both the map file
  and the tile-sheet decode, which have completely different fixes.
- Reports first vs warm-median vs warm-min separately, because the first sample pays for a cold file
  cache and mixing it into an average hides that.
- Prints which configuration it was compiled as - the whole point is that this matters.
- When a prefix matches nothing it LISTS what the archive holds. (Worth keeping: the first run
  probed `sprites/tiles`, which is a virtual folder, got 0 bytes, and read as "decode is free". The
  sheets are actually at `sprites/tiles1/00..05`.) Filed from the code comment, 2026-09-29: the phase
  materializes EVERY entry under the prefix (disk read + zstd decompress for the whole group), which is what
  `tile_sheet_set` costs and the phase a Debug build misreports most badly, "because decompression is all
  optimizer". A prefix, not one path: "sprites/tiles" is a virtual FOLDER holding the split sheets, so
  materializing the prefix itself returns nothing - "which is exactly the mistake that made this measurement
  read as free the first time".
- Since 2026-09-29 the DEFAULT is the split group the client loads (`asset_archives::load_split_group_slots`:
  `sprites/tiles1/NN`, `tiles2/NN`, ... to the first missing part) - 41 entries, ~180 MB decoded in the
  current `tiles.hba` (`tiles1` alone is 22 sheets). `--split-group <base>` picks another group; `--entry
  <folder>` keeps the exact-folder match; a prefix matching nothing now logs a WARNING that the figures are not
  a measurement.
- What it cannot cover: `tile_sheet_set` and the GPU atlas build are client types, and a tools project links
  shared, not client. So it measures the two archive/file phases; the client's own split timing covers the rest.
- It is a separate tools exe with **no post-build step**, so it never reaches `bin/client` and never
  ships. It uses no testing macro.

Run it from the repo root in PowerShell, pinned (above) and with its working directory under `build/`: `hb::log`
writes `map_timing.log` into the working directory, so a run from the repo root leaves a stray `map_timing.log` there
(and one from `bin/client/data` leaves one in the asset tree). The tool walks up from its working directory (up to
six levels) to find `bin/client`, so `build/map_timing/` works without `--asset-root`:

```
New-Item -ItemType Directory -Force build\map_timing | Out-Null
cmd /c 'start "" /affinity FFF /wait /b /d build\map_timing build\bin\x64\release\map_timing.exe --repeat 4'
```

The log is then `build\map_timing\map_timing.log` (truncated each run; `build/` is gitignored). Checked 2026-10-06
with the release exe.

(`--entry sprites/tiles1` measures only the first part of the group.)

Full arguments: `[--asset-root <path>] [--map <name>] [--repeat N] [--archive <name>] [--split-group <base> |
--entry <folder>]`. Filed from the code comments, 2026-09-30: the split-group read walks `<base>1`, `<base>2`,
... until the first missing number, falling back to the plain folder when there is no `<base>1`; a bare prefix
match on `<base>` finds nothing, because the sheets sit under `<base>1/NN`, not `<base>/NN`.

## The second instrument: server latency against player count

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

### Results, 2026-09-15: the world loop's timer fix, before and after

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

