# team workflow, sect. 8 - lifecycle of a change set (steps 1-8, incl. 4a review gate)

*Sidecar of `.claude/docs/team_workflow.md` (split 2026-10-20, HB-0701); formerly the section "Lifecycle of a change set".*

1. PM scopes the work and asks any blocking question.
2. PM takes a `backup.ps1` change set covering every file to be touched.
3. PM agrees the cross-boundary contracts and dispatches the agents.
4. Agents implement inside their own areas, delete their scratch, and report back.
4a. **Review gate** (user rule, 2026-10-14: "a required review after any change to any code or SQL. Even if
   it's a simple sonnet review check"). Every change to code (`src/**`, `external/**` source, tool scripts) or SQL
   (`stage/server/db/**`, `src/schema/**`) is read by a separate `review` agent BEFORE it is built for the live
   pair, booted, or committed. The reviewer gets the diff (or file list)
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
   a half-finished tree, never on `dev`. Agents never touch git at all. **The commit does NOT
   clear the changelogs** (user rule, 2026-09-05) - they are cleared only when a new branch is cut,
   so the entry accumulates across the branch and is complete by the time it is PR'd.
8. After the user confirms, PM purges the backup set. The changelogs stay as they are.
