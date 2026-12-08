# refreshing the vendored hba archives

`hba` is OURS: the `.hba` archive library, built out of tree in the hba-lib repository
(`C:\Users\ShadowEvil\source\Helbreath-SDL\hba-lib`). The static libraries and headers are copied in and
tracked; nothing here is edited by hand. Faults in the library are filed on hba-lib's own ticket board
(`.claude/docs/tickets.md` sect. 5a).

This note starts on 2026-09-30. How the libraries vendored before that date were produced was never recorded.

## what is vendored

Everything below is hba-lib commit `bc2d2512a227d860ad8573afb0c14d156fcfd778` (master, 2026-11-24, "Merge
hba-23-heldenian: Linux/CMake, mount stack with whiteouts, write API docs (HBA-0071..0074)"), built and taken on
2026-11-24. Headers and libraries were taken together: they must always match.

| file | sha256 |
|---|---|
| `lib/x64/debug/hba.lib` | `290c1131aa100c427108d32e198a0f80eb10d1532e5d187923e7f11e52dd337d` |
| `lib/x64/debug/zstd.lib` | `ca034ad21c24c171b914271ea8d837276f46daaab4a288c0c842b5c103f87733` |
| `lib/x64/release/hba.lib` | `555be3339fc0887ef4949b4bc61019f8cc57fd387cecbb7d96f8100f2f617ba5` |
| `lib/x64/release/zstd.lib` | `236b780a126ac681b6ecc67452423da52f43489ea2c7b5cb1de01e6b8ecb3b77` |
| `include/hba/archive.h` | `a31192964315f83c5e6f0065f2f53b57266ed5823a49ecc6dbb7979d1b05bf91` |
| `include/hba/byte_io.h` | `1e5c087d74d6a16916881ddefdaca33e097d2d8e9683ec334c8409dd31487693` |
| `include/hba/codec.h` | `d5dbe45dfc384eaf7277ffbc1cf55ee6d0c5b465a9ab90cda8c6db50711ded6a` |
| `include/hba/format.h` | `f4fd2d3f72dad6ff5affd4d95d1e9bae7f2cf8382c6628ec4fdf0cac90c1d5aa` |
| `include/hba/hash.h` | `2d572e2abd9f3d574d89a488aea9a0afbaadf08bb5797a6ad9e663e2f3b54e27` |
| `include/hba/mount_stack.h` | `a84e3570577e6ffc2dab5b0c4762e8445a655152b1f7df83e08d9b650620798e` (new) |
| `include/hba/profile.h` | `555291d75a51dc55223b744bf60faaaf5a65f548ff85cd54ed1e40da2206605a` |

Headers are LF with the copy time as their mtime, as before. `archive.h` and `format.h` changed and `mount_stack.h`
is new; `byte_io.h`, `codec.h`, `hash.h` and `profile.h` are byte-identical to the `99f2273` copies (same hashes).
PDB sizes (bytes): Debug `hba.pdb` 2682880, `zstd.pdb` 258048; Release `hba.pdb` 2600960, `zstd.pdb` 258048. The only
project-file change since `99f2273` is `src\mount_stack.cpp` / `include\hba\mount_stack.h` added to `hba.vcxproj`
(`git diff`, 2026-11-24; `external/zstd/zstd.vcxproj` unchanged, a `CMakeLists.txt` was added beside it), so the
flags table below still holds. Built with the same commands as below, `bc2d251` in place of `99f2273`, with
`/m:2 /p:CL_MPCount=6` instead of a bare `/m`; all builds 0 errors, 0 warnings.

**Layout change (binary-breaking): rebuild every consumer.** `entry_meta` gained a fifth alternative,
`whiteout_meta`, for the new `entry_type::whiteout` (4); `materialize()` of a whiteout throws "'<path>' is a
whiteout"; `add` / `put` refuse whiteouts (`archive::add_whiteout` makes one); `check_standing_temps` changed
signature (private). New `hba/mount_stack.h` (`hb::hba::mount_stack`, layered base / patch / mod mounting, spec
sect. 13). **No source change was needed**: nothing in `src/` visits or switches over `entry_meta` / `entry_type`
exhaustively - `asset_archives.cpp` and `pivot_reload.cpp` only test `type() == spritesheet` and
`std::get<spritesheet_meta>`, and `map_timing` / `grass_timing` read paths and sizes (grep, 2026-11-24). Our
archives hold no whiteouts, so they stay format minor 0, and **the client's reader must learn whiteouts before any
patch archive containing one ships**. `client`, `map_timing` and `grass_timing` were rebuilt with `/t:Rebuild`,
Debug and Release, after the scratch export was deleted: 0 errors, **0 LNK4099**, `asset_archives.cpp`,
`pivot_reload.cpp` and `main.cpp` compiling.

Checked before vendoring (2026-11-24, `bc2d251`):
- Debug `zstd.lib`: 29 `/DEFAULTLIB:MSVCRTD`, 0 `_RTC_`, 0 JMC symbols. Debug `hash.obj`: 0 `_RTC_`, 0 JMC. Debug
  `hba.lib` as a whole: 30 `_RTC_` symbols (25 at `99f2273`; the new `mount_stack.cpp` is a `/RTC1` source).
- `hbacli verify` (Release, from the export) passed on all eight archives in BOTH `bin/client/data` and
  `stage/client/data`: 114 + 2366 + 693 + 148 + 281 + 168 + 169 + 3 = 3942 entries each (general, items, entities,
  tiles, sounds, minimaps, effects, models).
- The Debug client (`--start-screen login --no-agent-bridge`) logged eight `mounted` lines and
  `loading: assets_ready=true` after 6.8 s, no archive error; stopped by PID.
- Those checks ran on `dev-59-3d-player-models`. On `dev-60-hba-lib-refresh` (2026-11-29, cut from `dev` without the
  3D system) `models.hba` is gone, so there are seven archives (3939 entries). `client`, `map_timing` and `grass_timing`
  were rebuilt there in Debug and Release with exit 0, and the Debug client mounted all seven.

What this refresh brought in, for us: whiteouts and `mount_stack` (unused by game code today), the documented write
API (hba-lib `docs/hba/toolkit.md` sect. 8), exclusive per-save temp files, and a CMake / Linux build we do not use.
No format change for our archives and no measurable speed change (see the cost section).

### previous refresh: 99f2273

The `99f227354c639d9f74cff277a4b02b48ffdb0396` refresh (master, 2026-10-31, "Merge hba-19-backlog: stricter open,
path safety, standing .tmp protection, CLI parity (22 tickets)"), built and taken on 2026-10-31 (HB-0821):

| file | sha256 |
|---|---|
| `lib/x64/debug/hba.lib` | `2e8c404fc6bdfdeff2dd73d3b4430c80799d04796c92e1e85560571faf633e03` |
| `lib/x64/debug/zstd.lib` | `348adf8009ef9912a3369025684b9173a3e8529d8cfacaf44b624ba14e662e0e` |
| `lib/x64/release/hba.lib` | `b00c45123fc885c03eb24c746694364df92db2a69fefe2040ccf853aaf0d91ba` |
| `lib/x64/release/zstd.lib` | `1f34d79e00309fb7da1336ff01da85d9b0caf04555f2678ca06eae3ad0edbf03` |
| `include/hba/archive.h` | `09d9027ec7cf8ffe4cb6bea453bf3add27bc2a263f6c5173a34616523b7aeaf8` |
| `include/hba/byte_io.h` | `1e5c087d74d6a16916881ddefdaca33e097d2d8e9683ec334c8409dd31487693` |
| `include/hba/codec.h` | `d5dbe45dfc384eaf7277ffbc1cf55ee6d0c5b465a9ab90cda8c6db50711ded6a` |
| `include/hba/format.h` | `a91027c09654b1530fdc3759a35f95cba196188258409d69e7b4b62c77c0866d` |
| `include/hba/hash.h` | `2d572e2abd9f3d574d89a488aea9a0afbaadf08bb5797a6ad9e663e2f3b54e27` |
| `include/hba/profile.h` | `555291d75a51dc55223b744bf60faaaf5a65f548ff85cd54ed1e40da2206605a` |

The headers come from `projects/hba/include/hba/`, converted CRLF -> LF to match this tree (the header hashes
are of the LF files; a checkout with `core.autocrlf` shows CRLF in the working tree and a different file hash,
the committed blob is what these hashes match) and given the time of the copy as their mtime, so every consumer
recompiles. `archive.h` and `codec.h` changed; `byte_io.h`, `format.h`, `hash.h` and `profile.h` are
byte-identical to the `0fb5e8c` copies. (hba-lib's note named only the `archive` class; `codec.h` also gained
`zstd_min_level()` / `zstd_max_level()`, `zstd_decode_failed_prefix` and a `zstd_train_dictionary` overload.) The
zstd sources did not change; `zstd.lib` differs only because it was rebuilt. No project-file change between
`0fb5e8c` and `99f2273` (`git diff` of `hba.vcxproj` and `external/zstd`, 2026-10-31), so the flags table below
still holds.

The PDBs ship with the libraries (HBA-0053): `lib/x64/<config>/hba.pdb` and `zstd.pdb`, copied from the
export's `build/bin/x64/<config>/` beside the `.lib` files. Sizes (bytes): Debug `hba.pdb` 2453504, `zstd.pdb`
258048; Release `hba.pdb` 2379776, `zstd.pdb` 249856. They are not hashed here: they change with every rebuild
and exist only so the linker finds the debug info. With them present, LNK4099 is gone (see the build section).

**Layout change (binary-breaking): rebuild every consumer, a relink is not enough.** `archive::save()` and
`save_split()` are no longer `const`, and the `archive` class gained members (`m_compression_level`,
`m_cap_unrecorded`, a per-entry `stored_compress`, `volumes()`, `min_part_size_bytes()`, `set_compression_level()`,
`set_compress()`, ...). `mount()` and the const reads are unchanged. The consumers that include the headers are
`client`, `map_timing` and `grass_timing` (grep of `hba.props` in the `.vcxproj` files, 2026-10-31); all three
were rebuilt with `/t:Rebuild`, Debug and Release, 0 errors. No source
change was needed: `asset_archives`, `pivot_reload`, `map_timing` and `grass_timing` call only `mount`, `find`,
`entries`, `size` and `materialize` on const archives, nothing in `src/` calls `save` / `save_split` or any other
mutating member, and nothing uses `sizeof` / `offsetof` / a cast on `archive` (grep, 2026-10-31).

**Open is stricter (spec sect. 10); a bad archive now fails `mount()` with "corrupt archive: ...".** It rejects
unsupported encryption or kdf algorithms, undefined header flags, malformed or out-of-range index records,
invalid entry paths (`..`, `\`, `:`, control characters, device names such as `CON` or `aux.txt`, a trailing dot
or space), and a zstd frame whose declared size is not `raw_size`. Our archives are fine under the new rules:
`hbacli verify` (Release build from the export) passed on all seven archives in BOTH `bin/client/data` and
`stage/client/data`, 7289 entries each (315 + 1371 + 112 + 4718 + 376 + 281 + 116), and the Debug client mounted
all seven and reached `loading: assets_ready=true` with no archive error. **Any new entry path an authoring tool
writes must satisfy the path rules**, or the client will refuse the whole archive at boot.

What this refresh brought in, for us: the stricter open and path safety, standing `.tmp` protection and CLI parity
(HBA-0018 .. 0065, 22 tickets), none of which game code calls; no format change and no measurable speed change
(see the cost section).

### previous refresh: 0fb5e8c

The `0fb5e8c8f0cd44f26a5df68ee9ea8d3aa91158a4` refresh (master, 2026-10-31, "Merge hba-17-workbench-asks: wrong-key
check, zero-length AEAD fix, concurrent-unload fix, header peek", HBA-0019 / 0054 / 0055 / 0056 / 0060, HB-0817).
Its `archive.h` hash was `bcd3ab36aa984bb574e229acdb70e7401500cb918b4489a8fd16ab53201fbb30` and its `codec.h`
`fd1872e899f4709c79dfb451e65fbb161a47de53201e04a3d0d49c6bbd893446`; `git show` of the previous commit has the
libraries. Sizes of its PDBs: Debug `hba.pdb` 2338816, Release `hba.pdb` 2273280.

**No layout change.** `archive.h` gained `#include <stdexcept>`, `class wrong_key_error : public
std::runtime_error` and the const member function `archive::verify_key()`; no data member, no existing
signature changed, no format change. Our consumers needed a relink and a recompile only; nothing in `src/`
calls `verify_key()`.

What this refresh brought in, for us:
- HBA-0060 (security): a zero-length AES-256-GCM encrypted entry no longer decrypts under any key; the tag is
  always checked.
- HBA-0054: `archive::verify_key()` and `wrong_key_error` (a `std::runtime_error`), a trial-decrypt of up to
  three of the smallest encrypted entries. Not called by game code.
- HBA-0019 / 0055 / 0056: wrong-key check in the CLIs, a concurrent-unload fix and a header peek; a new internal
  `aead_error.h` (one more `ClInclude` in `hba.vcxproj`).
- HBA-0053: the PDBs (above).
- No format change: the same commit's `hbacli verify` passed on all seven deployed archives (7289 entries).

### previous refresh: d323be6

The text below is the `d323be6` refresh (2026-09-30 commit, taken 2026-10-01, HB-0242): `archive.h` changed and
`profile.h` was new. Its libraries were built the same way.

**`hb::hba::archive` layout changed at the d323be6 refresh** (binary-breaking): a volume now holds a
`std::shared_ptr<detail::mounted_file>` instead of a path, the per-entry record gained fields, and the archive
gained members. `hb::hba::entry` is unchanged. No source change was needed in our consumers: `asset_archives`,
`pivot_reload` and `map_timing` call only `mount`, `find`, `entries`, `size` and `materialize` on const
archives, and those signatures are the same (grep, 2026-10-01). Nothing in `src/` saves an archive.

What the d323be6 refresh brought in, for us:
- HBA-0026: `mount()` opens each file of the set once (the primary plus one per sidecar) and holds the handles
  until the last copy of the archive is destroyed, with read and delete sharing and NO write sharing. Our seven
  archives hold 11 handles (measured: the client's handle count rose by 11). `materialize()` uses positional
  reads on those handles and is safe from several threads at once.
- So a mount is a snapshot: a toolkit save that swaps the file by rename no longer breaks a running client's
  reads, and **copying over a mounted archive in place fails with a sharing violation** (measured: opening
  `bin/client/data/sounds.hba` for writing under a running client is refused). `deploy_assets.py` reports that
  case; robocopy still skips an unchanged archive, so a build or deploy with a client running succeeds unless
  an archive changed.
- `mount()` fails with a clear message when another process holds the file open for writing, and retries for
  about 0.2 s when a save swaps the set's files while it is opening them. `pivot_reload`'s mount is short-lived
  and already treats a failed mount as "not readable yet", so it needed no change.
- `archive::open()` now holds the files too; new `archive::edit()`, `recompress_all()`, `set_part_size_bytes()`,
  `finish_save()`; `save()` copies unchanged blobs, verifies each one it copies and refuses a corrupt archive.
  None of it is called by game code.
- `profile.h`: `set_phase_timing` / `phase_times`, off by default (one atomic load per phase when off).
- The Debug `hba.lib` now compiles in hba-lib's own `DEF_CLAUDE_TESTING` hooks (its
  `projects/shared/util/claude_testing.h`); the Release library holds none.
- No format change: the same commit's `hbacli verify` passed on all seven deployed archives (3593 entries).

The refresh before that was `cdf88b4` (2026-09-30, HB-0196, HB-0216): `entry` gained `raw_size`, HBA-0008 (default
zstd save level 19 -> 9), HBA-0009 (`open()` and `materialize()` check each entry's XXH3-128 and throw
"hba: content hash mismatch for <path> (corrupt entry)"), HBA-0011 / 0012 / 0015 (header checked against the
footer, size checks, write calls on a mounted archive throw), HBA-0017 (atomic saves) and HBA-0029 (the Debug
`hash.cpp` built optimized).

## how it was built

Build from a CLEAN export of the commit, never from hba-lib's working tree or its `build/bin` (other work is in
progress there), and extract with `tar -x -m` so every file gets a fresh mtime and no stale object survives:

```
git -C C:\Users\ShadowEvil\source\Helbreath-SDL\hba-lib archive --format=tar 99f2273 | tar -x -m -C <scratch>\hba_99f2273
(for each of Debug and Release:)
MSBuild.exe <scratch>\hba_99f2273\projects\hba\hba.vcxproj /p:Configuration=<Debug|Release> /p:Platform=x64 /p:SolutionDir=<scratch>\hba_99f2273\ /m /v:minimal /nologo /nodeReuse:false
(for the asset check, Release:)
MSBuild.exe <scratch>\hba_99f2273\projects\hba\cli\hbacli.vcxproj /p:Configuration=Release /p:Platform=x64 /p:SolutionDir=<scratch>\hba_99f2273\ /m /v:minimal /nologo /nodeReuse:false
hbacli.exe verify <each .hba in bin\client\data and in stage\client\data>
(consumers, after the scratch export is deleted; Debug and Release each:)
MSBuild.exe src\client\client.vcxproj | src\tools\map_timing\map_timing.vcxproj | src\tools\grass_timing\grass_timing.vcxproj /t:Rebuild /p:Configuration=<Debug|Release> /p:Platform=x64 /p:SolutionDir=C:\Users\ShadowEvil\source\Helbreath-SDL\Helbreath\ /m /v:minimal /nologo /nodeReuse:false
```

At `99f2273` all three hba builds finished with 0 errors and 0 warnings (the logs hold no `warning` line). The client
build runs `embed_shaders.py --check` first; that is expected. The `hbacli` (Release) from the export is the verifier;
its `verify` takes one archive path per call.

`hba.vcxproj` builds `external/zstd/zstd.vcxproj` through its project reference. The toolset is v145 (MSVC
14.51.36231). All three builds finished without errors (no warning lines in the tails of the minimal logs), and the output is `build\bin\x64\<config>\`
under the export (now with `hba.pdb` and `zstd.pdb` beside the libs). The compiler flags below were read from
each build's `CL.command.1.tlog` at `d323be6`. At `0fb5e8c` they were NOT re-read: the only project-file change
between the two commits is `src\aead_error.h` listed as a `ClInclude` in `hba.vcxproj` (git diff, 2026-10-31), so
they are unchanged by that evidence. Against `cdf88b4` the `d323be6` build had two more sources in hba
(`mounted_file.cpp`, `profile.cpp`: six objects in `hba.lib`, not four) and one more include directory
(`projects`, for hba-lib's `claude_testing.h`):

| project | configuration | flags |
|---|---|---|
| hba (`archive`, `codec`, `durable_file`, `mounted_file`, `profile`) | Debug | `/ZI /JMC /Od /RTC1 /MDd /W4 /sdl /EHsc /std:c++20 /permissive- /utf-8 /D _DEBUG` |
| hba (`hash.cpp`) | Debug | `/Zi /O2 /Ob2 /Oi /MDd /W1 /sdl /EHsc /std:c++20 /permissive- /utf-8 /D _DEBUG` - HBA-0029: no `/RTC`, no `/JMC` |
| hba (all) | Release | `/Zi /O2 /Oi /GL /Gy /MD /W4 /sdl /EHsc /std:c++20 /permissive- /utf-8 /D NDEBUG` (`hash.cpp`: `/W1`) |
| zstd | Debug | `/Zi /O2 /Ob2 /Oi /MDd /W1 /sdl- /D _DEBUG /D ZSTD_DISABLE_ASM /D ZSTD_MULTITHREAD=0` (HB-0162, no `/RTC`, no `/JMC`) |
| zstd | Release | `/Zi /O2 /Oi /GL /Gy /MD /W1 /sdl- /D NDEBUG /D ZSTD_DISABLE_ASM /D ZSTD_MULTITHREAD=0` |

Both Release libraries hold `/GL` (link-time code generation) objects. Their embedded PDB paths point at the
scratch build, so once that is deleted the linker looks for `hba.pdb` / `zstd.pdb` beside the libraries. Until
`0fb5e8c` they were not shipped, and the client's link reported LNK4099: 34 lines per consumer and configuration
at `d323be6` (6 for `hba.lib`, 28 for `zstd.lib`), 68 for the client and `map_timing` together (HB-0204). **With
the PDBs vendored the count is 0** (measured 2026-10-31: clean rebuild of the client and `map_timing`, Debug and
Release, after the scratch export was deleted; 0 LNK4099 in all four logs).

Checked before vendoring (2026-10-31, `99f2273`, HB-0821): the Debug `zstd.lib` shows `/DEFAULTLIB:MSVCRTD` (29
members) with 0 `_RTC_` and 0 JMC symbols (`dumpbin /directives`, `/symbols`); `hash.obj` of the Debug build has 0
`_RTC_` / 0 JMC symbols; the whole Debug `hba.lib` has 25 `_RTC_` symbols from its other sources, as before. The
client and `map_timing`, Debug and Release, were rebuilt (`/t:Rebuild`) once with the scratch export present and
once more after it was deleted: 0 errors, **0 LNK4099** in all four logs of the second pass (and in the first). The
log shows `asset_archives.cpp`, `pivot_reload.cpp` and `main.cpp` compiling.

Checked before vendoring (2026-10-31, `0fb5e8c`):
- `dumpbin /directives` on the Debug `zstd.lib` shows `/DEFAULTLIB:MSVCRTD`, and `dumpbin /symbols` finds 0 `_RTC_`
  and 0 JMC symbols in it (HB-0162 kept).
- `hash.obj` (the Debug build's object, the one inside the Debug `hba.lib`) has 0 `_RTC_` and 0 JMC symbols. The
  library as a whole still has them (25 `_RTC_` symbols), from its other sources, which is expected.
- The same commit's `hbacli verify` (Release build from the export) passed on all seven deployed archives in
  `bin/client/data`: 315 + 1371 + 112 + 4718 + 376 + 281 + 116 = 7289 entries, trailer and every content hash
  valid.
- The client (Debug and Release) and `map_timing` (Debug and Release) rebuilt clean: the log shows
  `asset_archives.cpp`, `pivot_reload.cpp` and the client's `main.cpp` (and `map_timing`'s `main.cpp`)
  compiling, 0 errors, 0 LNK4099.

## what bc2d251 costs and saves

`map_timing`, `--asset-root bin/client --repeat 6`, pinned (`/affinity FFF`); "before" = the `99f2273` libraries (a
`/t:Rebuild` of `map_timing` before the vendor copy, the exe copied to scratch) and "after" = the `bc2d251` rebuild,
interleaved (alternating which arm ran first), 5 runs per arm; each figure is the median of the five warm medians,
with the range of the five in brackets. Same session, 2026-11-24, no client running.

| materialize (warm median, ms) | config | 99f2273 | bc2d251 | ratio |
|---|---|---|---|---|
| tiles.hba split group `sprites/tiles` | Release | 227.0 (220.1-229.4) | 227.6 (220.9-231.4) | 1.00 |
| same | Debug | 240.3 (233.4-244.6) | 239.7 (227.2-250.3) | 1.00 |
| general.hba `--entry sprites/ui_screens` | Release | 87.4 (85.3-88.2) | 87.9 (84.3-90.2) | 1.01 |
| same | Debug | 89.6 (86.4-91.0) | 88.7 (87.2-97.2) | 0.99 |
| general.hba `--entry sprites` | Release | 126.8 (126.5-128.0) | 126.4 (124.8-128.6) | 1.00 |
| same | Debug | 132.2 (130.4-133.4) | 133.1 (131.2-134.5) | 1.01 |
| tiles.hba `--entry sprites` | Release | 393.6 (381.5-398.4) | 391.6 (379.8-396.6) | 0.99 |
| same | Debug | 430.8 (411.5-438.3) | 437.8 (416.9-454.7) | 1.02 |
| minimaps.hba `--entry sprites` | Release | 1501.6 (1479.6-1661.7) | 1490.0 (1485.3-1560.1) | 0.99 |
| same | Debug | 1651.8 (1625.7-4429.8) | 1705.6 (1602.2-4587.1) | 1.03 |

| mount (warm median, ms) | Release 99f2273 | Release bc2d251 | Debug 99f2273 | Debug bc2d251 |
|---|---|---|---|---|
| general.hba | 0.1 | 0.1 | 1.1 | 1.1 |
| tiles.hba | 0.7 | 0.7 | 24.2 | 23.3 |
| minimaps.hba | 0.5 | 0.5 | 2.4 | 2.2 |

No change: every after-range overlaps its before-range. The Debug minimaps arms each held one ~4.5 s outlier run,
so that row says nothing finer than "no regression". Items, entities, sounds, effects and models were not
re-measured, and the client boot was a single check, not a benchmark.

## what 99f2273 costs and saves (HB-0821)

`map_timing`, `--asset-root bin/client --repeat 6`, "before" = the `0fb5e8c` libraries (a `/t:Rebuild` of
`map_timing` into `build/`, the exe copied to scratch) and "after" = the `99f2273` rebuild, interleaved
(alternating which arm ran first), 5 runs per arm; each figure is the median of the five warm medians, with the
range of the five in brackets. Same session, 2026-10-31, no client running, dev servers not touched.

| materialize (warm median, ms) | config | 0fb5e8c | 99f2273 | ratio |
|---|---|---|---|---|
| tiles.hba split group `sprites/tiles` (44 entries) | Release | 254.3 (248.0-256.1) | 253.4 (251.0-260.3) | 1.00 |
| same | Debug | 255.8 (249.2-277.8) | 251.8 (250.4-271.2) | 0.98 |
| general.hba `--entry sprites/ui_screens` | Release | 99.6 (90.0-117.1) | 98.4 (90.7-99.6) | 0.99 |
| same | Debug | 93.3 (91.3-103.3) | 100.9 (88.2-103.9) | 1.08 |
| general.hba `--entry sprites` | Release | 137.1 (131.9-144.5) | 131.5 (130.2-136.2) | 0.96 |
| same | Debug | 132.3 (131.0-143.4) | 133.2 (131.5-152.8) | 1.01 |
| tiles.hba `--entry sprites` | Release | 413.9 (407.1-416.4) | 418.6 (408.4-428.1) | 1.01 |
| same | Debug | 436.8 (418.1-456.4) | 428.6 (419.9-435.5) | 0.98 |
| minimaps.hba `--entry sprites` | Release | 1775.5 (1761.1-1921.9) | 1771.0 (1721.0-1841.6) | 1.00 |
| same | Debug | 1950.8 (1898.1-1967.9) | 1946.3 (1900.5-2054.3) | 1.00 |

| mount (warm median, ms) | Release 0fb5e8c | Release 99f2273 | Debug 0fb5e8c | Debug 99f2273 |
|---|---|---|---|---|
| general.hba | 0.1 | 0.1 | 1.0 | 1.2 |
| tiles.hba | 0.7 | 0.8 | 26.0 | 26.3 |
| minimaps.hba | 0.5 | 0.5 | 3.1 | 3.9 |

No change: every after-range overlaps its before-range (the one 1.08 is Debug `ui_screens`, ranges 91.3-103.3 and
88.2-103.9). The Debug mount of `minimaps.hba` (3.1 to 3.9 ms) is the largest relative move; the open now validates
every index record and path, so a small rise is expected, but it is sub-millisecond and the Debug mounts are at the
tool's noise, so it is not claimed as a cost. Items, entities, sounds and effects
were not re-measured, and the client boot was not re-measured (the Debug client reached `assets_ready=true` about 4 s
after launch, a single boot, not a benchmark).

## what 0fb5e8c costs and saves (HB-0817)

`map_timing`, `--asset-root bin/client --repeat 6`, "before" = the committed `d323be6` libraries (a `/t:Rebuild`
of `map_timing` into `build/`, the exe copied to scratch) and "after" = the `0fb5e8c` rebuild, interleaved
(alternating which arm ran first), 5 runs per arm; each figure is the median of the five warm medians, with the
range of the five in brackets. Same session, 2026-10-31, no client running, dev servers not touched.

| materialize (warm median, ms) | config | d323be6 | 0fb5e8c | ratio |
|---|---|---|---|---|
| tiles.hba split group `sprites/tiles` (44 entries) | Release | 298.5 (290.7-304.7) | 294.4 (291.7-334.6) | 0.99 |
| same | Debug | 311.9 (305.1-346.4) | 309.7 (306.0-313.8) | 0.99 |
| general.hba `--entry sprites/ui_screens` | Release | 121.7 (118.8-130.8) | 116.3 (112.3-133.0) | 0.96 |
| same | Debug | 123.2 (118.0-127.3) | 119.5 (116.7-135.9) | 0.97 |
| general.hba `--entry sprites` | Release | 176.3 (168.8-194.4) | 178.3 (166.8-186.6) | 1.01 |
| same | Debug | 203.4 (170.8-214.2) | 188.6 (172.9-250.0) | 0.93 |
| tiles.hba `--entry sprites` | Release | 542.1 (524.5-552.9) | 531.2 (518.7-582.4) | 0.98 |
| same | Debug | 572.3 (544.6-612.2) | 568.7 (547.6-607.2) | 0.99 |
| minimaps.hba `--entry sprites` | Release | 2386.2 (2210.9-2420.9) | 2304.7 (2140.4-2574.8) | 0.97 |
| same | Debug | 2738.7 (2253.1-5161.2) | 2541.4 (2158.4-4898.2) | 0.93 |

| mount (warm median, ms) | Release d323be6 | Release 0fb5e8c | Debug d323be6 | Debug 0fb5e8c |
|---|---|---|---|---|
| general.hba | 0.2 | 0.2 | 1.2 | 1.3 |
| tiles.hba | 0.8 | 0.8 | 30.9 | 31.3 |
| minimaps.hba | 0.6 | 0.6 | 3.9 | 4.2 |

No change: every after-range overlaps its before-range, and the ratios (0.93-1.01) sit inside the spread of the
arms themselves. Absolute figures are higher than the `d323be6` table below (the tiles group is now 44 entries
rather than 41, and the machine was busier), which is why only the same-session A/B compares two builds. The
other four archives' mounts (items, entities, sounds, effects) were not re-measured. The client boot was not
re-measured: nothing in the load path changed.

## what d323be6 cost and saved (HB-0242)

`map_timing` from scratch copies of both arms, `--asset-root bin/client --repeat 6`, interleaved before/after
(alternating which arm ran first), 5 runs per arm; each figure is the median of the five warm medians, and the
two arms' ranges did not overlap in any materialize row. "Before" is `cdf88b4`, built from the committed
libraries. Same session, 2026-10-01, nothing else building and no client running; the dev server pair was up
and idle. `map_timing` prints to 0.1 ms, so the sub-millisecond mounts are at its resolution.

| materialize | config | cdf88b4 | d323be6 | ratio |
|---|---|---|---|---|
| tiles.hba split group `sprites/tiles` (41 entries, 180 MB decoded) | Release | 218.7 ms | 198.7 ms | 0.91 |
| same | Debug | 244.3 ms | 214.9 ms | 0.88 |
| general.hba `--entry sprites/ui_screens` (8 entries, 58 MB) | Release | 93.9 ms | 83.9 ms | 0.89 |
| same | Debug | 101.3 ms | 90.8 ms | 0.90 |
| general.hba `--entry sprites` (29 entries, 88 MB) | Release | 124.5 ms | 108.9 ms | 0.87 |
| same | Debug | 135.6 ms | 118.9 ms | 0.88 |
| tiles.hba `--entry sprites` (56 entries, 304 MB) | Release | 356.2 ms | 323.2 ms | 0.91 |
| same | Debug | 390.2 ms | 354.5 ms | 0.91 |
| minimaps.hba `--entry sprites` (188 entries, 1087 MB, spanned) | Release | 1842.7 ms | 1617.1 ms | 0.88 |
| same | Debug | 1982.9 ms | 1804.4 ms | 0.91 |

| mount (warm median, ms) | Release cdf88b4 | Release d323be6 | Debug cdf88b4 | Debug d323be6 |
|---|---|---|---|---|
| general.hba (43 entries) | 0.1 | 0.1 | 0.5 | 0.5 |
| items.hba (2308) | 2.4 | 1.9 | 56.5 | 55.7 |
| entities.hba (602) | 0.8 | 0.6 | 16.7 | 16.8 |
| tiles.hba (63) | 0.8 | 0.6 | 20.8 | 21.1 |
| sounds.hba (235) | 0.1 | 0.1 | 1.1 | 1.2 |
| minimaps.hba (188, 5 files) | 0.3 | 0.3 | 1.7 | 1.9 |
| effects.hba (154) | 0.1 | 0.1 | 2.1 | 2.1 |

Materialize is 9-13% faster in both configurations. Mount is unchanged within the noise: the Debug differences
sit inside each arm's own run-to-run spread (tiles 19.8-22.4 ms before, 20.0-22.1 ms after), and Debug mount
stays 20-30x Release, a Debug artifact. Absolute figures drift between sessions (the `cdf88b4` tiles group read
286.5 ms Release on 2026-09-30 and 218.7 ms here), so only a same-session A/B compares two builds.

The client, launch to `loading: assets_ready=true` in `client.log`, 5 interleaved boots per arm, then 3 s
settled (Debug: `--start-screen login --no-agent-bridge`; Release: a plain boot, so its figure includes the
splash and is not comparable with Debug's):

| client | config | cdf88b4 | d323be6 |
|---|---|---|---|
| launch to assets_ready (median, range) | Release | 4124 ms (4085-4166) | 4065 ms (4060-4092) |
| same | Debug | 3166 ms (3112-3177) | 3095 ms (2997-3147) |
| handle count | Release | 948 | 959 (one boot 965) |
| same | Debug | 985 | 996 (one boot 1002) |
| working set / peak | Release | 352.5 / 391.5 MB | 352.2 / 393.1 MB |
| same | Debug | 426.7 / 525.3 MB | 426.8 / 526.1 MB |

The boot is 1-2% faster, about the size of its own spread; the handle count rises by the 11 held files; memory
does not move. None of the twenty boots logged an archive error.

## the cost of the content hash (HB-0216, the cdf88b4 refresh)

`map_timing`, run from scratch with `--asset-root bin/client --repeat 6`, interleaved old/new (alternating which
arm ran first), 5 runs per arm. Each figure is the median of the five warm medians. "Old" is the
pre-HBA-0009 libraries and headers from git HEAD, built fresh into scratch; the exes left over from the
541e582 rollback could not serve, because they were stale-object builds that crash (HB-0233).

| case | config | old | new (cdf88b4) | ratio |
|---|---|---|---|---|
| tiles.hba split group `sprites/tiles` (41 entries, 180 MB decoded) | Debug | 305.0 ms | 325.3 ms | **1.07** |
| same | Release | 278.4 ms | 286.5 ms | 1.03 |
| general.hba `--entry sprites/ui_screens` (8 entries, 58 MB) | Debug | 137.3 ms | 141.5 ms | **1.03** |
| same | Release | 122.5 ms | 125.2 ms | 1.02 |
| tiles.hba mount (directory) | Debug | 25.4 ms | 27.3 ms | 1.07 |
| mount, the other cases | both | unchanged | unchanged | 1.00 |

The Debug client from `hb_flow.py launch` to `loading: assets_ready=true` in `client.log`, 5 interleaved boots per
arm, medians: old 3634 ms, new 3640 ms (1.00). None of the ten boots logged an archive error.

The target set when the 541e582 re-vendor was held was "Debug within ~10% of the pre-HBA-0009 figure": it is
met. At 541e582 the same Debug cases were +33% and +25%. The whole tile group is the worst case, since the
client decodes only the sheets a map uses.

## the Debug zstd build (HB-0162)

hba-lib's `external/zstd/zstd.vcxproj`, Debug configuration only:
- `/O2 /Ob2 /Oi`, no `/RTC`, no `/JMC`, and `/Zi` instead of `/ZI`;
- still the debug CRT (`/MDd`), so it links into the Debug client;
- Release unchanged.

The hba-lib session reported unpacking 135 MB of `entities.hba` sprites (median of 7 runs):

| build | decode speed |
|---|---|
| old Debug | 71 MB/s |
| new Debug | 1197 MB/s |
| Release | 1344 MB/s |

Zstd's x64 assembly decoder never applies under MSVC: `portability_macros.h` forces `ZSTD_ASM_SUPPORTED` to 0.

## on the next refresh

- Record the hba-lib commit, the exact build commands and the flags per configuration in this file, in the same
  change set.
- Build from a clean `git archive` export extracted with `tar -x -m`, never from hba-lib's working tree or its
  `build/bin`.
- Take the headers and all four libraries together, and re-check the Debug `zstd.lib` (and `hash.obj`) with
  `dumpbin` as above.
- Measure materialize and mount with `map_timing`, Debug and Release, before and after. Build the "before" arm
  from the committed libraries into scratch, not from whatever `build/bin` holds.
- Give the copied headers the time of the copy as their mtime, then check the build log shows the consumers
  compiling (`asset_archives.cpp`, `pivot_reload.cpp` in Debug, `map_timing`'s `main.cpp`).
- Close every client first: a running client holds the deployed archives, and measurement boots share
  `bin/client/client.log`.
- Copy `hba.pdb` and `zstd.pdb` from the export's `build/bin/x64/<config>/` beside the libs (HBA-0053), and
  count the LNK4099 lines only after the scratch export is deleted and the consumers have relinked (a
  `/t:Rebuild` of the client and `map_timing`); expect 0.
- Run `hbacli verify` on every archive in BOTH `bin/client/data` and `stage/client/data`, then launch the Debug
  client (`--start-screen login --no-agent-bridge`) and check `client.log` for seven `mounted` lines and
  `loading: assets_ready=true`; stop it by PID (HB-0821).
- A rollback that restores older headers must be followed by a REBUILD. A restore keeps the old mtimes, so an
  incremental build links stale objects (HB-0233).
