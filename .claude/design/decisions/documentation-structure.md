# documentation structure: index files plus sidecar directories (2026-09-03, user-directed)

_Index: `.claude/design/decisions.md`._

Docs are structured as an **index file plus a sidecar directory**, so a lookup costs one small file
instead of a monolith. How to comply - the assessment questions, the pattern, index-entry rules,
reference repair - is `.claude/docs/documentation_standards.md`. This entry records the decision and
why it was taken.

**The problem, measured.** `.claude/design/decisions.md` had reached 79,397 bytes across 31 sections, mean
section 2,506 bytes. Reading a doc loads all of it, so retrieving one decision cost roughly 19,900
tokens to obtain about 600 tokens of answer, every time. Four deep-dives had the same shape
(`creatures-and-npcs.md` 56 KB, `shadows.md` 37 KB, `tile-registry.md` 23 KB, `world-objects.md`
22 KB), and `.claude/design/effects.md` was 73 KB. The 8-way split of `decisions.md` done earlier had
relieved the symptom without changing the shape.

**The decision.** `topic.md` is the index; `topic/` holds the sections; the directory is named for the
parent file's stem, lowercase and hyphenated. This was already the house style one level up
(`.claude/design/decisions.md` + `.claude/design/decisions/`) - it is now the rule at every level. Applied
2026-09-03 to `decisions.md` (31 sections -> a 12.6 KB index over 46 files), `effects.md` (73 KB ->
a 4.8 KB index over 10), `creatures-and-npcs.md` (9 phase files behind their own area index),
`shadows.md`, `tile-registry.md`, `world-objects.md` and `coding_standards.md`.

**What the rule is NOT.** The ~10 KB threshold only prompts a review; it decides nothing. Whether a
file splits is a judgment about what it is and how it is read, and that judgment is written into the
file so it is not re-litigated - `.claude/design/combat_design.md` (11 interlocking sections at 1.5 KB
mean), `.claude/docs/agent_bridge_playbook.md` and `.claude/docs/hba-workbench-mcp.md` (operational
docs read start-to-finish) stay whole, with the reason stated in each. (Amended 2026-10-20, HB-0701: the playbook and the Workbench doc were split after all - each sidecar carries its own gotchas and each index states the binding rules in full; `documentation_standards.md` sect. 6.) Cohesion outranks any size
saving: fragmenting a cohesive topic is worse than the monolith, because every question then spans
three files and has to be reassembled.

**Two constraints that outrank the structure.** A binding rule - one whose violation causes damage or
cannot be undone - is never demoted to a pointer; it stays stated in full in `CLAUDE.md`, the only
file every session loads (*amended 2026-10-20, HB-0702: the global `~/.claude/CLAUDE.md` also loads in every session and agent, so two files auto-load and a binding rule must be readable in one of them - `documentation_standards.md` sect. 4*). And nothing is duplicated: an index points, it never restates, because two
copies of a fact disagree within a week and nobody can tell which is current.

**A finished plan moves to `plans/completed/` (partly built: `plans/partial/`)** - `documentation_standards.md` sect. 7; anything durable is extracted to
`.claude/docs/` first, and label and location must agree. (Amended 2026-10-29, HB-0773: the 2026-09-03 wording, "a plan LEAVES plans/ when its work is done", was superseded by the 2026-09-05 `completed/` ruling, which exists because `working/reference/` is gitignored and a retired plan dropped out of the repo.)
