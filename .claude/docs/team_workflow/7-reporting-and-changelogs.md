# team workflow, sect. 7 - reporting and the changelogs

*Sidecar of `.claude/docs/team_workflow.md` (split 2026-10-20, HB-0701); formerly the section "Reporting and the changelogs".*

Each agent ends its work with a report to the PM containing:

1. what changed, in plain terms;
2. any contract the other agents must match (packet layout, migration number, column names) - no
   release-bump proposal, since a version branch keeps its version;
3. **dev-changelog bullets for its own section**, terse and technical, grouped under
   Fixed / Added / Changed / Removed.

Agents never edit `dev-changelog.md` or `user-changelog.md` - concurrent writes to one file lose
work. The PM merges the reported bullets into the agent's section and writes the user-facing
entry itself. Format and rules: `.claude/docs/changelog_format.md`.
