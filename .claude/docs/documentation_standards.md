# documentation standards (read before adding or restructuring a doc)

*The standard is GLOBAL: `C:\Users\ShadowEvil\.claude\docs\documentation_standards.md` (sects. 1-8). This file keeps
only the Helbreath additions: worked examples and the plan-folder rules. It was reduced 2026-10-20 (HB-0704) from the
original 11.6 KB project standard (user-directed, 2026-09-03). **Numbering is unchanged because other docs cite it;
local sect. 9 = global sect. 8**; there is no local sect. 8.*

## 1. Size only prompts a review (global sect. 1)

The verdict is written into the doc as one italic line under its title. Worked examples here: the KEPT WHOLE notes in
`.claude/design/effects/staged.md` and `.claude/design/decisions/world-objects/movement-and-pathfinding.md`, the
Contents note in `.claude/design/combat_design.md`, and `.claude/design/decisions/world-runtime-self-tests.md`.
Reads for one fact want splitting (the decisions ledger); a playbook read start-to-finish does not (but see sect. 6).

## 2. A lean index plus a sidecar folder (global sect. 2)

House style at every level: `.claude/design/decisions.md` + `.claude/design/decisions/`. The measured win: the
decisions ledger split made a lookup roughly 4.8x cheaper. A second level is fine when an area outgrows its index:
`decisions.md` points at `decisions/creatures-and-npcs.md`, which indexes that area's phase files.

## 3. Index entries (global sect. 3)

Status words used in our indexes: SETTLED / BUILT / PLAN / RETIRED / FIXED, with the date. An entry that needs 500
bytes to be decidable gets 500 bytes.

## 4. Binding rules are never demoted to a pointer (global sect. 4)

Two files auto-load (amended 2026-10-20, HB-0702): the global `~/.claude/CLAUDE.md` and the project `CLAUDE.md`. A rule
the global file states in full is not restated here; the project `CLAUDE.md` keeps only its local narrowing. A pointer
to the global file passes the test; a pointer to a doc does not.

## 5. Splitting obliges you to repair every reference (global sect. 5)

Grep `src/`, `.claude/docs/`, `.claude/design/`, `.claude/agents/` and the scripts for every moved path and heading.
Live examples from 2026-09-03: one plan split broke eight links at once; content moved one directory deeper kept
relative links correct for the old depth (`decisions/item-systems.md` inside `decisions/` resolves to
`decisions/decisions/item-systems.md`). A citation like "sect. 14" or ".claude/design/effects.md 10c" must still
resolve: say in the index which file carries which number, and note a pre-existing numbering collision rather than
renumbering. Where a file's path is cited, keep it as the index; never delete a file whose content is not fully
relocated (a stub beats an unexplained absence).

## 6. When NOT to split (global sect. 6)

`.claude/design/combat_design.md` is 11 sections averaging 1.5 KB that resolve each other's edge cases, so it stays
whole. **Operational docs may split, if no rule can be skipped by the split** (user-directed HB-0701, 2026-10-20): each
area's sidecar carries that area's own gotchas, and the index states the binding rules in full. Our two examples:
`.claude/docs/agent_bridge_playbook.md` and `.claude/docs/hba-workbench-mcp.md` (each an index plus a sidecar
directory). A split that leaves a gotcha only in a different sidecar than the tool it bites has failed.

## 7. A plan's FOLDER states how far its work got (global sect. 7)

`.claude/design/plans/` has three positions (user-directed, 2026-09-05); the label and the location must agree:

| where | means | example |
|---|---|---|
| `.claude/design/plans/completed/` | the work SHIPPED - the code is in the repo | `chat_system.md`, `agent_bridge_streaming.md` |
| `.claude/design/plans/partial/` | partly built: some phases shipped, some still open | `lighting-rework.md`, `cache-system.md` |
| `.claude/design/plans/` (the root) | designed or reviewed, **no code written**, plus anything in flight | `spells.md`, `skills.md`, `chat_lock.md` |

- **Sort by the CODE, never by the status line in the file.** Measured 2026-09-05: `chat_system.md` and both
  `player_interaction` files still said "PLAN, no production code was written" while the features were committed.
- **`completed/` REPLACES retiring a plan to `working/reference/historical/docs/plans/`** (user-directed, 2026-09-05):
  that tree is gitignored, so a fresh clone lost the plans. `completed/` stays tracked.
- **Extracting durable content still applies**: a method, contract or measurement recipe that outlives the effort goes
  to `.claude/docs/` (the load-time plan's method became `.claude/docs/performance_measurement.md`). The landed
  architecture belongs in the decisions ledger; a completed plan is the record of how it was built.
- Moving a plan means repairing every reference (sect. 5): the 2026-09-05 sort of seven files had 56 live
  citations, 41 of them in `src/`.

## 9. Citing code from a document that cannot be edited later (= global sect. 8)

Cite the FUNCTION, never the line; if a line number helps, parenthesise and date it: `(line 4900 as of 2026-09-07)`.

    GOOD   world_runtime_casting.cpp, world_runtime::handle_spell_release, gate 8
    BAD    world_runtime.cpp:4900

Origin: migration 0079's header cites `world_runtime.cpp:4864 / 6975` for gates that had already moved to 4931 / 7224.
A migration is append-only and checksummed, so such a citation can never be corrected. Nothing is retrofitted; this
governs new documents.
