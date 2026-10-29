# team workflow, sect. 7 - reporting and the changelogs

*Part of `.claude/docs/team_workflow.md` (the index).*

Each agent ends its work with a report to the PM containing:

1. what changed, in plain terms;
2. any contract the other agents must match (packet layout, migration number, column names) - no
   release-bump proposal, since a version branch keeps its version;
3. **dev-changelog bullets for its own section** (SQL / Server (login/world) / Client), terse and technical, one
   sentence each, grouped under Fixed / Added / Changed / Removed;
4. **the tickets it filed**: findings become tickets (user, 2026-09-29) - file what you find in your area with
   `src/tools/tickets/tickets.py` (`.claude/docs/tickets.md`), name the ids, never hand-edit ticket JSON;
5. a **Tool needs** line when a tool blocked or failed it (`3.2-short-runs-and-ticket-packet.md`).

Every number in a report is marked measured / derived / unverified (global CLAUDE.md, "Evidence over assertion").

Agents never edit `dev-changelog.md` or `user-changelog.md` - concurrent writes to one file lose
work. The PM merges the reported bullets into the agent's section and writes the user-facing
entry itself. Format and rules: `.claude/docs/changelog_format.md`.
