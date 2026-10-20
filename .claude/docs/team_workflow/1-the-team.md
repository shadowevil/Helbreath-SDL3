# team workflow, sect. 1 - the team and who writes where

*Sidecar of `.claude/docs/team_workflow.md` (split 2026-10-20, HB-0701); formerly the section "The team".*

| Role | Agent id | Owns |
| --- | --- | --- |
| Project manager | the main session (no agent file) | Routing, scope, the changelogs, the user conversation |
| SQL | `sql` | `stage/server/db/**`, `src/shared/db/**`, `src/schema/**` (`hb_schema`), schema, migrations, seed data |
| Server | `server` | `src/server/**`, `src/loginserver/**`, server-side shared code and wire protocol |
| Client | `client` | `src/client/**`, `stage/client/data/*.hba`, client-side shared code and wire protocol |
| Test | `test` | Nothing in `src/`, `stage/` or `bin/` - it verifies and reports. Writes only `build/screenshots/` and `working/.claude-working/test/` |

Definitions live in `.claude/agents/{sql,server,client,test}.md`. Each file is the agent's own
standing brief; `team_workflow.md` and its sidecars are the contract between them.

**`test` is not a fourth owner, it is the verifier.** It drives the debug client over the MCP
bridge, runs the verify scripts, reads the logs and the server databases, and reports evidence. It
fixes nothing: a tester that edits code becomes the author of what it is testing, and the ownership
map stops meaning anything. Its findings come back to the PM, which routes each one to whoever owns
that area.

**Every agent may READ the whole repo. An agent may only WRITE inside the area it owns.** When a
change needs to cross a boundary, it is coordinated (sect. 4, `4-coordination-pairs.md`), never reached across.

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
