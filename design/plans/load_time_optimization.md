# load times: measurement method and findings (OPEN 2026-09-03, user-directed)

STATUS: **map transitions DONE - cut 92% against a 50% target** (see RESULT below). Entering the
game is explicitly out of scope (user, 2026-09-03): it is fine as it is. Two corrections to earlier
claims of mine are recorded below rather than quietly edited out, because both were the kind of
mistake worth not repeating.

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

## RESULT (2026-09-03): map transitions cut 92%, target was 50%

Lazy per-sheet decode landed and was verified against a real world entry. The client's own timing,
Debug, before and after:

```
before:  map load timing: read+pak 2973.9 ms, atlas build 13.3 ms            = 2987.2 ms
after:   map read + sheet directory 14.1 ms, atlas build (incl. decode) 222.0 = 236.1 ms
```

**92.1% reduction**, against a 50% target. Compare TOTAL to TOTAL, never span to span: the decode
moved out of the map-read span and into the atlas-build span, and the log labels changed to match,
so a per-span comparison would mislead badly.

`sheet_decode_late` journal events: **0** - the cost did not move from load time into a frame, which
was the standing risk with any lazy scheme.

**A correction to the target figures below.** They said 22 sheets / 97.8 MB / 127 ms. The client
loads the SPLIT group, so the real figure was **44 sheets / 193.9 MB / 244.2 ms Release**, measured
independently as `tiles1` 124.7 ms + `tiles2` 119.5 ms. The target was understated 2x; the ranking
was unaffected.

`default.map` resolves its 2131 distinct tile_ids to **3 of 44 sheets (6.8%)**. Worst case across all
79 maps is `middleland.map` at **19/44 (43%)**, which predicts a ~57% cut - still past the target, but
**not measured**: the bridge cannot drive a cross-map teleport, so only world entry has been verified
end to end. Measure a large map by hand before claiming the target holds everywhere.

## Map load - measured (pre-change baseline)

| phase | Debug | Release | ratio |
|---|---|---|---|
| raw `.map` read (14 KB) | 1.9 ms | 0.2 ms | 9.5x |
| `load_map` parse (170x170) | 1.0 ms | 0.3 ms | 3.3x |
| `hba` mount (directory only) | 26.3 ms | 0.8 ms | 33x |
| **materialize `sprites/tiles1` (22 entries -> 97.8 MB RGBA)** | **1436 ms** | **127 ms** | 11.3x |
| share of the measured total | 98.1% | 99.1% | - |

The map file and the archive mount are ~1 ms of real work. **Sprite decode is the entire cost, and
both configurations agree on that ranking even though they disagree 11x on magnitude.** That
agreement is what makes it a safe target.

For scale: all of `sprites/` is 60 entries decoding to 282 MB, at 363 ms in Release.

### CONFIRMED ROUTE: lazy per-sheet decode

`tile_sheet_set` LOOKS lazy - `decoded(index)` materializes "on first request". The laziness is an
illusion. The constructor (`tile_sheet_set.cpp:10-13`) calls `archives.load_split_group(prefix)`,
and `asset_archives.cpp:85` does `out.rgba = archive.materialize(item.path)` for **every** sheet up
front; `decoded()` then just moves a buffer already paid for (its own comment at
`tile_sheet_set.cpp:38` says so).

So every map load decodes the whole tile group - 97.8 MB of RGBA - while the map uses 2131 tiles. The
`hba` mount already supports on-demand `materialize`, so pushing the decode down into
`decoded(index)` makes a map pay only for the sheets it touches. Work reduction, so it pays off
proportionally in BOTH configurations rather than only in one.

## Boot - SETTLED, and a retraction

Entering the game is out of scope by the user's decision - it is fine as it is - so this section is
kept only for the two lessons in it.

**RETRACTION: "effects parsing is slower in Release" was wrong.** It came from comparing two
different boot PATHS and then slicing phases at log lines the two configurations emit in a different
ORDER. Like for like, Release wins:

| boot path | to `item catalog loaded` |
|---|---|
| Debug **with** `--start-screen login` | 1940 ms |
| Debug **without** (the path Release must take) | 4409 ms |
| Release | **3260 ms** |

**The trap worth remembering: `--start-screen` is `DEF_CLAUDE_TESTING`-only, so it does not exist in
Release.** An agent's habitual launch recipe therefore exercises a boot path no player takes, and it
is not a small difference - the shortcut skips ~2.5 s of real boot work (1940 ms vs 4409 ms in the
same build). Every agent-driven boot number is understated unless the flag is omitted.

**Log-timestamp archaeology is finished as a technique here.** The two configurations order
operations differently and log different lines, so phase boundaries derived from log text are not
comparable between them. Going further needs real scoped timers, which runs into the same wall
`map_timing` was built to dodge: instrumentation behind `DEF_CLAUDE_TESTING` does not exist in the
build whose numbers matter. Open question for the user if boot ever comes back into scope: is a plain
`hb::log::info` timing line a debug harness under the gating rule, or ordinary telemetry?

The one figure worth keeping: the effect lightmap bake is 2329 ms Debug / **293 ms Release** - the
largest single boot item measured, if boot is ever revisited.

## Secondary, needing work before it is actionable

- **The 8-33x Debug penalties are in the vendored prebuilt `hba.lib` / `zstd.lib`**, selected per
  configuration by `external/hba/hba.props`, NOT in our code - which is why `/O2` on our own
  translation unit moved the decode by 1% (1436 -> 1421 ms). Linking the RELEASE archive libs into
  Debug builds could give near-Release asset loads while keeping our code debuggable and the agent
  bridge intact.
  - **Untested.** An attempt to override `AdditionalLibraryDirectories` via `/p:` proved nothing:
    `hba.props` sets it as `Link` ITEM METADATA, which overrides a global property, so the linker
    almost certainly still used the debug libs. The unchanged number was not evidence.
  - **Real hazard, not theoretical:** hba's API passes `std::vector`, `std::string` and
    `std::filesystem::path` across the boundary. Mixing iterator-debug levels / CRT flavours there
    is undefined behaviour, not merely risky. Needs a genuine test and a correctness check (the
    decode returns 97850368 bytes for `sprites/tiles1` - verify that, not just the timing).
- **282 MB of RGBA decoded from an 80 MB archive** suggests the decode-to-RGBA-then-upload shape may
  be worth revisiting on its own. Bigger change; wants per-sheet numbers first.
