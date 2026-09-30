# refreshing the vendored hba archives

`hba` is OURS: the `.hba` archive library, built out of tree in the hba-lib repository
(`C:\Users\ShadowEvil\source\Helbreath-SDL\hba-lib`). The static libraries and headers are copied in and
tracked; nothing here is edited by hand. Faults in the library are filed on hba-lib's own ticket board
(`.claude/docs/tickets.md` sect. 5a).

This note starts on 2026-09-30. How the libraries vendored before that date were produced was never recorded.

## what is vendored

Everything below is hba-lib commit `cdf88b4` (master, 2026-09-30, "Debug hba.lib hashes at Release speed",
HBA-0029), built and taken on 2026-09-30 (HB-0196, HB-0216). Headers and libraries were taken together: they
must always match.

| file | sha256 |
|---|---|
| `lib/x64/debug/hba.lib` | `97cd1775ab3fe53fc77c1c65d78f036ef08dc23d3fcf1cb962b8b5ce31dad862` |
| `lib/x64/debug/zstd.lib` | `a5925b98b8286663d3cde01fd6cf701324faf80275cb29ff0078aa4d50666ee9` |
| `lib/x64/release/hba.lib` | `c9bc1d687f1d436a83465d4b42fdaaf89f7babeade70d6eecacc043874138a43` |
| `lib/x64/release/zstd.lib` | `8e88fdc660eee297c1b9ca08c4c5a963c9819868c3b663790ad1d76db0e0ca1e` |
| `include/hba/archive.h` | `2919e57eb99e41d7cdb22664a117d59e2fb701efbe4d69c0ed6b94ef0e036532` |
| `include/hba/byte_io.h` | `1e5c087d74d6a16916881ddefdaca33e097d2d8e9683ec334c8409dd31487693` |
| `include/hba/codec.h` | `fd1872e899f4709c79dfb451e65fbb161a47de53201e04a3d0d49c6bbd893446` |
| `include/hba/format.h` | `a91027c09654b1530fdc3759a35f95cba196188258409d69e7b4b62c77c0866d` |
| `include/hba/hash.h` | `2d572e2abd9f3d574d89a488aea9a0afbaadf08bb5797a6ad9e663e2f3b54e27` |

The headers come from `projects/hba/include/hba/`, converted CRLF -> LF to match this tree (the header hashes
are of the LF files). `byte_io.h`, `format.h` and `hash.h` were byte-identical to the previous copies after that
conversion.

**`hb::hba::entry` layout changed at this refresh:** it gained a trailing `std::uint64_t raw_size` (the decoded
length, valid on a mounted archive too), and `set_encryption` / `set_dictionary` moved out of line. Code built
against the old headers is ABI-incompatible with these libraries: `archive::size()` is inline over
`std::vector<entry>`, so a stale object miscounts entries and walks them at the wrong stride. That is why the
headers and the libraries always move together, and why every consumer must RECOMPILE (HB-0233). Nothing in
`src/` constructs an `entry`, takes its size, or calls a write API on an archive (grep, 2026-09-30). The consumers
(`asset_archives`, `pivot_reload`, `map_timing`) call only `mount`, `find`, `entries`, `size` and `materialize`
on const archives.

What this refresh brought in:
- HBA-0008: the default zstd save level drops 19 -> 9. We never save with hb::hba.
- HBA-0009: `open()` and `materialize()` recompute XXH3-128 per entry and throw
  "hba: content hash mismatch for <path> (corrupt entry)".
- HBA-0011, 0012, 0015: the header is checked against the footer, as are blob-in-volume and zstd sizes, and
  write calls on a mounted archive throw.
- HBA-0017: saves are atomic per file (write `<file>.tmp`, then rename).
- HBA-0029: the Debug `hash.cpp` is built optimized (below).

## how it was built

Build from a CLEAN export of the commit, never from hba-lib's working tree or its `build/bin` (other work is in
progress there), and extract with `tar -x -m` so every file gets a fresh mtime and no stale object survives:

```
git -C C:\Users\ShadowEvil\source\Helbreath-SDL\hba-lib archive --format=tar cdf88b4 | tar -x -m -C <scratch>\hba-lib-cdf88b4
(for each of Debug and Release:)
MSBuild.exe <scratch>\hba-lib-cdf88b4\projects\hba\hba.vcxproj /p:Configuration=<Debug|Release> /p:Platform=x64 /p:SolutionDir=<scratch>\hba-lib-cdf88b4\ /m /v:minimal /nologo /nodeReuse:false
(for the asset check, Release:)
MSBuild.exe <scratch>\hba-lib-cdf88b4\projects\hba\cli\hbacli.vcxproj /p:Configuration=Release /p:Platform=x64 /p:SolutionDir=<scratch>\hba-lib-cdf88b4\ /m /v:minimal /nologo /nodeReuse:false
```

`hba.vcxproj` builds `external/zstd/zstd.vcxproj` through its project reference. The toolset is v145 (MSVC
14.51.36231). All three builds finished with 0 warnings and 0 errors. The compiler flags below were read from each
build's `CL.command.1.tlog`:

| project | configuration | flags |
|---|---|---|
| hba (`archive`, `codec`, `durable_file`) | Debug | `/ZI /JMC /Od /RTC1 /MDd /W4 /sdl /EHsc /std:c++20 /permissive- /utf-8 /D _DEBUG` |
| hba (`hash.cpp`) | Debug | `/Zi /O2 /Ob2 /Oi /MDd /W1 /sdl /EHsc /std:c++20 /permissive- /utf-8 /D _DEBUG` - HBA-0029: no `/RTC`, no `/JMC` |
| hba (all) | Release | `/Zi /O2 /Oi /GL /Gy /MD /W4 /sdl /EHsc /std:c++20 /permissive- /utf-8 /D NDEBUG` (`hash.cpp`: `/W1`) |
| zstd | Debug | `/Zi /O2 /Ob2 /Oi /MDd /W1 /sdl- /D _DEBUG /D ZSTD_DISABLE_ASM /D ZSTD_MULTITHREAD=0` (HB-0162, no `/RTC`, no `/JMC`) |
| zstd | Release | `/Zi /O2 /Oi /GL /Gy /MD /W1 /sdl- /D NDEBUG /D ZSTD_DISABLE_ASM /D ZSTD_MULTITHREAD=0` |

Both Release libraries hold `/GL` (link-time code generation) objects. The PDB paths inside the libraries
point at the scratch build, so once that is deleted the client's link reports LNK4099 for them (HB-0204).

Checked before vendoring:
- `dumpbin /directives` on the Debug `zstd.lib` shows `/DEFAULTLIB:MSVCRTD`, and `dumpbin /symbols` finds 0 `_RTC_`
  and 0 JMC symbols in it (HB-0162 kept).
- `hash.obj`, extracted from the Debug `hba.lib`, has 0 `_RTC_` and 0 JMC symbols. The library as a whole still
  has them, from its other three sources, which is expected.
- The same commit's `hbacli verify` passed on all seven deployed archives: 3593 entries, trailer and every
  content hash valid.

## the cost of the content hash (HB-0216)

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
- A rollback that restores older headers must be followed by a REBUILD. A restore keeps the old mtimes, so an
  incremental build links stale objects (HB-0233).
