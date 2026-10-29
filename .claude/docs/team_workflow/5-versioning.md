# team workflow, sect. 5 - versioning ownership

*Part of `.claude/docs/team_workflow.md` (the index).*

Each component carries its own hand-assigned release, and **each agent owns its own**: `client` owns `client_release`,
`server` owns `server_release` (world and login together), `sql` owns `sql_release` - three separate lines in
`src/shared/util/version.h`, no project-wide version. An agent never edits a release, proposes a bump, or touches
another component's. The rule itself - a version branch keeps its version (binding user rules, 2026-09-03 and
2026-09-11), bumps only per new branch and only for the components it works on (2026-10-07), nothing moves as a side
effect - is stated once, with the quotes, in `.claude/docs/versioning/release_versioning.md`. The Build ID is shared:
one build, one source state, all three components report the same `<High>+<Low>`.
