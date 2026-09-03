# helbreath remake

Ground-up C++20 remake of the 1999 Helbreath MMORPG.

- `src/` — all our MSBuild projects (shared, client, server, loginserver, tools) + `props/common.props`.
- `design/` — living design docs: `decisions.md` (the decisions ledger - architecture, asset pipeline, fidelity strategy; update it when decisions land) plus `decisions/` deep-dives, `plans/`, `combat_design.md`, and `effects.md` (the ONLY spec for the effect/spell JSON schema, staged effects, tile patterns and pivot authoring - read it before editing `effects.json` or `spells.json`).
- `claude_docs/` — stable working rules: `environment.md` (build/run/verify, the shells, the deploy chain, the DBs - read before running anything), `assets.md` (all game data lives inside the `.hba` archives; the archive→data map, the edit loop, pivot authoring), `coding_standards.md` (full standards, incl. the UI-kit reuse rules §14 and window-resolution UI layout §15; summary below), `versioning/` (the versioning standard - release numbering, Build IDs, and the per-environment build rules; see below), `changelog_format.md` (exact entry format for the two changelogs; summarized under git/backups below), `team_workflow.md` (the SQL / Server / Client agent split, who owns what, how they coordinate - read before dispatching or accepting work; see below), `agent_bridge_playbook.md` (drive the RUNNING client over the MCP bridge - read before driving it), and `hba-workbench-mcp.md` (drive the HBA Workbench to edit `.hba` archives).
- `stage/` — the durable source asset tree the build deploys from (`client/data/*.hba`, `server/db`, `shared/maps`).
- `bin/` — the self-contained runtime (`bin/client`, `bin/server`); each build deploys assets here. Run the game from here. NOTE the exe deploy is asymmetric: the CLIENT exe refreshes every build, but the server/loginserver exes move only when `dev_servers.ps1` restarts — see `claude_docs/environment.md` §2.
- `build/` — throw-away build output (obj + bin); fully regenerable, never committed.
- `external/` — vendored third-party deps (SDL3, stb, miniaudio, nlohmann_json, sqlite) + `external/hba/` = the `.hba` archive library as a VENDORED prebuilt (headers under `include/hba/` + `hba.lib`/`zstd.lib` under `lib/x64/<config>/`). The client links hba; it is NOT built here. Source of truth is the standalone hba-lib repo; refresh the vendored headers+libs from there.
- `reference/` — read-only reference material, never consumed by the build, and **gitignored** (it exists locally, not in a fresh clone): `original/` (byte-frozen 1999 source; never modified or restyled), `analysis/` (documentation of the original game source), `historical/` (retired projects, scripts, and docs superseded by the .hba pipeline - assetc, assetpack, paktool, mapedit, the pak-bake scripts, and executed/shipped plan docs; see `reference/historical/README.md`), plus prior-work art/metadata (png_sprites.7z, sprites_final, `pak_editor_settings/`).
- `working/` — scratch and work-in-progress area (`working/.claude-working/` is Claude's own scratch, gitignored).
- Root stays clean: build output under `build/` only; durable source assets under `stage/` only; the runtime under `bin/` only; retired material under `reference/historical/` only; nothing else new at root.

Build: `& "C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe" helbreath.slnx /p:Configuration=Debug /p:Platform=x64 /m /v:minimal /nologo` → outputs in `build/bin/x64/debug/`. The client has no unattended-capture flags — the agent bridge is the only way to test it. Build/run/verify details, including the asymmetric `bin/` deploy: `claude_docs/environment.md`.

## git, backups, and changelog (user rules, binding)

- **Git: local commits are allowed; PUSHING is the user's alone** (granted 2026-09-03). Stage and commit locally whenever it is sensible - a coherent, verified change set, never a half-finished one and never while a sub-agent is still editing. **NEVER push, pull, reset --hard, force, or rewrite history**, and never commit on `master`: branch first. The commit message is assembled from `user-changelog.md`, and **both changelogs are cleared as part of committing** (see below). Editing `.gitignore` is allowed.
- **Backup before modifying**: before editing or deleting any existing file, save it into a change set via `src/tools/scripts/backup.ps1 save -Label <task> -Files <paths...>` (track created files with `-NewFiles`). Sets live in `.backups/` (gitignored). Keep the set until the change builds and the user confirms it works, then `purge -Set <name|all>` (bare `purge` throws; `list` shows the set names). `restore -Set <name>` rolls back.
- **Screenshot hygiene**: `build/screenshots/` gets cleared when it exceeds ~20MB, unless the current task is expected to produce many screenshots. Check size when adding captures. Prune only your own renders — the user's recordings live here too.
- **One `.hba` open at a time** in the Workbench; always pass `archive` explicitly to `save_archive` (its default is the ACTIVE archive, not the one you edited); close the app with the `quit` tool, never `taskkill`. Verify a save by re-reading the value from disk — a success message is not proof the bytes changed.
- **Never blanket-kill `client.exe`** — a running one may be the user testing. Track the PIDs you launch and stop only those; a build failing with `LNK1168` means the exe is locked, so ask the user to close it.
- **Maintain the two changelogs** (repo root) for every completed change, as two steps. `user-changelog.md` is the end-user record — generalized fixes, additions and changes under `**Fixed**` / `**Added**` / `**Changed**` / `**Removed**`, no jargon or paths. `dev-changelog.md` is the technical record of the same set, split `### SQL` / `### Server (login/world)` / `### Client` / `### Project`, each with the same category sub-groups. Both hold exactly **one living entry**, share a title, and are **cleared at each commit** (run `git status --porcelain` first — clean tree -> fresh entries; dirty tree with a non-empty file -> merge into the existing entry, never stack a second). Write the dev entry first, then generalize it into the user entry. Terse one-sentence bullets throughout. `changelog.md` is retired. Exact format and rationale in `claude_docs/changelog_format.md`.

## the team (binding — full rules in `claude_docs/team_workflow.md`)

**You are the project manager.** Implementation is split across three specialist agents, with a
fourth that verifies; the main session scopes, dispatches, builds, and owns everything the user
sees. Agent definitions live in `.claude/agents/{sql,server,client,test}.md`.

- **`sql`** owns `stage/server/db/**` and `src/shared/db/**` — schema, migrations, seed data, the
  access layer. **`server`** owns `src/server/**` + `src/loginserver/**` and the server side of the
  wire protocol. **`client`** owns `src/client/**`, the `.hba` assets and the client side of the wire
  protocol. Anything owned by none of them — docs, build, versioning, tooling — is **project**
  work and stays with the PM.
- **`test`** owns no source at all — it drives the debug client over the MCP bridge, runs the verify
  scripts, reads the logs and databases, and reports evidence; it writes only `build/screenshots/`
  and `working/.claude-working/`. **It never fixes what it finds** (a tester that edits code becomes
  the author of what it is testing); findings come back to the PM, which routes them. Dispatch it
  AFTER the change is built and deployed, and never alongside the agent writing that change. It
  reports `verified` / `failed` / `unverified (and why)`, and an `unverified` is never rounded up to
  a pass.
- **Every agent may READ the whole repo; an agent may only WRITE inside its own area.** A change that
  crosses a boundary is coordinated, never reached across.
- **Two coordination pairs, and only two**: client <-> server share the packet contract (any new
  field, changed size or changed meaning is agreed BEFORE either side is written, and both sides land
  in the same change set); server <-> sql share the schema contract (columns and types agreed first,
  SQL writes the migration, Server states the migration number its code now requires). **Client and
  SQL have no direct channel** — data-shaped work goes through Server.
- Agents do not spawn agents; only the PM dispatches, and independent agents go out in one message so
  they run concurrently. If two agents disagree on a contract, neither implements — it goes to the PM.
- Each agent reports its own **dev-changelog bullets**; the PM merges them and writes both changelogs.
  Agents never edit `user-changelog.md` or `dev-changelog.md`.
- **PM-only, never delegated**: the user conversation and any blocking question, the `backup.ps1`
  change set (taken BEFORE dispatching, purged after the user confirms), the build and its honest
  result, and both changelogs.
- **A release bump is the USER'S call, never ours** (binding user rule, 2026-09-03). An agent may
  PROPOSE one for its own component in its report; the PM relays the proposal and applies it only
  after the user explicitly approves. Never bump a release as part of delivering a change, and never
  treat an agent's proposal as authorization.

## versioning (binding — full standard in `claude_docs/versioning/`)

- **Version format**: `Major.Minor.Patch[-alpha|-beta]:<CHANNEL>.<High>+<Low>`, e.g.
  `0.0.1-alpha:DEV.36941+45247`. Production alone omits its channel label.
- **The two halves are different things.** `Major.Minor.Patch` + `alpha`/`beta` describe the
  SIGNIFICANCE of a release and are assigned BY HAND in `src/shared/util/version.h` — never
  incremented automatically, and never as a side effect of a change. The `<High>+<Low>` Build ID
  identifies the SOURCE STATE and is generated per build; it never goes into tracked source.
- **There is NO project-wide version — three components version independently**: `client_release`,
  `server_release` (world + login as one) and `sql_release` (the databases), each its own line in
  `version.h`. Bumping one never touches the others, and each agent owns its own. Every accessor
  names its component (`version_string(component::client)`); there is no no-argument form. The
  Build ID is NOT split — one build, one source state, so all three share it.
- **DEV is the only environment stood up.** It is the default, may build from a dirty tree, and
  fingerprints that tree deterministically. TEST and PROD are implemented and enforced but have
  nothing to build for: both refuse a dirty tree, a non-Release configuration, or a missing
  fresh-source assertion. **Environment rules must never leak into one another.**
- Build IDs come from `src/tools/scripts/gen_build_id.ps1` via `shared.vcxproj`'s `GenerateBuildId`
  target, into `build/generated/build_id_generated.h` (gitignored). Read
  `claude_docs/versioning/implementation.md` before touching any of it.
- **Databases carry the standard too.** Every migration declares the release it ships in with a
  `-- release: <Major.Minor.Patch[-stage]>` header line, and every applied migration is recorded in the
  `schema_migrations` table present in world, player and gamedata — version, release, description,
  checksum, when it was applied and the Build ID that applied it. Migrations are **append-only**: never
  edit, renumber or delete one, correct it with a new one.

## findings, and work that is not ours

There is no issue tracker on this project. Chat is the only channel, so a finding that is not
written down is lost.

- **Report a discrepancy the moment it is spotted**, even mid-task and even when it is not worth
  fixing now. Stale docs, a doc that disagrees with the code, a dead reference, a surprising
  behaviour - measure it first so the report carries the real numbers, then say so in chat and carry
  on with what you were doing. If it is a doc fault and the fix is small, fix the doc as you go and
  say you did.
- **Work outside this project is not automatically ours.** A request aimed at another repo or
  product may be declined or bounced back for confirmation rather than acted on silently. Say which
  project it looks like it belongs to and ask. Faults in the tools we CONSUME - the HBA Workbench,
  say - are worth reporting to the user, who owns those repos; do not go and change them.

## coding standards (summary — full version in claude_docs/coding_standards.md)

- **ASCII only in source files** — no unicode anywhere in code, comments, or string literals (no em dashes, curly quotes, emoji). User-facing text is data in `data/lang.json` (an entry INSIDE `stage/client/data/general.hba`, not a file on disk — see `claude_docs/assets.md`), never literals.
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
- JSON keys in authored data files: snake_case. **Localization splits by ORIGIN**: client-authored UI strings + shared enum-code labels (item.type.*, faction.*, ...) live in `data/lang.json` (an entry INSIDE `stage/client/data/general.hba`, not a file on disk — see `claude_docs/assets.md`) (string IDs → per-locale values, `enUS` default), never hardcoded; server-authored content (item / map / NPC names + descriptions) is a client-cache deliverable — never in lang.json and never pre-resolved on the wire. The cache HAS shipped (`src/client/content_cache.{h,cpp}`); the wire still carries the INTERNAL name, which the client now resolves through the cache and shows RAW only as a fallback, so anything un-localized stays visibly obvious.
- **All output through `hb::log`** (`shared/util/log.h`, the first shared client/server component): `log::debug|info|warning|error("x {}", y)` format-style. Console = short timestamp + colored level; `<app>.log` = full date+time. Crashes always land in `runtime_error.log`: `log::initialize("<app>")` is the first line of every `main()`, entry catch calls `log::report_crash`. Raw `std::cout`/`printf` highly unadvisable (CLI primary data output is the sole sanctioned exception).
- Logic used by both client and server goes in `shared/`. Asset paths resolve from a runtime variable (default: executable-relative). Minimize Windows-proprietary APIs.
- **All testing/automation capabilities must be wrapped in `DEF_CLAUDE_TESTING`** (`shared/util/claude_testing.h`, auto-derived from `_DEBUG`) so release builds contain none of them. This applies to every future testing hook, no exceptions. **The MCP agent bridge is the only client testing surface** — new capability hangs off it; separate harnesses (capture flags, env hooks, scripted specs, standalone dev screens) are not the direction and are not to be reintroduced.
- **Reuse the UI kit, never copy-paste it** — draw buttons/titles with the shared `content_box` helpers (`draw_kit_button`, `draw_content_box_title`, `draw_standalone_title_plate`), take colors from `ui_colors.h` and fonts from `screen_context`, and measure static layout once (not per frame). Full rules in `claude_docs/coding_standards.md` §14.
- **Resize art ON THE ASSET, not in code** — never add render-time draw-scaling to resize a sprite/panel/widget unless explicitly asked. (Binding user rule; `claude_docs/coding_standards.md` §14.) NOTE the baker this rule was written for is retired (`assetc`/`assetpack` → `reference/historical/`) and the Workbench cannot resize, so there is currently **no supported way to re-bake art at a new size** — if a task needs one, ask the user rather than falling back to code scaling. See `claude_docs/assets.md` §4.
- **Window-resolution UI** — position screen-anchored UI against `renderer::ui_width()`, never a hardcoded 640 (the UI view is 480 tall; its width fills the window for the in-game screen, stays 640/centred for menus, per `screen::fills_ui()`). Full-window overlays (fades, dim veils, cursor, backdrops) draw in output space (`begin_overlay`/`fill_output`), never `fill_rect(640x480)`; world-anchored overlays (nameplates, damage numbers) scale x by `ui_width/640`. 4:3 is the regression baseline. Full rules in `claude_docs/coding_standards.md` §15.

(This file and `README.md`-style tooling names are the only casing exceptions to the lowercase rule.)
