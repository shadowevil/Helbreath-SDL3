# team workflow, sect. 5 - versioning ownership

*Sidecar of `.claude/docs/team_workflow.md` (split 2026-10-20, HB-0701); formerly the section "Versioning".*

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
