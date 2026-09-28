# mission, repository layout, and toolchain

_Split out of `.claude/design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._

## mission

Modernize the 1999 Helbreath MMORPG (`working/reference/original/` â€” untouched reference; two god files:
`working/reference/original/Client/Game.cpp` ~44k lines, `working/reference/original/HGServer/Game.cpp` ~58k lines) into a new
cross-platform C++20 codebase. **From the ground up**: prior remake artifacts are reference
material only (see `prior-work.md`). Analysis first: no real system code before the
original is documented in `working/reference/analysis/`.

## repository layout

Repo root = `$(SolutionDir)`, contains `helbreath.slnx`.

| path | purpose |
|---|---|
| `src/` | **all our MSBuild projects**: `shared/` (static lib: net, game, util, db), `client/`, `server/`, `loginserver/` (deliberately separate), `tools/` (`handoff_probe`, `scripts`), `props/common.props` (shared MSBuild settings) |
| `.claude/` | how the project is run, all tracked: `docs/` (stable working rules: `coding_standards.md`, `changelog_format.md`, `team_workflow.md` - the PM + sql/server/client/test agent split -, `versioning/`), `design/` (living design docs: `decisions.md` - the decisions INDEX -, `decisions/` with a sidecar dir where a topic has phases, `plans/`, `bugs/`, `combat_design.md`, `effects.md` + `effects/`), `agents/` (the specialist briefs), `skills/` |
| `external/` | third-party libs (opt-in via per-lib `external/<lib>/<lib>.props` import) + `external/hba/` = the `.hba` archive library as a VENDORED prebuilt (headers + `hba.lib`/`zstd.lib`), NOT built here |
| `stage/` | source assets, split for 100% client/server separation: `client/data/*.hba` (the archive set), `server/db/` (migrations), `shared/maps/` (`.map` tiles - each side deploys its own copy). Pipeline/analysis intermediates live under `working/reference/analysis/`, never here |
| `bin/` | self-contained runtime (`bin/client`, `bin/server`): each build deploys assets here and pulls the built exe + dlls out of `build/`; configs/logs persist across rebuilds |
| `working/reference/` | read-only reference, local only because `working/` is gitignored: `original/` (byte-frozen 1999 source, keeps original casing), `analysis/` (original-game docs), `historical/` (retired tooling/docs - see its `README.md`), plus prior-work art/metadata (`png_sprites.7z`, `sprites_final/`, `item_sprite_metadata.json`, `pak_editor_settings/`) |
| `working/` | scratch / work-in-progress, gitignored wholesale (`working/.claude-working/` is Claude's own scratch) |
| `build/` | ALL transient output - bin, obj, tool runs; git-ignored; fully regenerable |

**Root hygiene rule**: build output goes only under `build/`; durable source assets only under
`stage/`; the runtime only under `bin/`; docs and design only under `.claude/`; nothing new ever
lands at repo root. Layout last changed 2026-09-28 (user-directed): `claude_docs/` -> `.claude/docs/`,
`design/` -> `.claude/design/`, `reference/` -> `working/reference/`. C++ include root is
`$(SolutionDir)src` - includes look like `"shared/util/version.h"`. `shared` also resolves
`$(SolutionDir)build\generated`, which holds only the per-build generated Build ID header
(`.claude/docs/versioning/`).

## toolchain & stack

- **C++20** (`std::format`, `std::string_view`, ranges; no raw pointer arithmetic/legacy idioms).
- **MSBuild / .slnx**, VS 2026 Community, toolset v145, **x64 only**.
- **SDL3** â€” window/render/input (chosen over SFML; past SFML vsync-blocking pain).
- **miniaudio** â€” all original audio is plain WAV, even music.
- **nlohmann/json** â€” settings, game data tables, asset manifests. **Never** network packets.
- **sqlite** â€” vendored amalgamation (`external/sqlite/sqlite3.c`); the persistence layer behind
  `shared/db`, linked into the shared static lib.
- **stb_image** - PNG decode (header-only; client + tools), vendored under `external/`.
- Networking: own thin wrapper in `shared/net` over non-blocking TCP. No external net lib.
- Windows-only **for now**, but minimize Windows-proprietary APIs (winsock isolated behind
  `shared/net`; everything else through SDL3/std).
