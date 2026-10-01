# refreshing the vendored schemata archives

Schemata is OURS but lives in its own repository and builds with CMake, which this solution does
not use. So it is vendored the way `hba` is: built once, out of tree, and the resulting static
archives and headers are copied in and tracked. Nothing here is edited by hand.

This file exists because the same pattern in `external/hba` has no such note - how those archives
were produced is not written down anywhere in this repo. Do not let that happen twice: if you
refresh these archives, update the pinned commit below in the same change set.

## what is pinned

| | |
|---|---|
| Source | `https://github.com/shadowevil/schemata` (locally `source/entityframeworkcpp`) |
| Tag | `v0.1.0-rc.15` |
| Commit | `c008a8269c18d43e28a5bd7225330fb0c6e20fb4` (committed 2026-09-30T23:07:06-05:00) |
| Vendored | 2026-10-01, HB-0250 (from rc.14) |
| Version | Schemata 0.1.0 (CMake reports the release without its `-rc` suffix) |
| Backends | `sch_mysql` only (MySQL client from `external/mysql`). `sch_sqlite` was vendored until MySQL plan P6 removed it, 2026-09-30 |
| Built with | MSVC 19.51.36257.0, Windows SDK 10.0.26100.0, x64, CMake generator "Visual Studio 18 2026" |
| Previously | `v0.1.0-rc.14` (`dd9de4c6`, 2026-09-30, HB-0183, straight from rc.11: rc.12 `18797b3e` and rc.13 `dd561117` were never vendored), `v0.1.0-rc.11` (`fed066f9`, 2026-09-29), `v0.1.0-rc.10` (`1da362e9`, 2026-09-29), `v0.1.0-rc.8` (`8f169a9c`, 2026-09-29), `v0.1.0-rc.7` (`2f62d209`, 2026-09-29), `v0.1.0-rc.5` (`3419710f`), `v0.1.0-rc.4` (`a0c07d0`) and `v0.1.0-rc.3` (`fbbbb1a`), 2026-09-16; `v0.1.0-rc.1` (`09900071`), 2026-09-15 |

The archives vendored now (sha256; configure printed `sch_sqlite : disabled`, `sch_mysql : enabled`,
`sch_mariadb : disabled`, and both configurations built with 0 warnings):

| file | sha256 |
|---|---|
| `lib/x64/debug/sch_cored.lib` | `3f239eeceeb44e90032e47ea1791160c8b704290b5b0691e45fb651726668895` |
| `lib/x64/debug/sch_mysqld.lib` | `248012af939aa0fb5bed09d769bd7a3864ccc2de6b498261ee8807e4548bc74e` |
| `lib/x64/release/sch_core.lib` | `d9f5fb1507d888a58eac81d017659d23b707298c3a3e5c3cfbf4c2c01630906a` |
| `lib/x64/release/sch_mysql.lib` | `9c31ae31eaee577b65663e7086434d3bada5aaa51d8fdb2837809aae02992a81` |

The tags are annotated, so a tag object's own SHA is not the commit's. Pin the TAG when
re-fetching, never a branch, and confirm what it peels to before building:

```bash
git -C <schemata> rev-parse "v0.1.0-rc.15^{commit}"   # expect c008a8269c18d43e28a5bd7225330fb0c6e20fb4
```

Run that in Git Bash, not PowerShell - PowerShell mangles `^{commit}` and will hand you the
WRONG commit without erroring.

Build from an export of the tag, not from the checkout, so a checkout that has moved on (the
upstream repo is usually mid-work) cannot leak into the archives. The build tree lives inside this
repo - writes outside the project are refused (CLAUDE.md), so not `$TEMP`. rc.15 was built in the sql
agent's scratch, `working/.claude-working/sql/sv15` (rc.14 in `.../sv14`; earlier refreshes used
`build/sv<NN>`; all are gitignored):

```bash
mkdir -p working/.claude-working/sql/sv15/src   # a fresh directory per refresh (sv<NN> for rc.<NN>): deletes are never recursive
git -C <schemata> archive "v0.1.0-rc.15" | tar -x -m -C working/.claude-working/sql/sv15/src
```

and pass that `src` directory as `<schemata>` below.

**Give the copied headers today's time.** `tar` restores each file's time from the archive, which is the
tag's COMMIT time. Headers copied in with that time can be older than the objects a previous build left,
and MSBuild's incremental build then keeps objects compiled against the OLD headers: measured on the rc.14
refresh, `player_model.obj` (14:08) was not recompiled against a `model.h` stamped 13:44 - a silent ABI
mismatch with archives whose vtables changed. Extract with `tar -x -m`, or `touch` every copied header
afterwards, and check the build log lists every `src/schema` and `src/shared/db` source as compiled.
rc.15 used `-m` on both `tar`s (the export above and the copy below): every header was stamped with the
copy's time, and both configurations recompiled the nine sources that include Schemata
(`src/shared/db/schemas.cpp` includes none of it, so it is rightly left alone).

## how these archives were built

