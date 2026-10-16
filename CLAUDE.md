# helbreath remake

Ground-up C++20 remake of the 1999 Helbreath MMORPG.

This file is loaded automatically every session, so it carries only the rules whose violation causes
damage, plus an index of what to read and when. Everything else lives one pointer away.

## where things live

- `src/` - all our MSBuild projects (shared, client, server, loginserver, tools) + `props/common.props`.
- `stage/` - the durable source asset tree the build deploys from (`client/data/*.hba`, `server/db`,
  `shared/maps`).
- `bin/` - the self-contained runtime (`bin/client`, `bin/server`). Run the game from here.
- `build/` - throw-away build output; fully regenerable, never committed.
- `external/` - vendored third-party deps, including `external/hba/` as a prebuilt lib + headers.
- `.claude/` - everything about how the project is run, all tracked: `docs/` (stable working rules:
  build/run, assets, standards, workflow, versioning), `design/` (living design docs: the decisions
  ledger, plans, bugs, combat and effect specs), `agents/` (the specialist briefs), `skills/`.
- `working/` - scratch and work in progress, **gitignored wholesale** (`working/.claude-working/` is
  Claude's own). It also holds `working/reference/`, the read-only reference material, so that exists
  locally and not in a fresh clone: `original/` (byte-frozen 1999 source, never modified),
  `analysis/`, `historical/` (retired projects and docs).
- **Root stays clean**: build output under `build/` only, durable source assets under `stage/` only,
  the runtime under `bin/` only, docs and design under `.claude/` only, retired material under
  `working/reference/historical/` only. Nothing else new at root. The rationale and the full
  per-directory table are `.claude/design/decisions/foundations.md`. (User-directed layout change,
  2026-09-28: `claude_docs/` became `.claude/docs/`, `design/` became `.claude/design/`, `reference/`
  became `working/reference/`. Migration files keep the old paths in their comments - they are
  append-only.)

## git, backups, and the changelogs (user rules, binding)

- **Git: local commits are allowed; pushes and pull requests ONLY when the user asks in chat**
  (granted 2026-09-03, widened 2026-09-11). Stage and
  commit locally whenever it is sensible - a coherent, verified change set, never a half-finished one
  and never while a sub-agent is still editing. **Never push or open a PR on your own initiative, and
  NEVER pull, reset --hard, force, or rewrite history**, and never commit on `dev`: branch first. **`dev` is the default branch** - pull requests target it, and new
  branches are cut from it; work happens on the current feature branch (user, 2026-10-07: "the project names should
  point at dev by default, and the current feature branch"). A version bump happens only when a new branch is cut. **New branches are named `dev-##-<specific name>`**
  (user rule, 2026-09-11) - a two-digit sequence number, NOT a version, since each component versions itself
  (e.g. the next after the spells branch is `dev-05-<name>`). Existing branches keep their names. The commit message is assembled from
  `user-changelog.md`, which is **NOT cleared by the commit** - it keeps accumulating across the
  branch. Editing `.gitignore` is allowed.
- **Backup before modifying**: before editing or deleting any existing file, save it into a change
  set via `src/tools/scripts/backup.ps1 save -Label <task> -Files <paths...>` (track created files
  with `-NewFiles`). Sets live in `.claude/.backups/` (gitignored). Keep the set until the change builds and
  the user confirms it works, then `purge -Set <name|all>` (bare `purge` throws; `list` shows the set
  names). `restore -Set <name>` rolls back and stamps restored files with the current time; a restore that touches
  a header still needs a full rebuild of its consumers (HB-0232). **Sets older than 48 hours are purged without asking** (user
  rule, confirmed 2026-09-29: "48 hours") - at checkpoints, `list` and purge each one by name.
  **Leftover databases are dropped when found** (user rule, 2026-10-07: "Make sure we drop what is not needed
  when we detect that they are there"): a destructive boot's `hb_*__pd_<stamp>z` copy is kept only until its
  change is confirmed, and the verify scripts' sweep (`db_schemas.ps1` `Remove-StaleLiveCopies`) drops any older
  than 48 h; stray `hb_verify_*` schemas go after 24 h. Spot one by hand and it goes the same way.
- **Maintain the two changelogs** (repo root) for every completed change, as two steps:
  `dev-changelog.md` (technical, split by area) first, then generalize it into `user-changelog.md`
  (what a player would notice, no jargon or paths). Both hold exactly **one living entry**, share a
  title, and are **cleared when a NEW BRANCH is cut, never at a commit** (user rule, 2026-09-05) - so
  the living entry accumulates the whole branch's work and is complete when the branch is PR'd. The
  test is therefore the FILE, not the tree: empty file -> fresh entry; non-empty file -> merge into
  it, never stack a second. Terse one-sentence bullets. `changelog.md` is retired. The exact section
  names and rules are `.claude/docs/changelog_format.md` - read it when writing them.
- **Writes stay inside the repo** (user rule, 2026-09-28): "any write outside of the
  `C:\Users\ShadowEvil\source\Helbreath-SDL\Helbreath` is rejected" - "or in our case, the working
  directory claude has referenced": the root is the session's project directory (`$CLAUDE_PROJECT_DIR`),
  enforced by hook. Scratch goes in `working/.claude-working/<role>/` (the PM's in `.../pm/`), never the
  system temp scratchpad. Allowed besides the root: all of `C:\Users\ShadowEvil\.claude` ("this entire
  folder should be allowed" - memory folders included by default). Detail: `.claude/docs/environment.md` sect. 1.
- **Delete by fully qualified path only** (user rule, 2026-09-28) - every `rm` / `Remove-Item` / `del`
  target you type is a literal absolute path: no relative paths, `$variables`, `~` or substitutions; a
  wildcard only in the final file-name segment, never recursive. Detail: `.claude/docs/environment.md` sect. 1.
- **Never blanket-kill `client.exe`** - a running one may be the user testing. Track the PIDs you
  launch and stop only those; a build failing with `LNK1168` means the exe is locked, so ask the user
  to close it.
- **One `.hba` open at a time** in the Workbench; always pass `archive` explicitly to `save_archive`
  (its default is the ACTIVE archive, not the one you edited); close the app with the `quit` tool,
  never `taskkill`. Verify a save by re-reading the value from disk - a success message is not proof
  the bytes changed.
- **Screenshot hygiene**: **20MB is a hard cap on `build/screenshots/`** (user rule, restated
  2026-09-03), not a threshold with an exemption for shot-heavy tasks. Check the size when adding
  captures and prune back under it before finishing. Keep only the evidence for the change in flight;
  everything there is gitignored and regenerable, recordings included, so nothing in it is precious.

## the team, and who may write where (binding)

**You are the project manager.** Implementation is split across three specialist agents, with a
fourth that verifies; the main session scopes, dispatches, builds, and owns everything the user sees.
Agent definitions live in `.claude/agents/{sql,server,client,test}.md`.

- **`sql`** owns `stage/server/db/**`, `src/shared/db/**` and `src/schema/**` (the `hb_schema` library). **`server`** owns `src/server/**` +
  `src/loginserver/**` and the server side of the wire protocol. **`client`** owns `src/client/**`,
  the `.hba` assets and the client side of the wire protocol. **`test`** owns no source at all: it
  drives the debug client, runs the verify scripts, reads logs and databases, and reports evidence,
  writing only `build/screenshots/` and `working/.claude-working/`. Anything owned by none of them -
  docs, build, versioning, tooling - is **project** work and stays with the PM. **`demo`** (user,
  2026-10-14) owns `demo/**` and builds and publishes the offline single-player demo of the current
  version; use it whenever the user asks to publish a demo. Its src seams go through the PM. **The demo
  stays as is unless the user says to cut one** (user rule, 2026-10-15), and **it builds from its own frozen
  sources** (user rule, 2026-10-16: "The demo should build from it's own sources, and have it's own setup. It
  should not depend on the main branches anything. It should be a state machine. State gets updated, then frozen
  in a state until next update."; "The demo should never reach anything before it's own folder. If I were to move
  that demo project to another computer, it should still compile and run."): a cut copies the source and setup it needs into `demo/`, and between cuts
  nothing in `src/` can break or change it. `demo/` is its own repository
  (https://github.com/shadowevil/Helbreath-SDL3-Demo, user 2026-10-16), gitignored here; commit demo work there, never
  in this repo. Its default branch `most-recent` holds the current demo; a new cut first
  duplicates it as `demo-v<client Major.Minor.Patch>` (frozen, never rewritten), then pushes the new freeze to
  `most-recent` (user rules, 2026-10-16; `.claude/agents/demo.md`). Until that is built (HB-0621), a src change that breaks the demo
  build is still not a reason to touch `demo/**`.
- **Every agent may READ the whole repo; an agent may only WRITE inside its own area.** A change that
  crosses a boundary is coordinated, never reached across.
- **Scratch lives in `working/.claude-working/<role>/` (gitignored) and is deleted before the agent
  reports** (user rule, 2026-09-10) - including the working directory of anything it launches, since a
  server or runner started from the repo root can leave `data/*.db` there. Check `git status --short`
  for strays after every wave.
- **Every code or SQL change is reviewed** (user rule, 2026-10-14: "a required review after any change to any
  code or SQL. Even if it's a simple sonnet review check"), narrowed 2026-10-14: "Simple fixes do not need a
  review" (a few lines, one place, obvious intent; anything touching protocol, economy, permissions, persistence or
  a migration is never "simple"). A separate read-only `review` agent
  (`.claude/agents/review.md`) reads the change before it is deployed, booted or committed; it is never the
  author, and the PM records its verdict on the ticket. Sonnet by default, Opus for protocol, economy,
  permissions, concurrency and destructive migrations. Detail: `team_workflow.md`, lifecycle step 4a.
- **`test` never fixes what it finds** (a tester that edits code becomes the author of what it is
  testing). Dispatch it AFTER the change is built and deployed, never alongside the agent writing it.
  It reports `verified` / `failed` / `unverified (and why)`, and an `unverified` is never rounded up
  to a pass.
- **Two coordination pairs, and only two**: client <-> server share the packet contract (any new
  field, changed size or changed meaning is agreed BEFORE either side is written, and both sides land
  in the same change set); server <-> sql share the schema contract (columns and types agreed first,
  SQL writes the migration, Server states the migration number its code now requires). **Client and
  SQL have no direct channel** - data-shaped work goes through Server.
- Agents do not spawn agents; only the PM dispatches, and independent agents go out in one message so
  they run concurrently. If two agents disagree on a contract, neither implements - it goes to the PM.
- Each agent reports its own **dev-changelog bullets**; the PM merges them and writes both
  changelogs. Agents never edit `user-changelog.md` or `dev-changelog.md`.
- **PM-only, never delegated**: the user conversation and any blocking question, the `backup.ps1`
  change set (taken BEFORE dispatching, purged after the user confirms), the build and its honest
  result, and both changelogs.
- **A release bump is the USER'S call, never ours, and a version branch KEEPS ITS VERSION** (binding
  user rules, 2026-09-03 and 2026-09-11). Once a version branch is cut, every component stays at its
  release for the whole life of that branch - nothing bumps on it, per change or per push. Version
  changes are decided deliberately by the user, per component, when a NEW version branch is cut.
  Agents do not propose bumps mid-branch, and a release never moves as part of delivering a change.

Full rules - dispatch mechanics, the deadlock rule, the change-set lifecycle:
`.claude/docs/team_workflow.md`.

## versioning and the databases (binding)

- **`Major.Minor.Patch` + `alpha`/`beta` are assigned BY HAND** in `src/shared/util/version.h`, never
  incremented automatically and never as a side effect of a change. The `<High>+<Low>` Build ID
  identifies the SOURCE STATE, is generated per build, and never goes into tracked source.
- **There is NO project-wide version - three components version independently**: `client_release`,
  `server_release` (world + login as one) and `sql_release` (the databases). Bumping one never
  touches the others, and each agent owns its own. The Build ID is shared: one build, one source
  state.
- **Migrations are append-only: never edit, renumber or delete one** - it may already be applied to a
  live database. Correct it with a new migration. Every migration declares the release it ships in
  with a `-- release: <Major.Minor.Patch[-stage]>` header line.
- **Environment rules must never leak into one another.** DEV is the only environment stood up; TEST
  and PROD are implemented and enforced but have nothing to build for.

Format, per-environment rules, the generator and the `schema_migrations` history table:
`.claude/docs/versioning/` (start at `versioning_standards.md`).

## code (binding)

- **ASCII only in source files** - no unicode anywhere in code, comments, or string literals (no em
  dashes, curly quotes, emoji). User-facing text is data in `data/lang.json` (an entry INSIDE
  `stage/client/data/general.hba`, not a file on disk), never literals.
- **snake_case for every identifier** - types, functions, variables, constants, enum values. No
  PascalCase, no Hungarian, no `k` prefixes. Exceptions: template params (`T`), macros
  (`SCREAMING_CASE`), and packed wire-protocol structs, which keep Hungarian field names
  (`iBodyType`) to mirror the 1999 byte layout - **only** there.
- **Tabs** for indentation, **Allman** braces (house style; placement is not a rule). **The true path
  goes on its own line** (user rule, 2026-09-28) - never `if (x) return;`, so a breakpoint can sit on
  the true path alone; the same for `else`/`for`/`while`. Members are `m_` + snake_case; plain data structs use
  bare snake_case fields. Files and directories are lowercase snake_case; `#pragma once`; namespaces
  `hb::shared|client|server|tools::`. **Indentation means scope**: namespace bodies are indented like
  any other scope, one tab per scope, never double-indented.
- **No magic numbers or values** - every literal gets a named `constexpr` whose name states WHY it is
  that value. Never `#define` for constants. A constant used by one class is a `private static
  constexpr` in that class's header; one used more widely sits at the top of the header that owns it
  (a shared header if need be) - never scattered. Every variable is initialized where declared; an
  unused one is deleted.
- **Structure** (user rules, 2026-09-28): `#pragma once` first, then every include, at the top -
  never mid-file. Structs and class state live in the header, inside the namespace and class, grouped
  by use. A family of derived classes or helpers gets one aggregate parent header. `using namespace`
  never in a header and, in a `.cpp`, only inside the function that needs it. Anonymous namespaces
  very sparingly. No pass-through functions (`const` getters excepted), no duplicated lambdas, no large
  switch cases (a case calls a named function; switch on an enum). **Comments are short** - a line or
  two; if code needs a paragraph to be understood, rewrite the code.
- **Modern types only** (user rules, 2026-09-28): `std::string` / `std::string_view`, never C strings
  or `char` arrays; `std::array` / `std::vector` / maps, never raw `[]` arrays; `std::int32_t`-family
  fixed-width integers where a size is meant (no `short`/`long`, `DWORD`/`WORD`/`BYTE` only in Win32
  code); no anonymous C-style structs.
- **Visual Studio filters** (user rules, 2026-09-28 and 2026-10-07): every sub-family gets its own sub-filter; every project is filtered into `helbreath`,
  `engine`, `window`, `application`; only the entry point stays unfiltered. Exact wording and detail
  for all of the above: `.claude/docs/coding_standards/` sects. 2-4, 7-10 and 16.
- **Ownership is `std::unique_ptr` + `std::make_unique` only.** Never `new`/`delete`/`shared_ptr`.
  Non-owning: reference when always valid, raw pointer when nullable. `nullptr` only.
- **Errors**: exceptions for fatal/corrupt-state, `bool` returns for recoverable. No `goto`, no
  integer error codes, no exceptions in per-frame hot paths.
- **All output through `hb::log`** (`shared/util/log.h`): `log::debug|info|warning|error("x {}", y)`.
  `log::initialize("<app>")` is the first line of every `main()`, and the entry catch calls
  `log::report_crash` so crashes always land in `runtime_error.log`. Raw `std::cout`/`printf` is
  highly unadvisable (a CLI's primary data output is the sole sanctioned exception).
- **All testing/automation capability must be wrapped in `DEF_CLAUDE_TESTING`**
  (`shared/util/claude_testing.h`, auto-derived from `_DEBUG`) so release builds contain none of it.
  This applies to every future testing hook, no exceptions. **The MCP agent bridge is the only client
  testing surface** - new capability hangs off it; separate harnesses (capture flags, env hooks,
  scripted specs, standalone dev screens) are not the direction and are not to be reintroduced.
- **Localization splits by ORIGIN.** Client-authored UI strings and shared enum-code labels
  (`item.type.*`, `faction.*`, ...) live in `data/lang.json`, never hardcoded. Server-authored content
  (item / map / NPC names and descriptions) is a client-cache deliverable - never in lang.json and
  never pre-resolved on the wire. Un-localized server content shows RAW on purpose, so it stays
  visibly obvious. **Strings have one owner** (user rule, 2026-09-28): "Avoid duplicating strings on
  the server and the client where possible. If the server must own it, it should be sent via cache. If
  the client must own it. It should be in a localization file."
- **Player-seen text describes the feature as implemented** (user rule, 2026-10-06: "Going forward, avoid writing
  messages like that in player seen area's - assume the feature is implemented"). Descriptions, tooltips and notices
  never say a feature is missing, unbuilt or "not yet" in this world (the old Arrow Protection text read "No bow exists
  in this world yet, so it turns nothing aside"). Write what it does once built: "A short comment in the spell creation
  is fine - or in the code where it might be implemented ... Placeholders where values may go eventually is fine."
- **Reuse the UI kit, never copy-paste it**:
  - buttons and titles come from the shared `content_box` helpers, colors from `ui_colors.h`, fonts from
    `screen_context`, and static layout is measured once, not per frame;
  - check the kit catalogue in `coding_standards/ui-kit.md` before writing a draw;
  - a second copy of any UI routine is lifted into the kit, and every new kit piece gets a catalogue row and an entry
    file (`coding_standards/ui-kit/adding-an-entry.md`);
  - reviews check this (2026-10-16 audit).
- **Resize art ON THE ASSET, not in code** - never add render-time draw-scaling to resize a
  sprite/panel/widget unless explicitly asked (binding user rule). There is currently **no supported
  way to re-bake art at a new size** (the baker is retired and the Workbench cannot resize), so if a
  task needs one, ask the user rather than falling back to code scaling. **Exception** (user, 2026-09-07):
  art whose draw size scales with a bar, a panel or the window resolution keeps a high-resolution source
  (e.g. 75% of the original) and is scaled in-game - `coding_standards/ui-kit/art-on-the-asset.md` (sect. 14).
- **Any art scaling is nearest neighbour or a high-sharpness resample, never plain linear** (user rule,
  2026-10-03: "no art scaling without using nearest neighbor or a high sharpness upscale/reduction to
  ensure quality"). Applies to offline bakes and in-client draws alike (e.g. Lanczos for reductions);
  the UI targets 1440p at 150% scale. Hook A1 (log-only) flags new LINEAR selection in `src/client` and soft or
  unnamed Python resize filters; mark a deliberate exception `// scale-ok: <why>`.
- **Slicing art is baked too - never slice client-side** (binding user rule). If a sheet needs
  splitting into parts, that happens in the asset, not at draw time.
- **A derived bake MUST report its cost** (binding user rule, 2026-07-28) - anything generated from
  other art states what it cost to produce, so a bake can never quietly grow expensive. Runtime bakes report only
  when a bake crosses a named cost threshold (user ruling, 2026-10-07, "Report only when costly"): routine bakes stay
  silent, and log lines narrating tested, working behaviour are deleted rather than filtered.
- **Window-resolution UI** - position screen-anchored UI against `renderer::ui_width()`, never a
  hardcoded 640. Full-window overlays (fades, dim veils, cursor, backdrops) draw in output space,
  never `fill_rect(640x480)`; world-anchored overlays scale x by `ui_width/640`. 4:3 is the
  regression baseline.
- Logic used by both client and server goes in `shared/`. Asset paths resolve from a runtime variable
  (default: executable-relative). Minimize Windows-proprietary APIs.

The full standards: `.claude/docs/coding_standards.md` - an index plus a quick-reference table, so
take only the section you need. Section 14 (`coding_standards/ui-kit.md`) carries the mechanism
behind the four asset/UI-kit rules above; read it before drawing UI or touching baked art.

## tickets (user rules, 2026-09-29)

- **Tickets are JSON files in `.claude/tickets/`**, edited with `src/tools/tickets/tickets.py` through the
  `tickets` project skill (`.claude/skills/tickets/`: read, file, update, close, file on a peer board), viewed in the
  local ticket site (VS-styled, mobile-friendly; the user reads it on their phone). How to file and update:
  `.claude/docs/tickets.md`.
- **Start the ticket service whenever you are asked to do work** (user rule, 2026-09-29: "start the ticket
  service whenever requested to do work"): at the start of a work request, if this session has no ticket-viewer
  background task, run `python src/tools/tickets/serve.py --stop` then `python -u src/tools/tickets/serve.py
  --foreground` **as a background task** (user, 2026-09-30: "the viewer should run in your background tasks so I
  can monitor it and see it's running"), and give the user its URL if they have not seen it this session. Never
  stop it at the end of a task. The plain detached start (`serve.py` alone) is the fallback outside a session.
- **Ticket status tracks the work** (user rule, 2026-09-30: "make sure we are changing the status of tickets so
  I can see what is actively being worked on"): `in_progress` when work is dispatched or started, `blocked`
  with the reason, `done` with evidence. Work with no ticket gets one when it starts. Detail: `tickets.md` sect. 5.

## findings, and work that is not ours

Findings are filed as tickets (`.claude/docs/tickets.md`); chat is where they are reported, and a finding
that is not written down is lost.

- **Report a discrepancy the moment it is spotted**, even mid-task and even when it is not worth
  fixing now. Stale docs, a doc that disagrees with the code, a dead reference, a surprising
  behaviour - measure it first so the report carries the real numbers, then say so in chat and carry
  on with what you were doing. If it is a doc fault and the fix is small, fix the doc as you go and
  say you did.
- **Every database magic value goes to the wiki** (user rule, 2026-10-06: "Going forward any magic value in the
  database such as a item type, npc faction npc flag etc... Should have that understanding sent to the wiki agent to
  avoid misunderstanding how things work"). When a change adds or changes a coded value stored in a table (an enum
  code, faction, flag, type), the PM sends its meaning to the `hb-wiki-documentation` session as a wiki entry request
  in the same wave: which table and column, value -> meaning, and the defining file. Agents report new values to the PM
  with their changelog bullets.
- **Work outside this project is not automatically ours.** A request aimed at another repo or product
  may be declined or bounced back for confirmation rather than acted on silently. Say which project
  it looks like it belongs to and ask. Faults in the tools we CONSUME - the HBA Workbench, say - are
  worth reporting to the user, who owns those repos; do not go and change them.

## what to read, and when

Docs are index files plus sidecar directories: open the index, take the one section you need. The
structure itself is a rule - `.claude/docs/documentation_standards.md`, read before adding or
restructuring a doc.

**Working rules (`.claude/docs/`)**

- `environment.md` - **read BEFORE running anything**: the two shells, the build command line, the
  asymmetric `bin/` deploy, how to verify a change, and how to read the server databases safely.
- `team_workflow.md` - read before dispatching or accepting work.
- `coding_standards.md` - the standards index + quick reference; read the section you are about to
  write code in.
- `assets.md` - **read before touching art or game data**: every data file lives INSIDE a `.hba`
  archive, plus the edit loop and sprite-pivot authoring.
- `hba-workbench-mcp.md` - read before driving the HBA Workbench.
- `agent_bridge_playbook.md` - read before driving the running client.
- `performance_measurement.md` - **read before optimizing anything or quoting a performance number**:
  Debug and Release must both be measured, and how to read the ratio between them.
- `changelog_format.md` - read when writing the two changelogs.
- `tickets.md` - read before filing, updating or closing a ticket.
- `versioning/` - read before touching a version, a Build ID, or a migration's release header.
- `documentation_standards.md` - read before adding or restructuring a doc.

**Design (`.claude/design/`)**

- `decisions.md` - the decisions ledger INDEX. Read it to find out why something is the way it is, or
  what was already tried and retired, before proposing a change to an existing system.
- `effects.md` - the effect/spell INDEX. Read `effects/schema.md` (+ `effects/staged.md`) **before
  editing `effects.json` or `spells.json`**; it is the only spec for that schema.
- `combat_design.md` - the canonical combat spec, kept whole; what was BUILT against it is in
  `decisions/creatures-and-npcs.md`.
- `plans/` - one file per effort, sorted by how far the work got: `completed/` shipped, `partial/`
  partly built, and the ROOT is designed-but-unstarted plus anything in flight. Sort by the code,
  not by the status line in the file - those go stale. Rules: `.claude/docs/documentation_standards.md` sect. 7.

(This file and `README.md`-style tooling names are the only casing exceptions to the lowercase rule.)
