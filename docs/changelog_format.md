# changelog format

`changelog.md` at the repo root is maintained for every completed change. It always holds
exactly **one living entry** describing everything pending since the last commit (it is not a
running history - committed work is cleared out). This is a binding user rule; the summary
lives in `CLAUDE.md`.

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
   `**Fixed**`, `**Added**`, `**Changed**`, `**Removed**`, `**Docs**`. Each holds
   non-technical bullets - no jargon, no file paths, no API or symbol names. Describe what a
   player or user would notice, not how it was implemented.
3. Last line: `Summary: <one or two sentences> (YYYY-MM-DD)`.

## Why

The entry is the human-facing record of a change set, written for someone who does not read
code. Keeping it to one living entry means the next commit message can be assembled from a
single, current description rather than reconciling a stack of stale fragments.
