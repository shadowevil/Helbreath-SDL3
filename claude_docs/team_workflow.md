# team workflow

How work is divided, dispatched and reported on this project. This is binding: it governs who
may change what, how the specialists coordinate, and how a change set reaches the changelogs.

## The team

| Role | Agent id | Owns |
| --- | --- | --- |
| Project manager | the main session (no agent file) | Routing, scope, the changelogs, the kanban board, the user conversation |
| SQL | `sql` | `stage/server/db/**`, `src/shared/db/**`, schema, migrations, seed data |
| Server | `server` | `src/server/**`, `src/loginserver/**`, server-side shared code and wire protocol |
| Client | `client` | `src/client/**`, `stage/client/data/*.hba`, client-side shared code and wire protocol |

Definitions live in `.claude/agents/{sql,server,client}.md`. Each file is the agent's own
standing brief; this document is the contract between them.

**Every agent may READ the whole repo. An agent may only WRITE inside the area it owns.** When a
change needs to cross a boundary, it is coordinated (below), never reached across.

Work that belongs to no specialist - documentation, build scripts, versioning, tooling, the
kanban board, repo layout - is **project** work and is done by the project manager directly.

## The project manager

**The main session is always the PM.** It decides scope, dispatches, resolves disputes between
agents, and owns everything the user sees. It does not implement inside an agent's area when a
specialist can do it - but it does all the project work itself, because no specialist owns that.

The PM alone:

- talks to the user and asks the questions that block work;
- writes `user-changelog.md` and merges the agents' bullets into `dev-changelog.md`;
- files, comments on and closes kanban tickets (see `CLAUDE.md`, kanban board);
- takes the `backup.ps1` change set BEFORE dispatching, and purges it once the user confirms;
- runs the build and reports the result honestly, including failures, and verifies in the running
  game where the change is visible;
- applies a release bump an agent proposed for its component (`claude_docs/versioning/`), and
  never bumps one an agent did not ask for.

Sub-agents identify themselves on kanban writes as `claude-helbreath/<job>` - for example
`claude-helbreath/sql`. Assignees follow the same shape: `claude/sql`, `claude/server`,
`claude/client`.

## Dispatching

- One agent per area of a change set. A change touching two areas gets two agents, dispatched in
  the order the dependency runs (schema before the code that reads it; packet agreed before
  either side is written).
- Independent agents are launched **in the same message** so they run concurrently. Dependent
  ones run in sequence.
- Agents do not spawn agents. Only the PM dispatches.
- The PM gives each agent the whole contract it needs up front - column names, packet layout,
  migration numbers - so the agent is not left guessing at a boundary it cannot cross.

Mechanically: dispatch with the `Agent` tool and `subagent_type` set to `sql`, `server` or
`client`; continue a live agent with `SendMessage` addressed to it, which keeps its context. A
fresh `Agent` call starts that agent over with nothing. Independent agents go out as multiple tool
uses in ONE message.

The PM does not implement inside an agent's area just because it would be quicker. A one-line
change still goes to its owner - the ownership map is what keeps the areas honest, and the
exception becomes the habit.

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

An agent reaches another by messaging it directly when both are live; otherwise it reports the
requirement to the PM, which dispatches the other side. Either route is fine - what is not fine
is an agent quietly editing outside its area because coordinating looked slower.

**Deadlock rule:** if two agents disagree on a contract, neither implements. The disagreement
goes to the PM, which decides or asks the user. Agents do not compromise a contract between
themselves and leave it undocumented.

## Versioning

Each component carries its own hand-assigned release, and **each agent owns its own**:
`client_release`, `server_release` (world and login together) and `sql_release` are three separate
lines in `src/shared/util/version.h`. There is no project-wide version.

- An agent proposes a bump for ITS component only, in its report, with the reason
  (`claude_docs/versioning/release_versioning.md`: Major for overhauls, Minor for meaningful
  additions, Patch for fixes and maintenance). The PM applies it.
- Never bump another component's release, and never bump one as a side effect of a change - a
  release number moves because someone decided it should.
- The Build ID is shared: one build, one source state, all three components report the same
  `<High>+<Low>`.
- A cross-boundary change may bump both sides' releases, or neither. They are independent numbers,
  not a matched set.

## Migration authoring (SQL agent)

Migrations are **append-only**. An existing file is never edited, renumbered or deleted - it may
already be applied to a live database. Mistakes are corrected by a new migration.

Each file is `stage/server/db/<database>/NNNN_<snake_case_description>.sql`, where `NNNN` is the
next unused number for THAT database. `NNNN` is the schema version: it orders application and is
stamped into `PRAGMA user_version`.

Every migration header must carry a release declaration naming the release it ships in:

```sql
-- release: 0.0.1-alpha
-- world.db schema v33: <why this change exists>
ALTER TABLE ...
```

The release string is the hand-assigned `Major.Minor.Patch[-alpha|-beta]` from
`src/shared/util/version.h` at the time the migration is authored - not the Build ID, which
identifies a source state rather than a release (`claude_docs/versioning/`). A migration with no
declaration still applies, but is recorded as `unspecified` and logged as a warning.

Every applied migration is recorded in the `schema_migrations` table, which exists in all three
databases and is created by the migration runner itself. Columns: `version`, `release_version`,
`description`, `checksum`, `applied_at`, `applied_by_build`, `backfilled`. Databases that were
migrated before the table existed are backfilled from the migration files on next open, with
`backfilled = 1` marking the rows whose timestamps are not real. See
`claude_docs/versioning/implementation.md`.

## Reporting and the changelogs

Each agent ends its work with a report to the PM containing:

1. what changed, in plain terms;
2. any contract the other agents must match (packet layout, migration number, column names), and
   whether its own component's release should bump, with the reason;
3. **dev-changelog bullets for its own section**, terse and technical, grouped under
   Fixed / Added / Changed / Removed.

Agents never edit `dev-changelog.md` or `user-changelog.md` - concurrent writes to one file lose
work. The PM merges the reported bullets into the agent's section and writes the user-facing
entry itself. Format and rules: `claude_docs/changelog_format.md`.

## Lifecycle of a change set

1. PM scopes the work, asks any blocking question, and files or updates the kanban ticket.
2. PM takes a `backup.ps1` change set covering every file to be touched.
3. PM agrees the cross-boundary contracts and dispatches the agents.
4. Agents implement inside their own areas and report back.
5. PM builds, and verifies in the running game where the change is visible.
6. PM writes `user-changelog.md` and `dev-changelog.md`.
7. User reviews and commits. **The user owns every write to git**; agents and PM use read-only
   git commands only.
8. After the user confirms, PM purges the backup set and clears both changelogs at the commit.
