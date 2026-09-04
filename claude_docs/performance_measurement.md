# measuring performance on this project

Stable working knowledge, not a plan: how to get a trustworthy performance number here, and the
instrument that exists for it. Extracted on 2026-09-03 from the load-time optimization plan, whose
objective was met; that plan is retired to `reference/historical/docs/plans/load-time-optimization.md`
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
  sheets are actually at `sprites/tiles1/00..05`.)
- It is a separate tools exe with **no post-build step**, so it never reaches `bin/client` and never
  ships. It uses no testing macro.

Run it from the repo root; it finds `bin/client` itself:

```
.\build\bin\x64\release\map_timing.exe --repeat 4 --entry sprites/tiles1
```

