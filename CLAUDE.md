# helbreath remake

Ground-up C++20 remake of the 1999 Helbreath MMORPG.

This file is loaded automatically every session, so it carries only the rules whose violation causes
damage, plus an index of what to read and when. Everything else lives one pointer away. Machine-wide
rules live in `~/.claude/CLAUDE.md` and are not repeated here.

## where things live

- `src/` - all our MSBuild projects (shared, client, server, loginserver, tools) + `props/common.props`.
- `stage/` - the durable source asset tree the build deploys from (`client/data/*.hba`, `server/db`,
  `shared/maps`).
- `bin/` - the self-contained runtime (`bin/client`, `bin/server`). Run the game from here.
- `build/` - throw-away build output; fully regenerable, never committed.
- `external/` - vendored third-party deps, including `external/hba/` as a prebuilt lib + headers.
- `.claude/` - everything about how the project is run, all tracked: `docs/` (stable working rules),
  `design/` (the decisions ledger, plans, bugs, combat and effect specs), `agents/` (the specialist briefs), `skills/`.
- `working/` - **gitignored wholesale**. It holds `working/reference/`, the read-only reference material, so
  that exists locally and not in a fresh clone: `original/` (byte-frozen 1999 source, never modified),
  `analysis/`, `historical/` (retired projects and docs). Scratch lives in `.claude/scratch/` (gitignored).
- **Root stays clean**: build output under `build/` only, durable source assets under `stage/` only,
  the runtime under `bin/` only, docs and design under `.claude/` only, retired material under
  `working/reference/historical/` only. Nothing else new at root. Rationale, the per-directory table and the
  2026-09-28 layout move: `.claude/design/decisions/foundations.md`.

## git, backups, and the changelogs (user rules, binding)

- **Git: local commits are allowed** (granted 2026-09-03, widened 2026-09-11). Commit a coherent, verified
  change set, never a half-finished one and never while a sub-agent is still editing. Never commit on `dev`:
  branch first. Editing `.gitignore` is allowed. (Push, PR and history rules: global CLAUDE.md.)
