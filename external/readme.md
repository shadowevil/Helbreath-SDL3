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

| Library       | Kind                      | Layout                                          |
|---------------|---------------------------|-------------------------------------------------|
| sdl3          | prebuilt MSVC binaries    | `sdl3/include/SDL3/*.h`, `sdl3/lib/x64/SDL3.lib + SDL3.dll` |
| miniaudio     | single header (vendored)  | `miniaudio/include/miniaudio.h`                 |
| nlohmann_json | single header (vendored)  | `nlohmann_json/include/nlohmann/json.hpp`       |
