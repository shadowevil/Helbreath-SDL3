# team workflow

How work is divided, dispatched and reported on this project. This is binding: it governs who
may change what, how the specialists coordinate, and how a change set reaches the changelogs.

*Index. The rules live in `.claude/docs/team_workflow/`, one sidecar per area; original section names are kept as the
headings below, so "team_workflow.md, Dispatching" or "lifecycle step 4a" still resolves (citation map at the end).
Binding rules stay in full in `CLAUDE.md` or the global `~/.claude/CLAUDE.md`; the sidecars carry the mechanism.*

## Contents

- **The team** (sect. 1) - the role / agent id / ownership table (incl. `client-assets` and `review`), `test` as verifier not owner, read-all-write-own, scratch that does not outlive the task and the end-of-task checklist, `hb_verify_*` throwaway schemas, project work stays with the PM. Read before dispatching, or when unsure who may write where.
  -> [`team_workflow/1-the-team.md`](team_workflow/1-the-team.md)
- **The project manager** (sect. 2) - what the PM alone does: user conversation, changelogs, backup set, build, release changes, dev servers (only the PM starts / stops / restarts them), Schemata reports (R-numbers, raw-MySQL measurement), answering agents first. Read before an agent asks for a restart, hits a Schemata gap, or when unsure whether something is PM-only.
  -> [`team_workflow/2-project-manager.md`](team_workflow/2-project-manager.md)

## Dispatching

Sect. 3, four sidecars. Read the one that matches what you are about to do.

- **3.1 one agent per role, ordering, model choice** - one agent per role at a time (`ListAgents` first), one agent per area, independent agents in one message, the whole contract up front, measure the work then pick the model (tiers: global CLAUDE.md; always set `model`), the mechanical `Agent` call. Read before every dispatch.
  -> [`team_workflow/3.1-one-agent-per-role-and-model.md`](team_workflow/3.1-one-agent-per-role-and-model.md)
- **3.2 keep agent runs short, ticket packet v2, tool lists, hook rules** - scope 2-3 bullets, milestones, the 100-turn hand-off, grep then narrow reads; **the ticket packet v2 template** (INTENT / GOAL / WHERE+CONFIDENCE / CONTEXT / CONSTRAINTS / DONE WHEN / RETURN); trimmed `tools:` lists and the "Tool needs" report line; the hook-rules blocks in the briefs. Read before writing a brief.
  -> [`team_workflow/3.2-short-runs-and-ticket-packet.md`](team_workflow/3.2-short-runs-and-ticket-packet.md)
- **3.3 bulk changes, confirming, test timing, ownership** - script-first bulk edits (dry run, review, test), confirm before relaying an uncertain user statement, `test` is dispatched AFTER build and deploy, the PM never implements inside an agent's area, retiring what nothing uses. Read before a many-site edit, before relaying a user statement to a working agent, or before dispatching `test`.
  -> [`team_workflow/3.3-bulk-changes-and-dispatch-discipline.md`](team_workflow/3.3-bulk-changes-and-dispatch-discipline.md)
- **3.4 reaching a running agent (`SendMessage`)** - PM to agent, agent to `main`, agent to agent through the PM, the STOP / SOON / FYI first word, messages are not a record, a push can arrive too late (`TaskStop`). Read before sending or expecting a mid-task message.
  -> [`team_workflow/3.4-reaching-a-running-agent.md`](team_workflow/3.4-reaching-a-running-agent.md)

## Coordination, versioning, migrations, reporting, lifecycle

- **4 how the agents talk to each other** - the client <-> server packet contract and server <-> sql schema contract (agreed BEFORE either side is written), no client <-> sql channel, always THROUGH the PM, the deadlock rule. Read before any change that crosses a boundary.
  -> [`team_workflow/4-coordination-pairs.md`](team_workflow/4-coordination-pairs.md)
- **5 versioning** - each component owns its own hand-assigned release, the shared Build ID; the keep-its-version rule and quotes are in `versioning/release_versioning.md`. Read before touching `version.h` or a release string.
  -> [`team_workflow/5-versioning.md`](team_workflow/5-versioning.md)
- **6 migration authoring (SQL agent)** - tune on live rows then write ONE migration (and record live-only values); the authoring rules themselves (append-only, path, `-- release:` header) are in `versioning/database_versioning.md`. Read before writing or reporting a migration.
  -> [`team_workflow/6-migration-authoring.md`](team_workflow/6-migration-authoring.md)
- **7 reporting and the changelogs** - what every agent report carries (changes, contracts, changelog bullets, tickets filed, Tool needs), agents never edit the changelogs, the PM merges. Read before writing a report or merging bullets.
  -> [`team_workflow/7-reporting-and-changelogs.md`](team_workflow/7-reporting-and-changelogs.md)
- **8 lifecycle of a change set** - steps 1-8: scope, backup, dispatch, implement, **4a the review gate** (separate `review` agent for every code / SQL change, exceptions, model, migrations), strays + build + verify, changelogs, local commit, purge. Read before accepting work, building, or committing.
  -> [`team_workflow/8-lifecycle.md`](team_workflow/8-lifecycle.md)

## Citation map (old name -> where it lives)

"Lifecycle step N" / "step 4a" -> sect. 8. "Dispatching" -> sect. 3.1-3.4; "Keep agent runs short" and "ticket packet (v2)" -> 3.2; "Bulk changes" and "Confirm before relaying" -> 3.3; "Reaching a running agent" -> 3.4. "Migration authoring" -> sect. 6. "is the only one who starts, stops or restarts the dev servers" -> sect. 2.
