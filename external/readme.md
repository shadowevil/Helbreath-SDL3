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
| imgui         | source (vendored)         | MIT                      | *nothing* | `imgui/…` |
| ffmpeg        | prebuilt binaries         | LGPL-2.1+ / GPL          | *nothing* | `ffmpeg/…` (gitignored, ~97 MB) |

`colr_truetype` is an EXTENSION to stb_truetype, not a standalone library: it compiles into
stb_truetype's own translation unit and uses its internal types. That has two consequences a
consumer must honour - importing `colr_truetype.props` alone does nothing without `stb.props`, and
every TU that includes `stb_truetype.h` must first include `src/client/stb_config.h`, which switches
stb's vertex type to floats as colr_truetype requires. Getting that wrong is a silent ODR violation,
so the defines live in that one header rather than being repeated per file. The client compiles both
implementations together in `src/client/truetype_implementation.c` - a C file, because
colr_truetype's source is C-only.

### Licences

Per rule 4, every library carries its licence text in its own folder. `stb` keeps its canonical
licence at the END OF EACH HEADER; the `LICENSE.txt` there is a copy for discoverability. `zstd`'s
licence sits in `hba/` because that is where `zstd.lib` ships from.

`imgui` and `ffmpeg` are vendored but **no `.vcxproj` links either**, so their terms attach to
nothing this project distributes - ffmpeg's especially, since LGPL/GPL would place real conditions
on shipping the game. `ffmpeg/LICENSE-NOTE.txt` records that, and what must happen if it is ever
actually used. Both are candidates for removal.

### Generating the end-user notices

`src/tools/scripts/gen_third_party_notices.py` compiles the per-library licences into the single
`stage/client/licenses/THIRD-PARTY-NOTICES.txt` the client deploys. Re-run it after adding,
removing or updating any vendored library:

```
python src/tools/scripts/gen_third_party_notices.py
```

The manifest of what to include lives at the top of that script, not here - this table is
documentation, that one is the build input.
