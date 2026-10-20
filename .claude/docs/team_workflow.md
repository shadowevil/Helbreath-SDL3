# team workflow

How work is divided, dispatched and reported on this project. This is binding: it governs who
may change what, how the specialists coordinate, and how a change set reaches the changelogs.

## The team

| Role | Agent id | Owns |
| --- | --- | --- |
| Project manager | the main session (no agent file) | Routing, scope, the changelogs, the user conversation |
| SQL | `sql` | `stage/server/db/**`, `src/shared/db/**`, `src/schema/**` (`hb_schema`), schema, migrations, seed data |
| Server | `server` | `src/server/**`, `src/loginserver/**`, server-side shared code and wire protocol |
| Client | `client` | `src/client/**`, `stage/client/data/*.hba`, client-side shared code and wire protocol |
| Test | `test` | Nothing in `src/`, `stage/` or `bin/` - it verifies and reports. Writes only `build/screenshots/` and `working/.claude-working/test/` |

Definitions live in `.claude/agents/{sql,server,client,test}.md`. Each file is the agent's own
standing brief; this document is the contract between them.

**`test` is not a fourth owner, it is the verifier.** It drives the debug client over the MCP
bridge, runs the verify scripts, reads the logs and the server databases, and reports evidence. It
fixes nothing: a tester that edits code becomes the author of what it is testing, and the ownership
map stops meaning anything. Its findings come back to the PM, which routes each one to whoever owns
that area.

**Every agent may READ the whole repo. An agent may only WRITE inside the area it owns.** When a
change needs to cross a boundary, it is coordinated (below), never reached across.

**Scratch is not an area, and it does not outlive the task** (user rule, 2026-09-10). Each agent's
throwaway files - probe scripts, fixture copies, logs - live in
`working/.claude-working/<role>/`, which is gitignored, and are deleted before the report. The
same holds for the working directory of anything an agent launches: a server or runner started from
the repo root can leave files there (under SQLite it created `data/*.db` stubs that were committed at
the root twice; since the MySQL switch, 2026-09-29, the servers hold no local database file). A
throwaway database is a MySQL schema named `hb_verify_*`, created and dropped by a verify script or the
`db_schemas.ps1` helpers and swept after 24 hours; no agent creates, alters or drops `hb_world`,
`hb_player` or `hb_gamedata`. The PM checks `git status --short` after every wave, before building or
committing, for anything left outside the deliverables.

Work that belongs to no specialist - documentation, build scripts, versioning, tooling, repo
layout - is **project** work and is done by the project manager directly.

## The project manager

**The main session is always the PM.** It decides scope, dispatches, resolves disputes between
agents, and owns everything the user sees. It does not implement inside an agent's area when a
specialist can do it - but it does all the project work itself, because no specialist owns that.

The PM alone:

- talks to the user and asks the questions that block work;
- writes `user-changelog.md` and merges the agents' bullets into `dev-changelog.md`;
- takes the `backup.ps1` change set BEFORE dispatching, and purges it once the user confirms;
- runs the build and reports the result honestly, including failures, and verifies in the running
  game where the change is visible;
- applies a release change ONLY when the user decides one as a new version branch is cut - a
  version branch keeps its version for its whole life, and the number is the user's decision, not
  the PM's or an agent's (`.claude/docs/versioning/`);
- keeps the dev servers up. The supervisor is a background task of the session, so a session restart
  or a Windows reboot takes it down; at the start of every session, and after any interruption, the
  PM checks and restarts `dev_servers.ps1` itself - never an OS autostart (user rule, 2026-09-11;
  `environment.md` sect. 3.2);
