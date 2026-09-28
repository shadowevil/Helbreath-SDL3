# Skill candidates - the ledger

Repeating medium-to-large work, logged per instance by the PM. Read by
the global `pattern-skill-agent` skill (`~/.claude/skills/pattern-skill-agent/SKILL.md`): three instances that followed the same steps
make a pattern established, and it gets drafted as a skill.

Row format: `date | session | what was done | how it differed from the last one`.
A pattern's status is one of `watching`, `established`, `drafting`, `in review`, `skill: <name>`.

Opened 2026-09-28.

## standards-sweep batch cycle - established

Back up the batch's files, dispatch one role agent with the shared brief and a file list, then on its
report: file each RATIONALE TO FILE item in the design ledger, merge its dev-changelog bullets, have the
next batch add `(see decisions/...)` pointers, and build/verify at a checkpoint.

- 2026-09-28 | 5abc868e | server D (world_runtime.h structure) | first with a PM ruling on anonymous namespaces
- 2026-09-28 | 5abc868e | client 3 (settings/app) | cut rationale without handing it over; recovered from backup, brief tightened
- 2026-09-28 | 5abc868e | client 4 (small dialogs) | also carried batch 3's pointer fixes
- 2026-09-28 | 5abc868e | server E (outcome switches) | first scripted extraction under the bulk-edit rule
- 2026-09-28 | 5abc868e | client 5a / 5b, server F (router) | 5b took a mid-batch user task (the red merge); F added a live-test step
