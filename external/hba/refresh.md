# refreshing the vendored hba archives

`hba` is OURS: the `.hba` archive library, built out of tree in the hba-lib repository
(`C:\Users\ShadowEvil\source\Helbreath-SDL\hba-lib`). The static libraries and headers are copied in and
tracked; nothing here is edited by hand. Faults in the library are filed on hba-lib's own ticket board
(`.claude/docs/tickets.md` sect. 5a).

This note starts on 2026-09-30. How `hba.lib` and the Release `zstd.lib` were produced before that was never
recorded here.

## what is vendored

| file | from | notes |
|---|---|---|
| `lib/x64/debug/hba.lib`, `lib/x64/release/hba.lib` | hba-lib, 2026-07-09 | build not recorded |
| `lib/x64/release/zstd.lib` | hba-lib, 2026-07-08 | build not recorded |
| `lib/x64/debug/zstd.lib` | hba-lib `build/bin/x64/debug/zstd.lib`, 2026-09-30 (HB-0162) | sha256 `ea82c8a385767e80da84351db4dc436ee3f0958449ba7e4329a5ecb37bb62c5a` |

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

Checked here before vendoring: `dumpbin /directives` shows `/DEFAULTLIB:MSVCRTD`. `dumpbin /symbols` shows no
`_RTC_` symbols (the old library had 138) and no JMC symbols. The rebuilt Debug `hba.lib` had no code change, so
it was not re-vendored.

## on the next refresh

Record the hba-lib commit, and the exact build command and flags per configuration, in this file in the same
change set.
