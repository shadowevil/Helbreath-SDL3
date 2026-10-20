# performance measurement: the map_timing instrument

*Part of [`../performance_measurement.md`](../performance_measurement.md) (the index). Read before measuring map load, archive reads or tile-sheet decode, or before changing `src/tools/map_timing`.*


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

