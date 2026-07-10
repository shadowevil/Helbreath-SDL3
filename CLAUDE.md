# helbreath remake

Ground-up C++20 remake of the 1999 Helbreath MMORPG.

- `src/` — all our MSBuild projects (shared, client, server, loginserver, tools) + `props/common.props`.
- `design/` — living design docs: `decisions.md` (the decisions ledger - architecture, asset pipeline, fidelity strategy; update it when decisions land) plus `decisions/` deep-dives, `plans/`, `combat_design.md`, and `world-composition-trial.md`.
- `claude_docs/` — stable working rules: `coding_standards.md` (full standards, incl. the UI-kit reuse rules §14 and window-resolution UI layout §15; summary below), `changelog_format.md` (exact `changelog.md` entry format; summarized under git/backups below), and `agent_bridge_playbook.md` (how to drive the RUNNING client via the MCP bridge for automated testing: launch, the coordinate model, and the full login / character-creation / movement / combat flow with its gotchas - read before driving the client).
- `stage/` — the durable source asset tree the build deploys from (`client/data/*.hba`, `server/db`, `shared/maps`).
- `bin/` — the self-contained runtime (`bin/client`, `bin/server`); each build deploys assets here and pulls the freshly built exe + dlls out of throw-away `build/`. Run the game from here.
- `build/` — throw-away build output (obj + bin); fully regenerable, never committed.
- `external/` — vendored third-party deps (SDL3, stb, miniaudio, nlohmann_json, sqlite) + `external/hba/` = the `.hba` archive library as a VENDORED prebuilt (headers under `include/hba/` + `hba.lib`/`zstd.lib` under `lib/x64/<config>/`). The client links hba; it is NOT built here. Source of truth is the standalone hba-lib repo; refresh the vendored headers+libs from there.
- `reference/` — read-only reference material, never consumed by the build: `original/` (byte-frozen 1999 source; never modified or restyled), `analysis/` (documentation of the original game source), `historical/` (retired projects, scripts, and docs superseded by the .hba pipeline - assetc, paktool, mapedit, the pak-bake scripts, and executed/shipped plan docs; see `reference/historical/README.md`), plus prior-work art/metadata (png_sprites.7z, sprites_final, ConvertPAK2 settings).
- `working/` — scratch and work-in-progress area (`working/.claude-working/` is Claude's own scratch, gitignored).
- Root stays clean: build output under `build/` only; durable source assets under `stage/` only; the runtime under `bin/` only; retired material under `reference/historical/` only; nothing else new at root.

Build: `& "C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe" helbreath.slnx /p:Configuration=Debug /p:Platform=x64 /m /v:minimal /nologo` → outputs in `build/bin/x64/debug/`. The client supports `--frames N` for unattended runs.

## git, backups, and changelog (user rules, binding)

- **Git: read-only commands only** (`status`, `log`, `diff`, `show`, `blame`). NEVER stage, commit, push, pull, reset, checkout, or branch — the user owns all writes to git. Editing `.gitignore` is allowed.
- **Backup before modifying**: before editing or deleting any existing file, save it into a change set via `src/tools/scripts/backup.ps1 save -Label <task> -Files <paths...>` (track created files with `-NewFiles`). Sets live in `.backups/` (gitignored). Keep the set until the change builds and the user confirms it works, then `purge`. `restore -Set <name>` rolls back.
- **Screenshot hygiene**: `build/screenshots/` gets cleared when it exceeds ~20MB, unless the current task is expected to produce many screenshots. Check size when adding captures.
- **Maintain `changelog.md`** (repo root) for every completed change: it always holds exactly **one living entry** for everything pending since the last commit (run `git status --porcelain` first — clean tree -> fresh entry; dirty tree with a non-empty file -> merge into the existing entry, never stack a second). **Keep it short and concise** — terse one-sentence bullets and a brief one-to-two-sentence summary; record what changed for a non-coder, never how it was built. Exact entry format and rationale in `claude_docs/changelog_format.md`.

## coding standards (summary — full version in claude_docs/coding_standards.md)

- **ASCII only in source files** — no unicode anywhere in code, comments, or string literals (no em dashes, curly quotes, emoji). User-facing text is data in `stage/client/data/lang.json`, never literals.
- **snake_case for every identifier** — types, functions, variables, constants, enum values. No PascalCase, no Hungarian, no `k` prefixes. Exceptions: template params (`T`), macros (`SCREAMING_CASE`).
- **Tabs** for indentation. **Allman braces**. One-liner `if (x) return y;` allowed when condition+body fit one line.
- Members: `m_` + snake_case. Plain data structs: bare snake_case fields, no `m_`. Names self-documenting — `mouse_x` not `ms_x`, `direction` not `dir`.
- Constants: `constexpr` snake_case in appropriate scope. Never `#define`. **No magic numbers** — every literal gets a name.
- Namespaces: `hb::shared::` / `hb::client::` / `hb::server::` / `hb::tools::`. Files: lowercase snake_case (repo-wide lowercase rule). `#pragma once`. No `using namespace` in headers.
- Include order (blank-line separated): own header → project → shared → third-party (`<SDL3/SDL.h>`) → std → platform.
- Ownership: `std::unique_ptr` + `std::make_unique` only. Never `new`/`delete`/`shared_ptr`. Non-owning: reference when always valid, raw pointer when nullable. `nullptr` only.
- Errors: exceptions for fatal/corrupt-state, `bool` returns for recoverable. No `goto`, no integer error codes. No exceptions in per-frame hot paths.
- Comments: `//` only; explain *why*, not *what*. `switch` always has `default`. Early returns over nesting. `override` without redundant `virtual`.
- **Wire-protocol exception**: packed network structs keep Hungarian field names (`iBodyType`) to mirror the 1999 byte layout — only there.
- JSON keys in authored data files: snake_case. **Localization splits by ORIGIN**: client-authored UI strings + shared enum-code labels (item.type.*, faction.*, ...) live in `stage/client/data/lang.json` (string IDs → per-locale values, `enUS` default), never hardcoded; server-authored content (item / map / NPC names + descriptions) is a client-cache deliverable — never in lang.json and never pre-resolved on the wire. Interim (no cache yet): the wire carries the INTERNAL name and the client shows it RAW (no display transform), so un-localized server content stays visibly obvious until the cache lands.
- **All output through `hb::log`** (`shared/util/log.h`, the first shared client/server component): `log::debug|info|warning|error("x {}", y)` format-style. Console = short timestamp + colored level; `<app>.log` = full date+time. Crashes always land in `runtime_error.log`: `log::initialize("<app>")` is the first line of every `main()`, entry catch calls `log::report_crash`. Raw `std::cout`/`printf` highly unadvisable (CLI primary data output is the sole sanctioned exception).
- Logic used by both client and server goes in `shared/`. Asset paths resolve from a runtime variable (default: executable-relative). Minimize Windows-proprietary APIs.
- **All testing/automation capabilities** (CLI test flags, autotest hooks, dev screens, capture tooling) **must be wrapped in `DEF_CLAUDE_TESTING`** (`shared/util/claude_testing.h`, auto-derived from `_DEBUG`) so release builds contain none of them. This applies to every future testing hook, no exceptions.
- **Reuse the UI kit, never copy-paste it** — draw buttons/titles with the shared `content_box` helpers (`draw_kit_button`, `draw_content_box_title`, `draw_standalone_title_plate`), take colors from `ui_colors.h` and fonts from `screen_context`, and measure static layout once (not per frame). Full rules in `claude_docs/coding_standards.md` §14.
- **Resize art ON THE ASSET, not in code** — to make a sprite/panel/widget bigger or smaller, re-bake the affected frames at the new size via the assetc recipe (per-frame/per-sprite `scale`); never add render-time draw-scaling to resize art unless explicitly asked. (Binding user rule; `claude_docs/coding_standards.md` §14.)
- **Window-resolution UI** — position screen-anchored UI against `renderer::ui_width()`, never a hardcoded 640 (the UI view is 480 tall; its width fills the window for the in-game screen, stays 640/centred for menus, per `screen::fills_ui()`). Full-window overlays (fades, dim veils, cursor, backdrops) draw in output space (`begin_overlay`/`fill_output`), never `fill_rect(640x480)`; world-anchored overlays (nameplates, damage numbers) scale x by `ui_width/640`. 4:3 is the regression baseline. Full rules in `claude_docs/coding_standards.md` §15.

(This file and `README.md`-style tooling names are the only casing exceptions to the lowercase rule.)
