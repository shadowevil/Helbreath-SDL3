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
| Tag | `v0.1.0-rc.11` |
| Commit | `fed066f9c192359f2f2182804af9648bf8909ece` |
| Version | Schemata 0.1.0 (CMake reports the release without its `-rc` suffix) |
| Backends | `sch_mysql` only (MySQL client from `external/mysql`). `sch_sqlite` was vendored until MySQL plan P6 removed it, 2026-09-30 |
| Built with | MSVC 19.51.36257.0, Windows SDK 10.0.26100.0, x64 |
| Previously | `v0.1.0-rc.10` (`1da362e9`, 2026-09-29), `v0.1.0-rc.8` (`8f169a9c`, 2026-09-29), `v0.1.0-rc.7` (`2f62d209`, 2026-09-29), `v0.1.0-rc.5` (`3419710f`), `v0.1.0-rc.4` (`a0c07d0`) and `v0.1.0-rc.3` (`fbbbb1a`), 2026-09-16; `v0.1.0-rc.1` (`09900071`), 2026-09-15 |

The tags are annotated, so a tag object's own SHA is not the commit's. Pin the TAG when
re-fetching, never a branch, and confirm what it peels to before building:

```bash
git -C <schemata> rev-parse "v0.1.0-rc.11^{commit}"   # expect fed066f9c192359f2f2182804af9648bf8909ece
```

Run that in Git Bash, not PowerShell - PowerShell mangles `^{commit}` and will hand you the
WRONG commit without erroring.

Build from an export of the tag, not from the checkout, so a checkout that has moved on (the
upstream repo is usually mid-work) cannot leak into the archives. The build tree lives under this
repo's throw-away `build/` - writes outside the project are refused (CLAUDE.md), so not `$TEMP`:

```bash
mkdir -p build/sv11/src   # a fresh directory per refresh (build/sv<NN> for rc.<NN>): deletes are never recursive
git -C <schemata> archive "v0.1.0-rc.11" | tar -x -C build/sv11/src
```

and pass that `src` directory as `<schemata>` below.

## how these archives were built

The MySQL driver is compiled against `external/mysql`'s headers and import library, named directly rather
than through `MySQLClient_ROOT` because our layout (`lib/x64`) is not the one its finder searches. SQLite is
switched off with `SCHEMATA_BUILD_SQLITE=OFF` (an upstream option in rc.11's `CMakeLists.txt`); the project
has had no SQLite since P6 (2026-09-30). The rc.11 archives vendored here were built before P6 with SQLite
on, and only `sch_sqlite[d].lib` was removed. The next refresh is the first built with it off, so read the
configure summary below rather than assuming the option behaves.

```powershell
$repo = "<repo>"            # absolute: the cmake -D paths below must be absolute
$sv = "$repo\build\sv11"   # the same directory the archive was extracted under
cmake -S "$sv\src" -B "$sv\b" -G "Visual Studio 18 2026" -A x64 `
  -D SCHEMATA_BUILD_MYSQL=ON -D SCHEMATA_BUILD_MARIADB=OFF -D SCHEMATA_BUILD_SQLITE=OFF `
  -D SCHEMATA_BUILD_TESTS=OFF -D SCHEMATA_BUILD_SCAFFOLD=OFF -D SCHEMATA_BUILD_EXAMPLES=OFF `
  -D MySQLClient_INCLUDE_DIR="$repo\external\mysql\include" `
  -D MySQLClient_LIBRARY="$repo\external\mysql\lib\x64\libmysql.lib"

# /nodeReuse:false: no MSBuild node outlives the build to lock files or skew a later timing
cmake --build "$sv\b" --config Debug   --target sch_mysql -- /nodeReuse:false /m
cmake --build "$sv\b" --config Release --target sch_mysql -- /nodeReuse:false /m
```

**Keep the build directory short.** MSBuild's FileTracker expands 8.3 short names back to their full
length before writing its `.tlog` files, so a build directory nested deep under a long path runs past
260 characters inside CMake's own compiler probe and configure fails with
`error FTK1011: could not create the new file tracking log file`. `build\sv11\b` is short enough; a
session scratch directory was not (2026-09-16).

Configure must print these three lines (the exact wording for a disabled `sch_sqlite` is unmeasured). Read them rather than assuming - a `skipped` line means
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
<schemata>/include/schemata/**            -> external/schemata/include/schemata/
<build>/lib/Debug/sch_cored.lib           -> external/schemata/lib/x64/debug/
<build>/lib/Debug/sch_mysqld.lib          -> external/schemata/lib/x64/debug/
<build>/lib/Release/sch_core.lib          -> external/schemata/lib/x64/release/
<build>/lib/Release/sch_mysql.lib         -> external/schemata/lib/x64/release/
```

Compare the header list before copying (`find . -type f | sort` on both sides): a header upstream
removed must be deleted here by literal path, since copying over the tree never removes one.

No licence file ships here. Schemata is our own code, and the MySQL client is `external/mysql`, which
carries its own `LICENSE`. The vendored headers still mention SQLite as upstream documentation; they are
copied whole and never edited.

## known wart: no PDBs

The archives are built `/Zi`, so their debug info lives in compiler PDBs that are not vendored.
Linking them raises `LNK4099` (PDB not found) and you cannot step into schemata's code. This
matches `external/hba`, which ships no PDBs either. Shipping them would add hundreds of megabytes
to a tracked tree; rebuild schemata locally if you need to debug into it.
