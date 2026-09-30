# external

Third-party libraries and static files that we do not author and never modify.

## Rules

1. Nothing in this folder is globally visible to any project.
2. Each library ships a `<lib>.props` file next to it. A project gains access to a
   library **only** by explicitly importing that props file in its `.vcxproj`:
   `<Import Project="$(SolutionDir)external\<lib>\<lib>.props" />`
3. All paths inside props files are `$(SolutionDir)`-relative.
4. Vendored files keep their upstream license files alongside them.
5. All directory and file names are lowercase (cross-platform rule); vendored
   upstream files keep their canonical names if the upstream ships them cased.

## Current libraries

`Ships in` is what the LICENCE OBLIGATIONS follow: a library only places conditions on a binary
that actually links or compiles it in. This column is the input to the notices generator (below),
so keep it honest - it is the difference between a complete notices file and a false one.

| Library       | Kind                      | Licence                  | Ships in | Layout |
|---------------|---------------------------|--------------------------|----------|--------|
| sdl3          | prebuilt MSVC binaries    | zlib                     | client   | `sdl3/include/SDL3/*.h`, `sdl3/lib/x64/SDL3.lib + SDL3.dll` |
| stb           | single headers (vendored) | MIT **or** Public Domain | client   | `stb/include/stb/stb_truetype.h`, `stb_image.h`, `stb_image_write.h` |
| colr_truetype | single header (vendored)  | MIT                      | client   | `colr_truetype/include/colr/colr_truetype.h` |
| miniaudio     | single header (vendored)  | Public Domain **or** MIT-0 | client | `miniaudio/include/miniaudio.h` |
| nlohmann_json | single header (vendored)  | MIT                      | client   | `nlohmann_json/include/nlohmann/json.hpp` |
| hba           | prebuilt (our own lib)    | ours; links **zstd** (BSD-3-Clause) | client | `hba/include/hba/*.h`, `hba/lib/x64/<config>/hba.lib + zstd.lib` |
| sqlite        | amalgamation (vendored)   | Public Domain            | server   | `sqlite/…` |
| schemata      | prebuilt (our own lib)    | ours; links nothing third-party | server | `schemata/include/schemata/**`, `schemata/lib/x64/<config>/sch_core[d].lib + sch_sqlite[d].lib + sch_mysql[d].lib` |
| mysql         | prebuilt (Oracle, 8.4.8)  | GPL-2.0 + Universal FOSS Exception; bundles OpenSSL 3 (Apache-2.0) | server | `mysql/include/*.h`, `mysql/lib/x64/libmysql.lib + libmysql.dll + libssl-3-x64.dll + libcrypto-3-x64.dll` |
| marked        | minified JS (vendored, 18.0.14) | MIT                | nothing (ticket viewer) | `marked/marked.umd.min.js`, `marked/LICENSE`, `marked/refresh.md` |
| dompurify     | minified JS (vendored, 3.4.16)  | MPL-2.0 **or** Apache-2.0 (taken as Apache-2.0) | nothing (ticket viewer) | `dompurify/purify.min.js`, `dompurify/LICENSE`, `dompurify/refresh.md` |

