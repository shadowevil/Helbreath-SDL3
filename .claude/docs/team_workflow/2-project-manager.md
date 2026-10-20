# team workflow, sect. 2 - the project manager

*Sidecar of `.claude/docs/team_workflow.md` (split 2026-10-20, HB-0701); formerly the section "The project manager".*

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
