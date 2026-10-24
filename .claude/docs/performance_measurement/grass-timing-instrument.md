# performance measurement: the grass_timing instrument

*Part of [`../performance_measurement.md`](../performance_measurement.md) (the index). Read before measuring or optimizing the grass blades (HB-0742, HB-0745), or before changing `src/tools/grass_timing`.*

`src/tools/grass_timing` (`grass_timing.exe`, built by `grass_timing.vcxproj`). The client's frame sections
(`render_grass` in `hb_get_state`) come through the bridge, and the bridge is `DEF_CLAUDE_TESTING`-gated, so it
is **gone in Release**. This tool compiles the client's own `grass_bake.cpp`, `grass_tiles.cpp` and
`worker_pool.cpp` into a tools exe and times the bake on real data in either configuration.

- It reads `data/grass_tiles.json` from `general.hba` and a real `.map`, centres a view on a tile, and times:
  - **bake, one chunk**: one 8x8-tile chunk, built the way the client's bake workers build it.
  - **bake, the whole view**: every chunk under the view, run serially. The client spreads this over 2 workers,
    a few chunks a frame, so it is a cold-entry cost, not a per-frame cost.
- It reports first, warm median, warm min and warm p95 separately, and prints the configuration it was built as.
- It is a separate tools exe with **no post-build step**, so it never reaches `bin/client` and never ships. It
  uses no testing macro.

**Retired:** the CPU blade fill benchmark (one core, banded, half-rate, per-frame upload) and the `--frames` and
`--crowd` options are gone. Fill timing moved to the in-game `render_grass` frame section and to uncapped frame
time, because SDL_GPU 3.4 has no GPU timers.

Run it from the repo root in PowerShell, pinned (`pin-to-performance-cores.md`), with its working directory under
`build/`, because `hb::log` writes `grass_timing.log` into the working directory. It walks up from there to find
`bin/client`, so `build/grass_timing/` works without `--asset-root`:

```
New-Item -ItemType Directory -Force build\grass_timing | Out-Null
cmd /c 'start "" /affinity FFF /wait /b /d build\grass_timing build\bin\x64\release\grass_timing.exe --repeat 4'
```

Run the Debug exe (`build\bin\x64\debug\grass_timing.exe`) the same way and quote the two together, with the ratio
between them (`performance_measurement.md`). The log is `build\grass_timing\grass_timing.log`; it is truncated each
run, and `build/` is gitignored.

Full arguments: `[--asset-root <path>] [--map <name>] [--at <x>,<y>] [--view <w>x<h>] [--repeat N] [--table <grass_tiles.json>]`.
The defaults are `arefarm`, the grassiest view on the map (when `--at` is not given), `802x602` (the world layer is
fixed at this size at every window size: 640x480 x zoom 1.25, plus the 2 px margin), 5 repeats, and the table inside
`general.hba`. `--table` times a freshly exported look before it goes into the archive.

`grass_bake.cpp` compiles optimized even in Debug (a per-file vcxproj setting, in the client and in this bench alike).
The bake figures below were taken before that setting, so re-measure before quoting a Debug/Release ratio.

## Bake figures (2026-10-24, arefarm at 36,9, 802x602; measured, pinned FFF)

| | Release | Debug | Debug / Release |
|---|---|---|---|
| bake, one chunk (warm median) | 9.2 ms | 36.2 ms | 3.9x |
| bake, the whole view, 15 chunks (warm median) | 143 ms | 551 ms | 3.9x |

## GPU path (HB-0745, measured)

Median frame time, aresden 150,58, about 315k blades, 1920x1080, VSync off, 2026-10-24 (measured). `grass off` is the
same scene with the grass layer disabled.

| | grass off | Standard | High |
|---|---|---|---|
| Release, RTX 3060 Laptop, pinned | 0.77 ms | 1.02 ms | 3.01 ms |
| Release, Iris Xe, pinned | 3.82 ms | 5.29 ms | 14.80 ms |
| Debug, RTX, not pinned | 2.61 ms | 5.27 ms | 5.30 ms |

Release grass CPU section on RTX: 0.16 ms per frame (measured). The Iris run selected the Iris GPU with
`SDL_RENDER_GPU_LOW_POWER=1`.