`marked` and `dompurify` are browser scripts for the ticket viewer (`src/tools/tickets/`, rules in
`.claude/docs/tickets.md`), served by `serve.py` and linked into no binary. So rule 2 does not apply - there
is no `<lib>.props`, because no `.vcxproj` consumes them - and neither is in the client's notices. Each
`refresh.md` records the pin, the source URL and the sha256 (checked against cdnjs's SRI on download).

`schemata` is our own library from a separate repository, vendored prebuilt exactly as `hba` is, and
pinned to tag `v0.1.0-rc.11`. Two things about it differ from every other row here:

- **Two backends are built, SQLite and MySQL.** Schemata picks its backend at LINK time, not with a
  preprocessor switch, so an archive contributes only what the program references. `sch_mariadb` is
  never built: upstream refuses both MySQL-family archives in one binary. `sch_mysql` needs
  `external/mysql` (Oracle's C client, `mysql/refresh.md`), whose DLLs reach `bin/server` through
  `deploy_assets.ps1 -Side server`, never the shared build output the client deploy copies from.
- **It does NOT bring its own SQLite.** Schemata vendors none; its build compiled *our*
  `external/sqlite/sqlite3.c` into a separate `sqlite3_amalgamation.lib` that is deliberately not
  vendored, because `shared.vcxproj` already compiles that same TU. So a project importing
  `schemata.props` must also import `sqlite.props` (directly, or by linking `shared`).

Its archives carry a `d` debug postfix, so `schemata.props` selects the file names per
configuration rather than relying on the directory alone the way `hba.props` does.
`schemata/refresh.md` records the pinned commit and the exact commands that produced the archives -
the note `hba` never got.

`colr_truetype` is an EXTENSION to stb_truetype, not a standalone library: it compiles into
stb_truetype's own translation unit and uses its internal types. That has two consequences a
consumer must honour - importing `colr_truetype.props` alone does nothing without `stb.props`, and
every TU that includes `stb_truetype.h` must first include `src/client/stb_config.h`, which switches
stb's vertex type to floats as colr_truetype requires. Getting that wrong is a silent ODR violation,
so the defines live in that one header rather than being repeated per file. The client compiles both
implementations together in `src/client/truetype_implementation.c` - a C file, because
colr_truetype's source is C-only.

### An upstream vendoring guide is input; our rules decide

When a library ships its own "how to vendor" guide (schemata's recommends CMake `add_subdirectory` /
`FetchContent`), follow the rules above and take the guide's constraints into account - never adopt its
recipe wholesale. User, 2026-09-15: "we need to also follow our vendoring standards and rules"; restated
2026-09-16: "the guide it provides uses their own recommended standards, we use ours while taking into
account theirs".

- This solution is MSBuild with opt-in `<lib>.props`, so a CMake recipe cannot be applied as written, but
  the upstream's real constraints are honoured: pin a tag not a branch, the backend is chosen at link
  time, never two MySQL-family archives in one binary, a matching MSVC runtime, the `d` debug postfix.
- Build upstream out of tree from an export of the pinned tag, vendor the prebuilt archives + headers
  per configuration the way `hba` is, write `<lib>.props`, record the pin and the exact build commands in
  a `refresh.md` beside it (as `schemata/refresh.md` does), and add the inventory row above.
- State any deviation from the upstream guide in the report ("prebuilt, not `add_subdirectory`"). An
  agent brief that says `add_subdirectory` means "build from the tag", not "switch build systems".

### Licences

Per rule 4, every library carries its licence text in its own folder. `stb` keeps its canonical
licence at the END OF EACH HEADER; the `LICENSE.txt` there is a copy for discoverability. `zstd`'s
licence sits in `hba/` because that is where `zstd.lib` ships from.

Both `imgui` and `ffmpeg` were vendored here and linked by **no `.vcxproj`**, so their terms
attached to nothing this project distributes. Both were removed on 2026-09-05 at the user's
direction: `imgui` (tracked, 3.0 MB) and `ffmpeg` (untracked, ~98 MB, prebuilt binaries whose
LGPL/GPL terms would have placed real conditions on shipping the game had anything linked them).
Re-vendor either only alongside a project that actually consumes it, and restore its licence
file in the same change set.

### Generating the end-user notices

`src/tools/scripts/gen_third_party_notices.py` compiles the per-library licences into the single
`stage/client/licenses/THIRD-PARTY-NOTICES.txt` the client deploys. Re-run it after adding,
removing or updating any vendored library:

```
python src/tools/scripts/gen_third_party_notices.py
```

The manifest of what to include lives at the top of that script, not here - this table is
documentation, that one is the build input.
