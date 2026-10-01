# refreshing the vendored hba archives

`hba` is OURS: the `.hba` archive library, built out of tree in the hba-lib repository
(`C:\Users\ShadowEvil\source\Helbreath-SDL\hba-lib`). The static libraries and headers are copied in and
tracked; nothing here is edited by hand. Faults in the library are filed on hba-lib's own ticket board
(`.claude/docs/tickets.md` sect. 5a).

This note starts on 2026-09-30. How the libraries vendored before that date were produced was never recorded.

## what is vendored

Everything below is hba-lib commit `d323be6be14c60d6d3da39a0dfa2b144cc7e237f` (master, 2026-09-30, "Merge
hba-15-fast-resave", HBA-0036 / 0039 / 0049; it includes `cfb8317`, HBA-0026), built and taken on 2026-10-01
(HB-0242). Headers and libraries were taken together: they must always match.

| file | sha256 |
|---|---|
| `lib/x64/debug/hba.lib` | `5db86ee05ebd410d611fb7de765cbfcfa3ac8a17b3337ff8ca5550f151f73e4d` |
| `lib/x64/debug/zstd.lib` | `c14c86c2d124f2cbb980925dd7b28aedac55e2d2089d84bb2d997ba26ad34f6c` |
| `lib/x64/release/hba.lib` | `36a16235f59b59fa48c49a67902ca18285cac50a87773565b132e7ee94088ead` |
| `lib/x64/release/zstd.lib` | `9ef59736ccc8ef7bc4659f3710e2ccd769fe883c0ff5b8387cf5d8fbd024ffe1` |
| `include/hba/archive.h` | `6166bece55b014eed0348c874c92890fabd4daeb8ba4e3051d332d3a298a8be7` |
| `include/hba/byte_io.h` | `1e5c087d74d6a16916881ddefdaca33e097d2d8e9683ec334c8409dd31487693` |
| `include/hba/codec.h` | `fd1872e899f4709c79dfb451e65fbb161a47de53201e04a3d0d49c6bbd893446` |
| `include/hba/format.h` | `a91027c09654b1530fdc3759a35f95cba196188258409d69e7b4b62c77c0866d` |
| `include/hba/hash.h` | `2d572e2abd9f3d574d89a488aea9a0afbaadf08bb5797a6ad9e663e2f3b54e27` |
| `include/hba/profile.h` | `555291d75a51dc55223b744bf60faaaf5a65f548ff85cd54ed1e40da2206605a` |

The headers come from `projects/hba/include/hba/`, converted CRLF -> LF to match this tree (the header hashes
are of the LF files) and given the time of the copy as their mtime, so every consumer recompiles (HB-0232,
HB-0233). `archive.h` changed and `profile.h` is new; `byte_io.h`, `codec.h`, `format.h` and `hash.h` are
byte-identical to the `cdf88b4` copies. The zstd sources did not change between `cdf88b4` and `d323be6`;
`zstd.lib` differs only because it was rebuilt (PDB path, timestamps).

**`hb::hba::archive` layout changed at this refresh** (binary-breaking): a volume now holds a
`std::shared_ptr<detail::mounted_file>` instead of a path, the per-entry record gained fields, and the archive
gained members. `hb::hba::entry` is unchanged. No source change was needed in our consumers: `asset_archives`,
`pivot_reload` and `map_timing` call only `mount`, `find`, `entries`, `size` and `materialize` on const
archives, and those signatures are the same (grep, 2026-10-01). Nothing in `src/` saves an archive.

What this refresh brought in, for us:
- HBA-0026: `mount()` opens each file of the set once (the primary plus one per sidecar) and holds the handles
  until the last copy of the archive is destroyed, with read and delete sharing and NO write sharing. Our seven
  archives hold 11 handles (measured: the client's handle count rose by 11). `materialize()` uses positional
  reads on those handles and is safe from several threads at once.
- So a mount is a snapshot: a toolkit save that swaps the file by rename no longer breaks a running client's
  reads, and **copying over a mounted archive in place fails with a sharing violation** (measured: opening
  `bin/client/data/sounds.hba` for writing under a running client is refused). `deploy_assets.ps1` reports that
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

The previous refresh was `cdf88b4` (2026-09-30, HB-0196, HB-0216): `entry` gained `raw_size`, HBA-0008 (default
zstd save level 19 -> 9), HBA-0009 (`open()` and `materialize()` check each entry's XXH3-128 and throw
"hba: content hash mismatch for <path> (corrupt entry)"), HBA-0011 / 0012 / 0015 (header checked against the
footer, size checks, write calls on a mounted archive throw), HBA-0017 (atomic saves) and HBA-0029 (the Debug
`hash.cpp` built optimized).

## how it was built

Build from a CLEAN export of the commit, never from hba-lib's working tree or its `build/bin` (other work is in
progress there), and extract with `tar -x -m` so every file gets a fresh mtime and no stale object survives:

```
git -C C:\Users\ShadowEvil\source\Helbreath-SDL\hba-lib archive --format=tar d323be6 | tar -x -m -C <scratch>\hba_d323be6
(for each of Debug and Release:)
MSBuild.exe <scratch>\hba_d323be6\projects\hba\hba.vcxproj /p:Configuration=<Debug|Release> /p:Platform=x64 /p:SolutionDir=<scratch>\hba_d323be6\ /m /v:minimal /nologo /nodeReuse:false
(for the asset check, Release:)
MSBuild.exe <scratch>\hba_d323be6\projects\hba\cli\hbacli.vcxproj /p:Configuration=Release /p:Platform=x64 /p:SolutionDir=<scratch>\hba_d323be6\ /m /v:minimal /nologo /nodeReuse:false
```

`hba.vcxproj` builds `external/zstd/zstd.vcxproj` through its project reference. The toolset is v145 (MSVC
14.51.36231). All three builds finished with 0 warnings and 0 errors, and the output is `build\bin\x64\<config>\`
under the export. The compiler flags below were read from each build's `CL.command.1.tlog`. At `d323be6` they
are the same as at `cdf88b4`; what differs is two more sources in hba (`mounted_file.cpp`, `profile.cpp`: six
objects in `hba.lib`, not four) and one more include directory (`projects`, for hba-lib's `claude_testing.h`):

| project | configuration | flags |
|---|---|---|
| hba (`archive`, `codec`, `durable_file`, `mounted_file`, `profile`) | Debug | `/ZI /JMC /Od /RTC1 /MDd /W4 /sdl /EHsc /std:c++20 /permissive- /utf-8 /D _DEBUG` |
| hba (`hash.cpp`) | Debug | `/Zi /O2 /Ob2 /Oi /MDd /W1 /sdl /EHsc /std:c++20 /permissive- /utf-8 /D _DEBUG` - HBA-0029: no `/RTC`, no `/JMC` |
| hba (all) | Release | `/Zi /O2 /Oi /GL /Gy /MD /W4 /sdl /EHsc /std:c++20 /permissive- /utf-8 /D NDEBUG` (`hash.cpp`: `/W1`) |
| zstd | Debug | `/Zi /O2 /Ob2 /Oi /MDd /W1 /sdl- /D _DEBUG /D ZSTD_DISABLE_ASM /D ZSTD_MULTITHREAD=0` (HB-0162, no `/RTC`, no `/JMC`) |
| zstd | Release | `/Zi /O2 /Oi /GL /Gy /MD /W1 /sdl- /D NDEBUG /D ZSTD_DISABLE_ASM /D ZSTD_MULTITHREAD=0` |

Both Release libraries hold `/GL` (link-time code generation) objects. The PDB paths inside the libraries
point at the scratch build, so once that is deleted the client's link reports LNK4099 for them (HB-0204). At
`d323be6` that is 34 lines per consumer and configuration (6 for `hba.lib`, 28 for `zstd.lib`; it was 4 + 28),
so 68 for the client and `map_timing` together, up from 64. While the scratch export still exists the PDBs are
found and the count is 0.

Checked before vendoring (2026-10-01, `d323be6`):
- `dumpbin /directives` on the Debug `zstd.lib` shows `/DEFAULTLIB:MSVCRTD`, and `dumpbin /symbols` finds 0 `_RTC_`
  and 0 JMC symbols in it (HB-0162 kept).
- `hash.obj`, extracted from the Debug `hba.lib`, has 0 `_RTC_` and 0 JMC symbols. The library as a whole still
  has them (25 `_RTC_` symbols), from its other five sources, which is expected.
- The same commit's `hbacli verify` passed on all seven deployed archives: 3593 entries, trailer and every
  content hash valid.

## what d323be6 costs and saves (HB-0242)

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
- Count the LNK4099 lines only after the scratch export is deleted and the consumers have relinked.
- A rollback that restores older headers must be followed by a REBUILD. A restore keeps the old mtimes, so an
  incremental build links stale objects (HB-0233).
