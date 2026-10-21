# refreshing the vendored MySQL client

Oracle's C client library (libmysqlclient), vendored for Schemata's `sch_mysql` archive. Nothing here
is edited by hand. Update the pin below in the same change set as any refresh.

## what is pinned

| | |
|---|---|
| Source | MySQL Community Server 8.4.8 (LTS), Windows x64 MSI, installed at `C:\Program Files\MySQL\MySQL Server 8.4` |
| Why the server package | Oracle stopped shipping a standalone Connector/C after 6.1; since 8.0 the C client library ships inside the server distribution |
| Client version | `libmysql.dll` file version 8.4.8.0 |
| OpenSSL | 3.0, the DLL pair the MySQL installer bundles and `libmysql.dll` imports |
| Licence | `LICENSE` (GPL-2.0 with the Universal FOSS Exception 1.0; OpenSSL 3.0 under Apache-2.0, its own section in the same file) |
| Vendored | 2026-09-29 |

## what gets copied in

```
<mysql>/include/**                   -> external/mysql/include/
<mysql>/lib/libmysql.lib             -> external/mysql/lib/x64/
<mysql>/lib/libmysql.dll             -> external/mysql/lib/x64/
<mysql>/bin/libssl-3-x64.dll         -> external/mysql/lib/x64/
<mysql>/bin/libcrypto-3-x64.dll      -> external/mysql/lib/x64/
<mysql>/LICENSE, <mysql>/README      -> external/mysql/
```

`mysqlclient.lib` (the static client) is NOT vendored: it would compile Oracle's client into our exes
instead of loading it beside them. `libmysql.dll` also imports the MSVC runtime (`VCRUNTIME140`,
`MSVCP140`), which the servers already need.

## hashes (sha256)

```
0eb5a336e73d882ac7ccda3341f2bb607aa204cb6d452efa0441b1395defa5cd  lib/x64/libmysql.dll
aaeab43b1a6e940e17a1b12624fab1b212020fde0572efc088156d46ba48bac9  lib/x64/libmysql.lib
5c7fe95f970c9bddd0a2cb004730b0fd2bef2b85bcff1efac879662f7db5474a  lib/x64/libssl-3-x64.dll
3012b47eba83d7c8d3598455afc917a39cf9a9655ad59e80b876aac08bccea7c  lib/x64/libcrypto-3-x64.dll
```

## where the DLLs go

Not into the build's `$(OutDir)`: that directory is shared by every project, and the client's deploy
copies every `*.dll` there into `bin/client`. `deploy_assets.py --side server` copies the three DLLs
into the server run folder, and `-Side client` removes them from a client run folder if they ever leak
there. Until something calls a `mysql_*` function, `worldserver.exe` and `loginserver.exe` do not
import `libmysql.dll` at all (the import library contributes nothing unreferenced).

## after a refresh

Rebuild Schemata's `sch_mysql` against the new headers (`external/schemata/refresh.md`) - its archive
is compiled against this `include/`, so a client upgrade without a Schemata rebuild mixes headers.