- **`dev` is the default branch** - PRs target it, new branches are cut from it, work happens on the current
  feature branch (user, 2026-10-07: "the project names should point at dev by default, and the current feature
  branch"). **New branches are named `dev-##-<specific name>`** (user rule, 2026-09-11) - a two-digit sequence
  number, NOT a version. Existing branches keep their names. **After a merge into `dev`, delete the feature
  branch locally and on the remote** (user rule, 2026-10-20: "Whenever we merge into dev, always remove the local and
  remote feature branches"), then work from an updated `dev` until the next branch is cut.
- **Backup before modifying**: save existing files into a `src/tools/scripts/backup.py` change set before editing or
  deleting (verbs, restore caveat: `environment.md` sect. 1.3); keep it until the change builds and the user
  confirms, then purge. **Sets older than 48 hours are purged without asking** (user rule, confirmed 2026-09-29:
  "48 hours"). **Git counts as the backup** (user rule, 2026-10-22: "Backups that can be retrieved from git should be
  fine to not backup as long as there is a way to retrieve the previous edit"): a tracked, clean file needs no copy
  (`git show HEAD:<path>`); back up only untracked or ignored files, files with uncommitted edits, and databases.
  Deletes follow the global rule; quoting and the `.claude*` workaround: `environment.md` sect. 1.4.
- **Leftover databases are dropped when found** (user rule, 2026-10-07: "Make sure we drop what is not needed
  when we detect that they are there"): `__pd_` copies once their change is confirmed (48 h sweep), stray
  `hb_verify_*` schemas after 24 h. Mechanism: `environment.md` sect. 1.3.
- **Maintain the two changelogs** (repo root) for every completed change: `dev-changelog.md` (technical) first,
  then `user-changelog.md` (what a player would notice). Each holds exactly **one living entry**, cleared **when a
  NEW BRANCH is cut, never at a commit** (user rule, 2026-09-05); the commit message is assembled from
  `user-changelog.md`. Format and the merge-not-stack test: `.claude/docs/changelog_format.md`.
- **Never blanket-kill `client_d.exe` (Debug) or `client.exe` (Release)** - a running one may be the user testing;
  `LNK1168` = the exe is locked, so check `Get-Process` before asking the user to close it.
- **One `.hba` open at a time, and the Workbench STAYS OPEN** (user, 2026-10-14: "once the workshop is open, do
  not close the workshop. Leave it open, open the hba files in the same workshop."): reuse the running instance,
  `close_archive` / `open_archive` between files, launch it only if it is not running, never `quit` or `taskkill`
  it. Always pass `archive` explicitly to `save_archive` (its default is the ACTIVE archive). Verify a save by
  re-reading the value from disk - a success message is not proof the bytes changed.
- **20MB is a hard cap on `build/screenshots/`** (user rule, restated 2026-09-03; the documented exception to the
  scratch layout, 2026-10-20), with no exemption for shot-heavy tasks: prune back under it before finishing; nothing
  in it is precious.

## the team, and who may write where (binding)

**You are the project manager.** Three specialist agents implement, a fourth verifies; the main session scopes,
dispatches, builds, and owns everything the user sees. Briefs: `.claude/agents/{sql,server,client,test,review}.md`
(the client role also has `client-assets.md` for art and `.hba` work: same ownership, never both at once).

- **`sql`** owns `stage/server/db/**`, `src/shared/db/**` and `src/schema/**`. **`server`** owns `src/server/**` +
  `src/loginserver/**` and the server side of the wire protocol. **`client`** owns `src/client/**`, the `.hba`
  assets and the client side of the wire protocol. **`test`** owns no source: it writes only `build/screenshots/`
  and `.claude/scratch/test/`. Docs, build, versioning and tooling are **project** work and stay with the PM.
- **Every agent may READ the whole repo; an agent may only WRITE inside its own area.** A change that
  crosses a boundary is coordinated, never reached across.
- **The offline demo is not part of this project** (user, 2026-10-16: "Demo repo moved, no longer part of your
  project"): it lives in https://github.com/shadowevil/Helbreath-SDL3-Demo.
- **Scratch lives in `.claude/scratch/<role>/<task>/` and is deleted before the agent reports** (user rule,
  2026-09-10), including the working directory of anything it launches. Check `git status --short` after every
  wave. Detail: `environment.md` sect. 1.2.
- **Every code or SQL change is reviewed** (user rule, 2026-10-14: "a required review after any change to any
  code or SQL. Even if it's a simple sonnet review check"), narrowed 2026-10-14: "Simple fixes do not need a
  review" (a few lines, one place, obvious intent; protocol, economy, permissions, persistence, security,
  concurrency or a migration is never "simple"). The review happens before deploy, boot or commit.
  Model choice: `team_workflow/3.1-one-agent-per-role-and-model.md`; step 4a: `team_workflow/8-lifecycle.md`.
- **`test` is dispatched AFTER the change is built and deployed.**
- **Parallel work runs in worktrees off one integration branch; the PM commits in them and merges back** (user
  rulings, 2026-11-08). DEV boots and live tests run only from the integration branch. Detail:
  `team_workflow/2-project-manager.md`.
- **Two coordination pairs, and only two**: client <-> server (packet contract) and server <-> sql (schema
  contract), each agreed BEFORE either side is written; client and SQL have no direct channel. Detail:
  `team_workflow/4-coordination-pairs.md`.
- Independent agents go out in one message so they run concurrently. If two agents disagree on a contract, neither implements - it goes to the PM.
- Agents report **dev-changelog bullets**; only the PM writes the changelogs.
- **PM-only, never delegated**: the user conversation and any blocking question, the `backup.py` change set
  (taken BEFORE dispatching), the build and its honest result, and both changelogs.
- **A release bump is the USER'S call, never ours, and a version branch KEEPS ITS VERSION** (binding user rules,
  2026-09-03 and 2026-09-11): nothing bumps mid-branch, per change or per push; versions change only when the user
  cuts a NEW branch, per component. Agents never propose bumps.

Dispatch mechanics: `.claude/docs/team_workflow/3.1-one-agent-per-role-and-model.md` (3.2-3.4 alongside); the deadlock rule: `team_workflow/4-coordination-pairs.md`; the change-set lifecycle: `team_workflow/8-lifecycle.md`.

## versioning and the databases (binding)

- **`Major.Minor.Patch` + `alpha`/`beta` are assigned BY HAND** in `src/shared/util/version.h`, never
  incremented automatically. The `<High>+<Low>` Build ID is generated per build and never goes into tracked source.
- **There is NO project-wide version**: `client_release`, `server_release` (world + login) and `sql_release`
  version independently; bumping one never touches the others.
- **Migrations are append-only: never edit, renumber or delete one** - it may already be applied to a
  live database. Correct it with a new migration. Every migration carries a `-- release: <Major.Minor.Patch[-stage]>`
  header line.
- **Environment rules must never leak into one another.** DEV is the only environment stood up.

Detail: `.claude/docs/versioning/` (start at `versioning_standards.md`).

## code (binding)

One line per rule here; the mechanism and examples are in `.claude/docs/coding_standards.md` (quick-reference
table) and its sections - read the section you are about to write code in.

- **ASCII only in source files** - code, comments and string literals.
- **Authored JSON is formatted: tab indentation, no empty lines, one line ending throughout** (user rule,
  2026-10-22: "when authoring any json, this below is unacceptable. it should look formatted properly with tabs
  and no empty lines"). Writers set `indent="\t"` and control newlines; mechanism: `coding_standards` sect. 12.
- **snake_case for every identifier**; exceptions: template params, `SCREAMING_CASE` macros, and packed wire
  structs' Hungarian fields - **only** there. Members `m_`; files lowercase snake_case; `#pragma once`.
- **Tabs, Allman braces; the true path goes on its own line** (user rule, 2026-09-28) - never `if (x) return;`.
  **Indentation means scope**: namespace bodies are indented one tab, like any scope (user rule, 2026-09-28).
- **No magic numbers or values** - every literal is a named `constexpr` stating WHY; never `#define` constants;
  every variable initialized where declared.
- **Structure** (user rules, 2026-09-28): includes at the top only; class state in the header; no `using namespace`
  in headers; no pass-through functions, duplicated lambdas or large switch cases; **comments are short**.
- **Modern types only** (user rules, 2026-09-28): `std::string`/`string_view`, `std::array`/`vector`, fixed-width
  integers; no C strings, raw arrays or anonymous C-style structs.
- **Visual Studio filters** (user rules, 2026-09-28 and 2026-10-07): every sub-family gets its own sub-filter;
  projects filter into `helbreath`, `engine`, `window`, `application`.
- **Ownership is `std::unique_ptr` + `std::make_unique` only.** Never `new`/`delete`/`shared_ptr`.
- **Errors**: exceptions for fatal/corrupt state, `bool` for recoverable; no `goto`, no integer error codes, no
  exceptions in per-frame hot paths.
- **All output through `hb::log`**; `log::initialize("<app>")` first in every `main()`, crashes via
  `log::report_crash`. Raw `std::cout`/`printf` only for a CLI's primary data output.
- **All testing/automation capability is wrapped in `DEF_CLAUDE_TESTING`** (`shared/util/claude_testing.h`) so
  shipped release builds contain none of it. A Release build MAY carry the tooling for a measurement, but it is reverted immediately after, no exceptions (user rule, 2026-10-24). **The MCP agent bridge is the only client testing surface** -
  no capture flags, env hooks, scripted specs or standalone dev screens.
- **Localization splits by ORIGIN.** Client UI strings and enum-code labels live in `data/lang.json` (inside
  `stage/client/data/general.hba`), never literals; server content (item / map / NPC names) is a client-cache
  deliverable, never in lang.json, never pre-resolved on the wire, shown RAW when un-localized.
- **No raw keys** (user rule, 2026-10-17: "no raw keys, it should have been part of the process when you created
  the raw key"): a new lang key gets its `lang.json` entry in the same change that first uses it (every client build runs `src/tools/scripts/check_lang_keys.py` and fails on a raw key).
- **Strings have one owner** (user rule, 2026-09-28): "Avoid duplicating strings on the server and the client where
  possible. If the server must own it, it should be sent via cache. If the client must own it. It should be in a
  localization file."
- **Player-seen text describes the feature as implemented** (user rule, 2026-10-06: "Going forward, avoid writing
  messages like that in player seen area's - assume the feature is implemented"); never "not yet" (the old Arrow Protection text read "No bow exists in this
  world yet, so it turns nothing aside"). The gap goes in a comment instead: "A short comment in the spell creation
  is fine - or in the code where it might be implemented ... Placeholders
  where values may go eventually is fine." Stand-in UI for an unbuilt system looks like a placeholder ("Skill 1",
  dashes; a "Placeholder" stamp is fine), never invented content (user, 2026-10-14: "in the future placeholder skills
  should be that, placeholders").
- **Chat-command options are `--` flags** (user rule, 2026-10-23: "the universal sign for a parameter command is
  --<action>"): switches are `--force`, `--on` / `--off`, `--true` / `--false`, never a positional on/off or a single
  dash; required values (item, spell, player) go inline in order, and an optional value may be named (`--player Bob`).
- **Chance rolls go rarest first** (user rule, 2026-11-03: "From now on, that is the way I want all chance rolls to
  happen"): a roll that picks one outcome from several candidates tries them in ascending chance order (equal
  chances: higher value first, then id), each independently against its own authored 0.0-1.0 chance; the first success
  wins, the rest do not roll, all failing gives nothing. Candidates at 1.0 form one pool rolled last that picks one of
  them evenly. No sum-to-1 constraint; tools show each candidate's effective chance.
- **A crafted item is worth its reagents less 25%** (user rule, 2026-11-09: "Selling items to the shop should be a
  reagent value total -25% but that should be pre-calculated as a rule when authoring recipes and recipe items"): a
  recipe output's authored `value` = floor(0.75 x the sum of its inputs' value x quantity), set when the recipe is
  authored; the shop's buy rate applies on top.
- **A usable item that asks for a target shows the item-target cursor** (user rule, 2026-10-22: "We should be
  using the target cursor, the same cursor that using an item asks for. That should be a standard for usable
  items"), never the spell cursor; fishing included.
- **Reuse the UI kit, never copy-paste it**: `content_box` helpers, `ui_colors.h`, `screen_context` fonts; check
  the catalogue (`coding_standards/ui-kit.md`) before writing a draw; a second copy is lifted into the kit
  (2026-10-16 audit). **A dialog draws its own UI only when that piece could never be used anywhere else** (user
  rule, 2026-10-29: "dialogs may draw their own UI only when it would ever be used for that dialog and no where
  else"): anything another dialog could use goes in the kit from its first use. The test is future use, not
  today's count (user, 2026-10-29: "We would only do 1 if is not or would not be used elsewhere. 2 if it would").
  **New functionality for a piece the kit already has is proven in place, then folded into that piece** as an extra
  format or feature, never a sibling (user, 2026-10-29: "it's best to build it out first, make sure it works then add
  it to the UI Kit as an additional format or feature").
- **Resize art ON THE ASSET, not in code** (binding user rule) - never add render-time draw-scaling unless asked;
  there is no supported re-bake, so ask the user. Exception (user, 2026-09-07): art that scales with a bar, panel or
  the window keeps a high-resolution source and scales in-game (`ui-kit/art-on-the-asset.md`).
- **Any art scaling is nearest neighbour or a high-sharpness resample, never plain linear** (user rule,
  2026-10-03: "no art scaling without using nearest neighbor or a high sharpness upscale/reduction to
  ensure quality"). Mark a deliberate exception `// scale-ok: <why>`.
- **Slicing art is baked too - never slice client-side** (binding user rule).
- **A derived bake MUST report its cost** (binding user rule, 2026-07-28); runtime bakes report only past a named
  threshold (user ruling, 2026-10-07, "Report only when costly"), and log lines narrating tested, working
  behaviour are deleted, not filtered.
- **Every tooltip follows the UI scale** (user rule, 2026-11-04: "Tool tips should follow the UI scaling - so all
  tooltips remain attached to the UI scale"): every in-game tooltip, HUD ones included, sizes from the one UI scale
  setting, never the Action-bar size (user, 2026-11-04: "HUD is independent to offer smaller hud sizes if the user
  wants. But the tooltips are grouped UI specifically"), through the kit's `tooltip_style::scope`, never a fixed or
  per-tooltip factor.
- **Window-resolution UI** - anchor against `renderer::ui_width()`, never a hardcoded 640; full-window overlays
  draw in output space. 4:3 is the regression baseline.
- **Client addresses are baked, servers are configurable** (user rule, 2026-10-31: "The IP and ports are baked in.
  Server is configurable"): the client's server host and ports are compiled constants, never in `client.json` or a
  command-line flag (a LAN test build edits the constant, builds, packages, reverts); every server address and port
  comes from its config file.
- Logic used by both client and server goes in `shared/`. Asset paths resolve from a runtime variable. Minimize
  Windows-proprietary APIs.
- **Scripts and tooling are Python, not PowerShell, unless PowerShell is absolutely necessary** (user rule,
  2026-10-20: "we prefer python over powershell unless absolutely necessary"). New scripts are Python; an
  existing `.ps1` stays until it is next reworked. A `.ps1` that must stay says why in its header.

## tickets (user rules, 2026-09-29)

- **Tickets are JSON files in `.claude/tickets/`**, edited with `src/tools/tickets/tickets.py` through the
  `tickets` project skill. How to file and update: `.claude/docs/tickets.md`.
- **Tickets are for the game only** (user rule, 2026-10-29: "we don't need any hook tickets. If it's not pertaining
  to the game, it doesn't deserve a ticket"): no tickets for hooks, guards or other Claude workflow tooling.
- **Start the ticket service whenever you are asked to do work** (user rule, 2026-09-29: "start the ticket
  service whenever requested to do work"): if this session has no ticket-viewer background task, run
  `python src/tools/tickets/serve.py --stop` then `python -u src/tools/tickets/serve.py --foreground` **as a
  background task** (user, 2026-09-30: "the viewer should run in your background tasks so I can monitor it and see
  it's running"), and give the user its URL if they have not seen it this session. Never stop it at the end of a task.
  **The item Forge stays running while the ticket service is on** (user rule, 2026-10-29: "Keep the forge running ...
  Add it to the keep running rule that ticket system is on"): `python -u src/tools/item_editor/local_forge.py --forge
  all` as a background task, never pruned with stray tasks.
- **Ticket status tracks the work** (user rule, 2026-09-30: "make sure we are changing the status of tickets so
  I can see what is actively being worked on"): `in_progress` when work starts, `blocked` with the reason, `done`
  with evidence. Work with no ticket gets one when it starts. Detail: `tickets.md` sect. 5.

## findings, and work that is not ours

Findings are filed as tickets; chat is where they are reported, and a finding that is not written down is lost.

- **Report a discrepancy the moment it is spotted**, even mid-task: measure it first, say so in chat, carry on.
  A small doc fault gets fixed as you go, and you say you did.
- **Every database magic value goes to the wiki** (user rule, 2026-10-06: "Going forward any magic value in the
  database such as a item type, npc faction npc flag etc... Should have that understanding sent to the wiki agent to
  avoid misunderstanding how things work"): in the same wave the PM sends the `hba-documentation` session (renamed from `hb-wiki-documentation`, user 2026-10-22) the
  table and column, value -> meaning, and the defining file. Agents report new values with their changelog bullets. Script settings files count too (user, 2026-10-07); the
  wiki is for devs ("basically we want to know what types, flags etc... the game will accept and work with").
- **HBA Workbench faults** go to its owner's board, via the `hba-workshop` / `hba-lib` sessions.

## what to read, and when

Docs are index files plus sidecar directories: open the index, take the one section you need. The
structure itself is a rule - `.claude/docs/documentation_standards.md`, read before adding or
restructuring a doc.

**Working rules (`.claude/docs/`)**

- `environment.md` - **read BEFORE running anything**: the two shells, backups, the build command line, the
  asymmetric `bin/` deploy, how to verify a change, and how to read the server databases safely.
- `team_workflow.md` - read before dispatching or accepting work.
- `coding_standards.md` - the standards index + quick reference; read the section you are about to
  write code in. Section 14 (`coding_standards/ui-kit.md`) before drawing UI or touching baked art.
- `assets.md` - **read before touching art or game data**: every data file lives INSIDE a `.hba`
  archive, the edit loop, sprite pivots, and the item Forge drift check.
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
- `plans/` - one file per effort, sorted by how far the code got: `.claude/docs/documentation_standards.md` sect. 7.

(This file and `README.md`-style tooling names are the only casing exceptions to the lowercase rule.)
