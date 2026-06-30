# changelog format

`changelog.md` at the repo root is maintained for every completed change. It always holds
exactly **one living entry** describing everything pending since the last commit (it is not a
running history - committed work is cleared out). This is a binding user rule; the summary
lives in `CLAUDE.md`.

**Keep it short and concise.** Terse bullets and a brief summary. The changelog records *what*
changed for a reader who does not read code - not *how* it was built. No implementation
walk-throughs, no exhaustive detail. When in doubt, cut.

## Before writing

Run `git status --porcelain` and branch on the result:

- **Tree clean** -> clear the file and write a fresh entry.
- **Tree dirty and the file is non-empty** -> **merge** the new work into the existing entry:
  drop each new bullet into the appropriate category, revise the title so it covers the full
  pending set, and revise the summary and date. Never stack a second titled entry below the
  first.

## Entry format (in this order)

1. First line: `## <title>` - one plain sentence describing the pending set. **No dates in
   the title.**
2. Category sections, in this fixed order, including **only** the non-empty ones:
   `**Fixed**`, `**Added**`, `**Changed**`, `**Removed**`, `**Docs**`. Each holds short,
   non-technical bullets - **one sentence each** (two only if truly needed): the change a
   player or user would notice, not how it was built. No jargon, file paths, or API / symbol
   names, and no multi-sentence explanations.
3. Last line: `Summary: <one or two short sentences> (YYYY-MM-DD)`. A brief, plain-language
   recap of the whole set - **not** a feature-by-feature walk-through or an implementation
   rundown. If it runs past two sentences, it is too long - cut it back.

## Why

The entry is the human-facing record of a change set, written for someone who does not read
code. Keeping it to one living entry means the next commit message can be assembled from a
single, current description rather than reconciling a stack of stale fragments.