The MySQL driver is compiled against `external/mysql`'s headers and import library, named directly rather
than through `MySQLClient_ROOT` because our layout (`lib/x64`) is not the one its finder searches. SQLite is
switched off with `SCHEMATA_BUILD_SQLITE=OFF` (an upstream option since rc.11's `CMakeLists.txt`); the project
has had no SQLite since P6 (2026-09-30). rc.14 is the first refresh built with it off, and the option behaves:
configure printed `sch_sqlite : disabled`. The commands below are exactly the ones run for rc.15, Debug and
Release, from PowerShell (rc.14's, with `sv15` and the node-reuse variable added):

```powershell
$env:MSBUILDDISABLENODEREUSE = '1'   # what actually keeps MSBuild nodes from lingering: see the note below
$repo = "<repo>"            # absolute: the cmake -D paths below must be absolute
$sv = "$repo\working\.claude-working\sql\sv15"   # the same directory the archive was extracted under
cmake -S "$sv\src" -B "$sv\b" -G "Visual Studio 18 2026" -A x64 `
  -D SCHEMATA_BUILD_MYSQL=ON -D SCHEMATA_BUILD_MARIADB=OFF -D SCHEMATA_BUILD_SQLITE=OFF `
  -D SCHEMATA_BUILD_TESTS=OFF -D SCHEMATA_BUILD_SCAFFOLD=OFF -D SCHEMATA_BUILD_EXAMPLES=OFF `
  -D MySQLClient_INCLUDE_DIR="$repo\external\mysql\include" `
  -D MySQLClient_LIBRARY="$repo\external\mysql\lib\x64\libmysql.lib"

# /nodeReuse:false alone did not keep MSBuild nodes from outliving the build on rc.14: four nodes
# ("/nodemode:1 /nodeReuse:true") were still running afterwards and were stopped by PID. With
# $env:MSBUILDDISABLENODEREUSE = '1' set first (rc.15, 2026-10-01) none was left: the one MSBuild node running
# afterwards predated the build. Check all the same, by creation time, and stop only your own.
cmake --build "$sv\b" --config Debug   --target sch_mysql -- /nodeReuse:false /m
cmake --build "$sv\b" --config Release --target sch_mysql -- /nodeReuse:false /m
```

**Keep the build directory short.** MSBuild's FileTracker expands 8.3 short names back to their full
length before writing its `.tlog` files, so a build directory nested deep under a long path runs past
260 characters inside CMake's own compiler probe and configure fails with
`error FTK1011: could not create the new file tracking log file`. `build\sv11\b` is short enough, and so is
`working\.claude-working\sql\sv14\b` (rc.14, 2026-09-30) and `...\sv15\b` (rc.15, 2026-10-01); a session
scratch directory under `%TEMP%` was not (2026-09-16).

Configure must print these three lines (measured on rc.15, 2026-10-01, after `-- Schemata 0.1.0` and
`Compiler : MSVC 19.51.36257.0`; both configurations then built with no warning line in either log). Read them rather than assuming - a `skipped` line means
the archive was never built and the link failure later will not say so:

```
  sch_sqlite     : disabled
  sch_mysql      : enabled
  sch_mariadb    : disabled
```

`sch_mariadb` stays OFF for good: upstream refuses both MySQL-family archives in one binary (they
export the same `mysql_*` symbols), and Q6 of the MySQL plan chose Oracle's client.

`SCHEMATA_STATIC_RUNTIME` is deliberately left OFF. That is `/MD` + `/MDd`, which is what
`src/props/common.props` leaves every project in this solution on; setting it would give the
archives a runtime nothing else here uses.

## what gets copied in, and what does NOT

```
<schemata>/include/schemata/**            -> external/schemata/include/schemata/   (except sqlite.h)
<build>/lib/Debug/sch_cored.lib           -> external/schemata/lib/x64/debug/
<build>/lib/Debug/sch_mysqld.lib          -> external/schemata/lib/x64/debug/
<build>/lib/Release/sch_core.lib          -> external/schemata/lib/x64/release/
<build>/lib/Release/sch_mysql.lib         -> external/schemata/lib/x64/release/
```

Compare the header list before copying (`find . -type f | sort` on both sides): a header upstream
removed must be deleted here by literal path, since copying over the tree never removes one.
`schemata/sqlite.h` is the one header upstream ships that is NOT copied: P6 deleted it with the SQLite
backend, so nothing here can include it. rc.14 copied with
`(cd <schemata>/include && tar -cf - --exclude=schemata/sqlite.h schemata) | tar -xf - -C external/schemata/include`
(add `-m` to the second `tar`, above). rc.14 added `query/rows.h`, `query/table_target.h` and
`schema/migration_files.h`, and removed none. rc.15 added and removed none - the two lists differ only by
`sqlite.h` - and changed six: `core/error.h`, `driver/driver.h`, `query/bulk.h`, `schema/migrate.h`,
`schema/migration_files.h`, `schema/snapshot.h`.

No licence file ships here. Schemata is our own code, and the MySQL client is `external/mysql`, which
carries its own `LICENSE`. The vendored headers still mention SQLite as upstream documentation; they are
copied whole and never edited.

## known wart: no PDBs

The archives are built `/Zi`, so their debug info lives in compiler PDBs that are not vendored.
Linking them raises `LNK4099` (PDB not found) and you cannot step into schemata's code. This
matches `external/hba`, which ships no PDBs either. Shipping them would add hundreds of megabytes
to a tracked tree; rebuild schemata locally if you need to debug into it.