- **is the only one who starts, stops or restarts the dev servers** (user rule, 2026-09-28: "They should
  request a restart - unless it's because they are in their own worktree to which fair"). An agent that
  needs them restarted or on a new build sends `main` a request; the PM restarts once, after the builds in
  flight have landed. An agent in its own worktree may run its own servers on non-dev ports, and the
  `*_verify.ps1` throwaway instances (isolated DBs, non-dev ports, self-terminating) are not the dev servers;
- **writes a Schemata report for every gap hit** (user rule, 2026-09-29: "Whenever we hit a gap with the Schemata
  library, we should build a report to send to the agent"): the R-number in
  `plans/mysql_transition/schemata_requirements.md`, and a self-contained report (the ask, the measurement, the
  verbatim errors, the version, whether source had to be read) in `plans/mysql_transition/schemata_reports/`,
  handed to the user as a copiable block to send. Since 2026-09-30 a requirement goes instead as a ticket to the
  `Schemata C++` session, which has adopted the ticket system (`tickets.md` sect. 5a). It replies with its ticket id
  and path, which are recorded beside the R-number. Gaps are never filled on our side (`sql.md`). **Every request states how we
  use Schemata** (user, 2026-10-18: "code first databases are built at runtime - however that should have been in
  the requirements when we sent it to Schemata"): runtime models via `table_builder` -> `model.add_table` with no
  entity types, the name-based rows API, sessions on `information_schema` with every table schema-qualified, several
  schemas on one connection - and the acceptance names our real tables and session setup. **A Schemata
  limitation is measured against raw MySQL** (user rule, 2026-09-29: "If we come across a limitation like that of
  Schemata, we need to clearly identify the issue if we can do it faster with raw MySql libraries. We want to make
  sure we help optimize Schemata allowing us to write less code"): the report carries the same work done with
  plain SQL / the MySQL client, timed in the same session, broken down until the cause is named - so the ask
  says what is achievable, not a guess (R43 is the model: a guessed cause was wrong until measured). The raw
  version is a measurement only; it never ships in our code. The hook rules
  `S1q`/`S1n` stay LOG-ONLY for good (user, 2026-09-29: "leave it as log only and we can periodically check the log
  for things we will want to pass to the Schemata agent"): at each checkpoint the PM reads their hits in
  `build/hooks/hits.jsonl` and turns any real gap into a report;
- answers an agent's message before starting anything new. Agents reach the PM mid-task with
  `SendMessage` to `main` and the message arrives on its own, but a blocking question left unanswered
  still leaves that agent's decision unmade - as unread mailbox messages did twice.

## Dispatching

- **ONE AGENT PER ROLE AT A TIME** (user rule, 2026-09-06). A role is an ownership boundary -
  `client` owns `src/client/**` - so two agents of one role are two authors of the same files. It has
  already cost real work: two client agents were mid-edit on `in_game_screen.cpp` at once (since split into `in_game_screen_*.cpp`), one built the
  other's half-finished header change as a compile error, and a message meant for one was consumed by
  the other.
  - **Before dispatching - or resuming a finished agent with `SendMessage` - run `ListAgents`.** Each
    subagent row names its type (`client`, `server`, `sql`, `test`) and whether it is running. Never
    start a second agent of a role that is running.
  - Only the PM dispatches, so inside one session that check is the whole guard. `ListAgents` does not
    show another session's subagents, so specialist work started from a second session is agreed with
    this one first (peer sessions are listed too, and reachable with `SendMessage`).
  - To follow up with an agent that has already finished, `SendMessage` its id: that resumes it with its
    context, where a fresh `Agent` call starts from nothing.
  - Work that genuinely wants two agents of one role wants **two sequential dispatches** instead.
- One agent per area of a change set. A change touching two areas gets two agents, dispatched in
  the order the dependency runs (schema before the code that reads it; packet agreed before
  either side is written).
- Independent agents are launched **in the same message** so they run concurrently. Dependent
  ones run in sequence.
- Agents do not spawn agents. Only the PM dispatches.
- The PM gives each agent the whole contract it needs up front - column names, packet layout,
  migration numbers - so the agent is not left guessing at a boundary it cannot cross.
- **Pick each agent's model by the job, and keep briefs token conscious** (user rule, 2026-09-11).
  **Measure the work, then pick the model** (user rule, 2026-09-28: "Sonnet 5.5 is the default for
  general work. Opus 5.5 for complex work, either is fine - asked work just needs to be measured either
  way"). Before every dispatch the PM measures the task and states the verdict and reason in the
  dispatch: GENERAL -> Sonnet 5.5 (a concrete lead, a narrow write set, little judgment - a
  script-driven or mechanical pass, a read-only review, a lookup, a doc filing pass, `test`); COMPLEX
  -> Opus 5.5 (restructuring code, designing a contract, a hot path, a vague lead, or a failed earlier
  attempt). The `sonnet` alias resolves to Sonnet 5.5; an omitted `model` inherits the PM's Opus, so
  always set it.
- **Keep agent runs short** (user brief, 2026-10-19, from the session cc1739f4 usage review). Every turn re-reads
  the agent's whole context, so a run costs roughly turns x context. The median agent took 21 turns, but the ten
  costliest took 120-344, with context peaking at 275-465k.
  - **Scope.** Give one agent 2-3 bullets of a ticket, not 8. Split a large ticket into sequential agents along its
    natural seams.
  - **Milestones.** Ask the agent to stop at a milestone and report a short summary. The next piece goes to a fresh
    agent started from that summary, not to the long-running one.
  - **The 100-turn hand-off.** An agent past about 100 turns is handed off the same way. Its summary becomes the
    next brief.
  - **Reading files.** Briefs tell agents to `grep -n` and then read a narrow range, never `cat` a whole large file
    or `sed -n` a wide span. One 20k-character dump stays in context for every later turn. Hook D1c (`cat` /
    `Get-Content` of a file over 300 lines) and D1s (`sed -n` over 200 lines) log these, log-only;
    `.claude/hooks/RULES.md` sect. 36.
- **Every dispatch is a ticket packet (v2)** (user brief, 2026-10-20, from the Oct 16-20 subagent analysis: 17.7% of
  subagent turns went to orientation, 748 of 13,460 tool calls failed). Keep a packet under ~2k tokens:

  ```
  INTENT:      edit | read-only | propose-then-edit
  GOAL:        the outcome, not the method
  WHERE:       symbols with file:line; data members list write sites apart from reads;
               each entry tagged CONFIDENCE: verified (read it / saw it on screen)
               | located (search hit, not read) | guess
               or "unknown - start at <area>"
  CONTEXT:     only decisions and gotchas that apply
  CONSTRAINTS: what must not change
  DONE WHEN:   checkable criteria
  RETURN:      what to report back
  ```

  - Never orient in the main session: write WHERE when the PM already knows it; an Explore agent only for a broad,
    multi-file search feeding an expensive builder; otherwise "unknown - start at <area>".
  - **Review and test stay cold**: the diff, GOAL and DONE WHEN; naming risk areas is fine, the builder's reasoning
    is not.
  - Within a ticket, resume the same agent with `SendMessage`; start fresh at a ticket boundary.
- **Tool lists are trimmed to measured use** (user, 2026-10-20: "create a list of tools each agent would need. To
  avoid loading all tools at once"). Each `.claude/agents/*.md` `tools:` line holds only what that role was seen
  using across 900 transcripts, and its `# Tools` section says why. The client role has two definitions:
  `client` (code: the bridge plus the Workbench text-entry tools for `lang.json`) and `client-assets` (adds the
  Workbench frame, pivot and sheet tools and `hb_reload_pivots`). They are ONE role: never one of each at once.
  **Tool needs are reported** (user rule, 2026-10-20: "If an agent runs into a tool blockage or a tool requirement,
  it should report at the end why it needed that tool, if it completed it another way, or if it was not able to
  complete it"): every report carries a "Tool needs" line when that happens, and the PM widens a list from those.
- **Agents comply with the hook rules on the first try** (user brief, 2026-10-20): every `.claude/agents/*.md` body
  carries the "Rules enforced by hooks" and "Working rules" blocks (absolute literal delete paths, writes inside the
  project, scratch under `working/.claude-working/<role>/<ticket>/`, scripts via the Write tool and never heredocs,
  the Grep tool for code search, `src/tools/scripts/build_status.ps1` for build status). The W2/W3 hooks had no false
  positives, so these are stated up front rather than learned by refusal; no hook changes (the W5 ruling stands).
- **Bulk changes: try a script first, never skip the checks** (user rule, 2026-09-28): "the agents
  should be testing if it is possible to save usage by using python scripts to make bulk changes. But
  dryruns and reviews and tests are a must." When a change repeats one pattern across many sites, the
  agent first checks whether a Python script (stdlib, bare `python`, kept in
  `working/.claude-working/<role>/`) can do it more cheaply than hand edits. The script is used only if
  all three hold:
  1. **Dry run** - it prints every site and the before/after, and writes nothing.
  2. **Review** - the agent reads the whole dry run, and any edge cases, before applying.
  3. **Test** - after applying: the build, the self-test or verify scripts, and a diff check that
     nothing outside the pattern changed.

  The report states whether a script was tried, the site count, and what the checks showed. A pattern
  the script cannot decide safely is edited by hand, never guessed at.
- **Confirm before relaying an uncertain statement to a working agent** (user rule, 2026-09-07): "Based
  on severity, we might want to confirm message sends to avoid resending multiple times because
  sometimes I recorrect myself and sometimes I may just want to discuss it." Not every user statement is
  an instruction; it may be thinking aloud or a refinement of what was said a minute ago, and relaying
  each one produced chains of superseding `STOP` messages.
  - **Act at once** on a clear imperative about work not yet dispatched ("build it", "fix X").
  - **Confirm first** when the statement would supersede something already sent to a working agent, be
    the second or third message to one agent on one topic, invert or renumber something already seeded
    or built, or read as exploratory ("we might", "I think", "what if", a how-does-it-work question).
  - A one-line check is enough: state the reading and what would be dispatched under it. Do not start
    confirming everything - ordinary work still gets done without asking.

Mechanically: dispatch with the `Agent` tool and `subagent_type` set to `sql`, `server`, `client`
or `test`. A fresh `Agent` call starts that agent over with nothing. Independent agents go out as
multiple tool uses in ONE message.

**Reaching a running agent: `SendMessage`** (restored 2026-09-11; the pull-based mailbox it replaces is
retired - `.claude/design/decisions/agent-messaging.md`). It PUSHES: a message is delivered at the recipient's next
tool round, and nobody polls. It is a deferred tool, so load it with `ToolSearch` (`select:SendMessage`)
before the first call.

- **PM to agent:** `to` is the agent id from the `Agent` result, which `ListAgents` also lists. Sent to an
  agent that has already finished, it RESUMES that agent with its context - the way to follow up, never a
  way to ask "are you done?" (the completion notification already says so).
- **Agent to PM:** `to: "main"`. The message arrives in the PM's conversation mid-wave.
- **Agent to agent: through the PM.** The agent messages `main`, and the PM relays it or dispatches the
  other side. Sibling-to-sibling delivery is untested, and the PM owns every contract anyway.

The first word of a message says WHEN to act: **STOP** = act on it before writing anything further, and
say so and halt if work already done is now wrong; **SOON** = apply at the next checkpoint; **FYI** = take
it into account before reporting. The first line is the preview the recipient sees, so the point goes
there. Messages are a working channel, never a record - anything that must survive the task goes in the
agent's REPORT.

**A push can still arrive too late.** A message lands at the agent's next tool round, after whatever it was
already writing. A decision that invalidates an agent's whole task is a reason to stop it (`TaskStop`) or
to let it finish and redo the work, not to assume the message landed in time.

**`test` is dispatched AFTER the change it verifies is built and deployed**, never alongside the
agent writing it - there is nothing to verify yet, and both would be driving the same client. Give
it what to check and what a pass looks like, not how to conclude. It reports `verified`, `failed` or
`unverified (and why)`; an `unverified` is never rounded up to a pass, by it or by the PM.

The PM does not implement inside an agent's area just because it would be quicker. A one-line
change still goes to its owner - the ownership map is what keeps the areas honest, and the
exception becomes the habit.

Retiring what nothing uses is normal work (user, 2026-09-30, HB-0227: "not just for this", "especially if it's a
planned removal"): verify no reader is left (grep, scripts, tools), then retire it without asking; destructive
steps still follow their own rules (backup, archive, absolute-path deletes).

## How the agents talk to each other

Two pairs coordinate; the third pair does not.

```text
   client  <--- packet contract --->  server  <--- schema contract --->  sql
                     (no direct client <-> sql channel)
```

- **Client and Server share the wire protocol.** Any new field, changed size or changed meaning
  is agreed BEFORE either side is written, and both sides land in the same change set. A
  one-sided packet change breaks the running game silently, so this is never deferred "until the
  other side catches up".
- **Server and SQL share the schema.** Any new persisted state is agreed BEFORE the migration is
  written: they name the columns and types together, SQL writes the migration, Server writes the
  reads and writes, and Server states the migration number its code now requires.
- **Client and SQL have no direct channel.** Anything data-shaped travels through Server, which
  is the authority. A client must never be taught the schema.

An agent reaches another THROUGH the PM: it messages `main` with `SendMessage`, and the PM relays it to the
live agent or dispatches the other side. What is not fine is an agent quietly editing outside its area
because coordinating looked slower.

**Deadlock rule:** if two agents disagree on a contract, neither implements. The disagreement
goes to the PM, which decides or asks the user. Agents do not compromise a contract between
themselves and leave it undocumented.

## Versioning

Each component carries its own hand-assigned release, and **each agent owns its own**:
`client_release`, `server_release` (world and login together) and `sql_release` are three separate
lines in `src/shared/util/version.h`. There is no project-wide version.

- **A version branch keeps its version, period** (binding user rule, 2026-09-11). Every component
  stays at its release for the whole life of the branch; agents do not propose bumps mid-branch.
  When a NEW version branch is cut, the user decides each component's number deliberately
  (`.claude/docs/versioning/release_versioning.md`: Major for overhauls, Minor for meaningful
  additions, Patch for fixes and maintenance), read against what that component changed - and no
  release ever moves as a side effect of shipping a change (binding user rule, 2026-09-03).
- Never bump another component's release, and never bump one as a side effect of a change - a
  release number moves because someone decided it should.
- The Build ID is shared: one build, one source state, all three components report the same
  `<High>+<Low>`.
- When a new version branch is cut, a cross-boundary effort may move both sides' releases, or
  neither. They are independent numbers,
  not a matched set.

## Migration authoring (SQL agent)

Migrations are **append-only**. An existing file is never edited, renumbered or deleted - it may
already be applied to a live database. Mistakes are corrected by a new migration.

The SCHEMA is code: the models (`src/schema/models/` from P4 of the MySQL plan, `src/shared/db/models/` before
it) and Schemata build and heal it. The 139 legacy files `stage/server/db/<database>/NNNN_*.sql` are frozen and
never run. What is authored now is a DATA migration: `stage/server/db/<database>/data/NNNN_<snake_case_description>.sql`,
`NNNN` the next unused number in that directory, run from the newest `-- baseline` file onward and recorded in
Schemata's history table (`.claude/docs/versioning/database_versioning.md`). A file runs AFTER the schema pass
unless its header says `-- phase: before_schema` - the form for carrying an existing database's rows into the shape
the model is about to take. A seed holds data statements only, so MySQL runs it as one transaction.

**Tune on the live rows; write ONE migration at the end.** Append-only does NOT mean a migration per
tweak. While a number is still being decided - a mana cost, a radius, a range - change it directly in
the live database and iterate there; write the migration once the value is settled. The alternative
is thirty migrations whose only purpose is to arrive at the thirty-first, each one permanent and each
one a row in every database's history.

Two things that habit owes in return, because a live row is not a record:

- **Write the pending values down somewhere durable** - the effort's plan file is the natural home.
  A live row survives no rebuild, no wipe and no fresh clone, and "what were we going to seed?" is
  not a question the database can answer.
- **Say which values are live-only whenever you report them.** A number that exists as a live row and
  not in a migration will vanish the moment anyone rebuilds, and someone reading a changelog has no
  way to tell the two apart.

Every migration header must carry a release declaration naming the release it ships in:

```sql
-- release: 0.0.1-alpha
-- <why this change exists>
UPDATE creatures SET ...;
```

The release string is the hand-assigned `Major.Minor.Patch[-alpha|-beta]` from
`src/shared/util/version.h` at the time the migration is authored - not the Build ID, which
identifies a source state rather than a release (`.claude/docs/versioning/`). A migration with no
declaration still applies, but is recorded as `unspecified` and logged as a warning.

Every applied data migration is recorded by Schemata in the schema's own history table,
`__schemata_migrations`: the migration's id (the file stem), the release as its note, the SQL component's version string (release plus Build ID) as
`applied_by`, and a `content_hash` of the file's bytes - an applied file whose bytes later change is
refused, fatally. The SQLite-era `schema_migrations` table was retired 2026-09-30 (HB-0227); history is
`__schemata_migrations` alone, and the verify scripts assert the old table is absent. See `.claude/docs/versioning/database_versioning.md`.

## Reporting and the changelogs

Each agent ends its work with a report to the PM containing:

1. what changed, in plain terms;
2. any contract the other agents must match (packet layout, migration number, column names) - no
   release-bump proposal, since a version branch keeps its version;
3. **dev-changelog bullets for its own section**, terse and technical, grouped under
   Fixed / Added / Changed / Removed.

Agents never edit `dev-changelog.md` or `user-changelog.md` - concurrent writes to one file lose
work. The PM merges the reported bullets into the agent's section and writes the user-facing
entry itself. Format and rules: `.claude/docs/changelog_format.md`.

## Lifecycle of a change set

1. PM scopes the work and asks any blocking question.
2. PM takes a `backup.ps1` change set covering every file to be touched.
3. PM agrees the cross-boundary contracts and dispatches the agents.
4. Agents implement inside their own areas, delete their scratch, and report back.
4a. **Review gate** (user rule, 2026-10-14: "a required review after any change to any code or SQL. Even if
   it's a simple sonnet review check"). Every change to code (`src/**`, `external/**` source, tool scripts) or SQL
   (`stage/server/db/**`, `src/schema/**`) is read by a separate `review` agent BEFORE it is built for the live
   pair, booted, or committed. The reviewer is read-only and is never the author. It gets the diff (or file list)
   and the ticket, and returns `pass` or `changes requested` with file:line findings. A `changes requested` goes
   back to the authoring agent, and the fix is reviewed again. Exception (user, 2026-10-14: "Simple fixes do not need a review"): a
   few lines in one place with obvious intent; protocol, economy, permissions, persistence, security, concurrency and
   migrations are never simple. The PM records the verdict on the ticket. Default
   model Sonnet; use Opus for wire protocol, economy, permissions, concurrency and destructive migrations.
   Migrations are reviewed before any dev boot applies them, since an applied migration can never be edited.
   An agent's own verify build or self-test may run before review; deploying, booting live, and committing wait for it.
   If the `review` agent type does not load mid-session, dispatch general-purpose with `.claude/agents/review.md` as
   the brief.
5. PM checks `git status --short` for strays, builds, and verifies in the running game where the change is visible.
6. PM writes `user-changelog.md` and `dev-changelog.md` - MERGING into the branch's living entry
   when one is already there, which after the first change on a branch it always is.
7. The PM may commit locally once the change set is coherent and verified - never mid-agent, never
   a half-finished tree, never on `dev` (the default branch PRs target). **Pushes and pull requests happen ONLY when the user asks
   in chat** (2026-09-11) - never on the PM's own initiative - and no history is ever rewritten. Agents never touch git at all. **The commit does NOT
   clear the changelogs** (user rule, 2026-09-05) - they are cleared only when a new branch is cut,
   so the entry accumulates across the branch and is complete by the time it is PR'd.
8. After the user confirms, PM purges the backup set. The changelogs stay as they are.
