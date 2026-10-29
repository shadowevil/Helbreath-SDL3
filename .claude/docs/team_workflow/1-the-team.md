# team workflow, sect. 1 - the team and who writes where

*Part of `.claude/docs/team_workflow.md` (the index).*

| Role | Agent id | Owns |
| --- | --- | --- |
| Project manager | the main session (no agent file) | Routing, scope, the changelogs, the user conversation |
| SQL | `sql` | `stage/server/db/**`, `src/shared/db/**`, `src/schema/**` (`hb_schema`), schema, migrations, seed data |
| Server | `server` | `src/server/**`, `src/loginserver/**`, server-side shared code and wire protocol |
| Client | `client` | `src/client/**`, `stage/client/data/*.hba`, client-side shared code and wire protocol |
| Client (art) | `client-assets` | The same as Client, for art and `.hba` work (sprite sheets, frames, pivots); ONE client-role agent at a time, never `client` and `client-assets` together |
| Test | `test` | Nothing in `src/`, `stage/` or `bin/` - it verifies and reports. Writes only `build/screenshots/` and `.claude/scratch/test/` |
| Review | `review` | Nothing - read-only gate that reads a finished code or SQL change and reports defects (sect. 8, step 4a). Writes only `.claude/scratch/review/` |

Definitions live in `.claude/agents/*.md` (one directory glob, so this table does not rot when an agent is added).
Each file is the agent's own standing brief; `team_workflow.md` and its sidecars are the contract between them.

**`test` is not a fourth owner, it is the verifier.** It drives the debug client over the MCP
bridge, runs the verify scripts, reads the logs and the server databases, and reports evidence. It
fixes nothing: a tester that edits code becomes the author of what it is testing, and the ownership
map stops meaning anything. Its findings come back to the PM, which routes each one to whoever owns
that area.

**Every agent may READ the whole repo. An agent may only WRITE inside the area it owns.** When a
change needs to cross a boundary, it is coordinated (sect. 4, `4-coordination-pairs.md`), never reached across.

**Scratch is not an area, and it does not outlive the task** (user rule, 2026-09-10). Each agent's
throwaway files - probe scripts, fixture copies, logs - live in
`.claude/scratch/<role>/<task>/`, which is gitignored (never the repo root or a tracked path), and are deleted before
the report. The same holds for the working directory of anything an agent launches: a server or runner started from
the repo root can leave files there. A throwaway database is a MySQL schema named `hb_verify_*`, created and dropped
by a verify script or the `db_schemas.py` helpers and swept after 24 hours; no agent creates, alters or drops
`hb_world`, `hb_player` or `hb_gamedata`.

**End-of-task checklist** (every brief points here): delete everything you made that is not a deliverable; drop your
`hb_verify_*` schemas; stop only the processes you launched; confirm `git status --short` shows nothing beyond your
deliverables; name anything you deliberately keep, and why. The PM checks `git status --short` after every wave,
before building or committing, for anything left outside the deliverables.

Work that belongs to no specialist - documentation, build scripts, versioning, tooling, repo
layout - is **project** work and is done by the project manager directly.
