# documentation standards (read before adding or restructuring a doc)

How docs are structured on this project, and why (user-directed, 2026-09-03): a monolith makes every narrow
question pay for the whole file.

## 1. The size threshold only prompts a review. It never decides anything.

A content-bearing doc over ~10 KB gets **assessed**. That is all the number does. Whether to split
is a judgment about what the document IS and how it is read - and **that judgment must be written
into the file**, so the next person does not re-litigate it, and does not blind-split a file for
being over a line.

Ask these, not "how big is it":

1. **What does a reader come here to find** - one specific fact, or the whole picture? A ledger
   consulted for a single past decision wants splitting. A playbook read start-to-finish before a
   session does not.
2. **Do the sections stand alone, or does each presuppose the ones before it?** If section 3 is
   meaningless without 1 and 2, they are one unit however many bytes they are.
3. **Is there shared context every section needs first?** If yes, it belongs in the index - and a
   "fat" index is then the correct shape, not a failed split.
4. **From the index alone, would a reader know which part they want?** If not, the split has failed
   no matter what the size numbers say: they will open two or three files to find out.
5. **How often is this consulted?** Structure earns its keep on a file read every session. A file
   read once a month does not justify the indirection.

Record the outcome in the file itself, in one italic line under the title - see the KEPT WHOLE notes
in `.claude/design/effects/staged.md` and `.claude/design/decisions/world-objects/movement-and-pathfinding.md`, and
the Contents note in `.claude/design/combat_design.md`.

**Cohesion beats every size target.** The failure modes, worst first:

1. Fragmenting a cohesive topic - now every question spans three files AND has to be reassembled.
   This costs more than the monolith did.
2. An index too thin to decide from, so the reader opens the wrong file and pays twice.
3. A section so large that reading it whole is most of the original cost.
4. A modest improvement. **A 1.3x saving on a file whose content genuinely belongs together is a
   good outcome, not a failed one.**

A modest saving from a clean split beats a large saving from a fragmented one. An entry or a section
that needs to be bigger to be clear should be bigger.

## 2. The pattern: an index file plus a sidecar directory

`topic.md` becomes the index; `topic/` holds the sections. Lowercase, hyphenated, the directory named
for the parent file's stem. This was already the house style at `.claude/design/decisions.md` +
`.claude/design/decisions/`; it is now the rule at every level.

- **The threshold does not apply to an index.** An index is the one file whose intended use is to be
  read whole. Its floor is set by how many topics it carries, and that is fine. Never shrink entries
  to hit a number.
- **The metric is index + ONE target versus the old monolith**, not the index's own size (the decisions
  ledger split made a lookup roughly 4.8x cheaper).
- **If an index outgrows usefulness, add another level of the same pattern** - a domain index
  pointing at per-domain indexes. Never shorten entries instead. Two hops has its own cost, so one
  level is preferable while it works: `.claude/design/decisions.md` points at
  `.claude/design/decisions/creatures-and-npcs.md`, which indexes that area's twelve phase files (nine when this
  was written), because listing them all in the top index would have duplicated the area index.

## 3. Index entries

- **An entry must be decidable without opening what it points at**: the topic, its status
  (SETTLED / BUILT / PLAN / RETIRED / FIXED, with the date), and one line of scope. **If an entry
  needs 500 bytes to be decidable, it gets 500 bytes.** This outranks any size target, because a
  too-thin entry makes the reader open two or three files - and that failure costs more than the
  saving.
