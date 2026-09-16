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
| Tag | `v0.1.0-rc.1` |
| Commit | `09900071920c3879583d1eb4c6b0c976cd21c61d` |
| Version | Schemata 0.1.0 |
| Built with | MSVC 19.51.36257.0, Windows SDK 10.0.26100.0, x64 |

The tag and the commit are the same object here - `v0.1.0-rc.1` peels to that commit, and it is
what `main` pointed at when this was vendored. Pin the TAG when re-fetching, never a branch.
Confirm what you actually have before building, because the annotated tag's own SHA
(`83731f18...`) is not the commit's:

```bash
git -C <schemata> rev-parse "v0.1.0-rc.1^{commit}"   # expect 09900071920c3879583d1eb4c6b0c976cd21c61d
```

Run that in Git Bash, not PowerShell - PowerShell mangles `^{commit}` and will hand you the
WRONG commit without erroring.

## how these archives were built

SQLite comes from this repo's own `external/sqlite`, so the driver is compiled against the exact
`sqlite3.h` that `shared.vcxproj` compiles `sqlite3.c` from - one SQLite, one header, no ABI gap.
Schemata wants both files in ONE directory and ours are split, so they are staged into a temp
directory first.

```powershell
$stage = "$env:TEMP\schemata-vendor"
New-Item -ItemType Directory -Force "$stage\sqlite-amalg" | Out-Null
Copy-Item external\sqlite\sqlite3.c                 "$stage\sqlite-amalg\"
Copy-Item external\sqlite\include\sqlite\sqlite3.h  "$stage\sqlite-amalg\"

cmake -S <schemata> -B "$stage\build" -G "Visual Studio 18 2026" -A x64 `
  -D SCHEMATA_BUILD_MYSQL=OFF -D SCHEMATA_BUILD_MARIADB=OFF `
  -D SCHEMATA_BUILD_TESTS=OFF -D SCHEMATA_BUILD_SCAFFOLD=OFF -D SCHEMATA_BUILD_EXAMPLES=OFF `
  -D SCHEMATA_SQLITE_AMALGAMATION="$stage\sqlite-amalg"

cmake --build "$stage\build" --config Debug   --target sch_sqlite
cmake --build "$stage\build" --config Release --target sch_sqlite
```

Configure must print these three lines. Read them rather than assuming - a `skipped` line means
the archive was never built and the link failure later will not say so:

```
  sch_sqlite     : enabled (amalgamation)
  sch_mysql      : disabled
  sch_mariadb    : disabled
```

`SCHEMATA_STATIC_RUNTIME` is deliberately left OFF. That is `/MD` + `/MDd`, which is what
`src/props/common.props` leaves every project in this solution on; setting it would give the
archives a runtime nothing else here uses.

## what gets copied in, and what does NOT

```
<schemata>/include/schemata/**            -> external/schemata/include/schemata/
<build>/lib/Debug/sch_cored.lib           -> external/schemata/lib/x64/debug/
<build>/lib/Debug/sch_sqlited.lib         -> external/schemata/lib/x64/debug/
<build>/lib/Release/sch_core.lib          -> external/schemata/lib/x64/release/
<build>/lib/Release/sch_sqlite.lib        -> external/schemata/lib/x64/release/
```

**`sqlite3_amalgamation.lib` is NOT copied**, in either configuration. It is a separate archive
holding only our own `sqlite3.c` compiled again; `sch_sqlite.lib` contains just
`sqlite_driver.obj`. Vendoring it would put a second SQLite in `server.exe` beside the one
`shared.vcxproj` already compiles. Its `sqlite3_*` symbols resolve against that existing copy
instead - which works because the driver uses only stock APIs (no `SQLITE_ENABLE_COLUMN_METADATA`,
no FTS5, no JSON1), and its newest call, `sqlite3_changes64`, needs SQLite 3.37 against the
3.53.2 vendored here.

The upgrade trap to watch: if a future schemata driver starts calling a build-flag-gated SQLite
API, it will link against our amalgamation with an undefined symbol. The fix is a define added to
`shared.vcxproj`'s `sqlite3.c` entry, never vendoring schemata's amalgamation alongside ours.

No licence file ships here. Schemata is our own code, and it links nothing third-party - the
SQLite it uses is this repo's own `external/sqlite`, whose public-domain notice is already in
`external/sqlite/LICENSE.txt`.

## known wart: no PDBs

The archives are built `/Zi`, so their debug info lives in compiler PDBs that are not vendored.
Linking them raises `LNK4099` (PDB not found) and you cannot step into schemata's code. This
matches `external/hba`, which ships no PDBs either. Shipping them would add hundreds of megabytes
to a tracked tree; rebuild schemata locally if you need to debug into it.