- **Every pointer says WHEN to read the target** ("read before editing an archive", "read before
  changing combat timing"), not merely that it exists. A bare filename list gets ignored.
- **An index points; it never restates.** Every fact lives in exactly one place. Two copies disagree
  within a week and nobody knows which is current - which is the failure this whole structure exists
  to prevent.

## 4. Binding rules are never demoted to a pointer

Anything whose violation causes damage or cannot be undone stays stated **in full** in a file that
loads automatically every session. Two do (amended 2026-10-20): the global `~/.claude/CLAUDE.md` and the
project `CLAUDE.md`. The test: **if a session never opened the linked file, could it do damage?** If
yes, the rule must be readable in one of those two, and the detail file carries only the mechanism. A
pointer to the global file passes the test; a pointer to a doc does not. A rule the global file states
in full is not restated locally - the project `CLAUDE.md` keeps only its local narrowing.

A rule that lives behind a pointer is optional reading, and optional reading gets skipped.

## 5. Splitting obliges you to repair every reference

`grep` for every moved path AND every moved heading, across `src/`, `.claude/docs/`, `.claude/design/`,
`.claude/agents/` and the scripts. Two live examples from the day this standard was written:

- Splitting one plan file into two created **eight broken links in a single move** - every citation
  that named a section which had moved.
- Content moved one directory deeper carries relative links that were correct at the old depth. A
  `decisions/item-systems.md` link inside a file that now lives IN `decisions/` resolves to
  `decisions/decisions/item-systems.md`.

Also repair what the split turned into a lie: "see the section above", "the table below", "this
file" - all of those were true before the move.

**Preserve section numbering.** A citation like "sect. 14" or ".claude/design/effects.md 10c" must still
resolve, so keep the numbers and say in the index which file carries which number. Where a doc has a
pre-existing numbering collision, say so in the index rather than renumbering - renumbering breaks
every existing citation.

Where a file's own path must survive (something cites it), keep that path as the index rather than
deleting it. Never delete a file whose content has not been fully relocated; a stub that points at
the new location beats an unexplained absence.

## 6. When NOT to split

State this as plainly as the threshold, because it is the half that gets forgotten:

- **Sections that constantly cross-reference each other.** One read becomes three - worse than the
  monolith.
- **A file that is one continuous argument** rather than a set of topics. A reasoned 15 KB section
  is better than four 4 KB fragments of it.
- **Sections small enough that the sidecar files would be a few hundred bytes each.** The index plus
  a hop then costs more than it saves - `.claude/design/combat_design.md` is 11 sections averaging 1.5 KB
  that resolve each other's edge cases, so it stays whole.
- **Operational docs may split, if no rule can be skipped by the split** (user-directed HB-0701,
  2026-10-20). Each area's sidecar carries that area's own gotchas, and the index states the binding rules in
  full, so reading one sidecar never skips a rule. Examples: `.claude/docs/agent_bridge_playbook.md` and
  `.claude/docs/hba-workbench-mcp.md` (each an index plus a sidecar directory). A split that leaves a gotcha
  only in a different sidecar than the tool it bites has failed.

A Contents block costs a little and buys navigability. Do not add one to a file nobody navigates.

## 7. A plan's FOLDER states how far its work got

**The label and the location must agree.** A file titled BUILT sitting loose in the plans root is a
contradiction, and it makes the folder useless as a list of what is in flight. So the state is the
folder, not a line inside the file that a reader has to open the file to see.

`.claude/design/plans/` has three positions (user-directed, 2026-09-05):

| where | means | example |
|---|---|---|
| `.claude/design/plans/completed/` | the work SHIPPED - the code is in the repo | `chat_system.md`, `agent_bridge_streaming.md` |
| `.claude/design/plans/partial/` | partly built: some phases shipped, some still open | `lighting-rework.md`, `cache-system.md` |
| `.claude/design/plans/` (the root) | designed or reviewed, **no code written**, plus anything in flight | `spells.md`, `skills.md`, `chat_lock.md` |

The root is therefore "not started or being worked on now", which is exactly the list a session wants
when it asks what is open.

**Sort by the CODE, never by the status line in the file.** Those lines go stale the moment a change
lands - measured on the day this rule was written: `chat_system.md` and both `player_interaction`
files still said "PLAN, no production code was written" while the features they describe were already
committed. Grep for the thing the plan builds before deciding which folder it belongs in.

**`completed/` REPLACES retiring a finished plan to `working/reference/historical/docs/plans/`**
(user-directed, 2026-09-05). That older rule sent finished plans into a **gitignored** tree, so a
fresh clone lost them and the standard had to carry a whole sub-rule about extracting durable content
first to avoid dropping it out of the repo. Keeping them in `.claude/design/plans/completed/` keeps them
tracked, which removes that failure mode entirely.

Two things the move does NOT change:

- **Extracting durable content still applies.** A method, a contract or a measurement recipe that
  outlives the effort belongs in `.claude/docs/`, where it is found by someone who never knew the plan
  existed - the load-time plan's measurement method became
  `.claude/docs/performance_measurement.md`. Being tracked is not the same as being findable.
- **The landed architecture belongs in the decisions ledger.** A completed plan is the record of how
  a thing was decided and built, not the reference for how it works now.

**Moving a plan obliges you to repair every reference to it** - section 5, and it bites here harder
than anywhere, because plan paths are cited from source comments as well as docs. The 2026-09-05 sort
of seven files moved had **56 live citations**, 41 of them in `src/`.

## 9. citing code from a document that cannot be edited later

**Cite the FUNCTION, never the line.** A migration header, a decision entry and a plan all outlive the
code they describe, and a migration in particular is append-only and checksummed - it can never be
corrected. A line number rots on every edit above it, and it rots **silently**: it keeps pointing at
something, just not the thing it was written about. A function name survives every edit that does not
rename or delete the function, and when it IS renamed the citation fails LOUDLY - a grep returns
nothing and the reader knows to go looking.

    GOOD   world_runtime_casting.cpp, world_runtime::handle_spell_release, gate 8
    BAD    world_runtime.cpp:4900

**If a line number is genuinely useful for navigation, parenthesise it and date it** - `(line 4900 as
of 2026-09-07)` - so it reads as a snapshot rather than a fact.

Proposed by the `sql` agent 2026-09-07 after finding that migration 0079's header cites
`world_runtime.cpp:4864 / 6975` for gates that had already moved to 4931 / 7224 - by the time anyone
read it, both numbers pointed at unrelated code. **Nothing is retrofitted**; this governs new documents.
