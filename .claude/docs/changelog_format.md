# changelog format

Every completed change is recorded in **two** files at the repo root, written as one step each:

| File | Audience | Content |
| --- | --- | --- |
| `user-changelog.md` | players and non-coders | Generalized bug fixes, feature additions and feature changes - what someone would notice playing the game |
| `dev-changelog.md` | the team | Verbose and technical, split by the agent that did the work |

Both hold **exactly one living entry** covering everything done so far ON THIS BRANCH, and
**both are cleared when a NEW BRANCH is cut - never at a commit** (binding user rule, 2026-09-05).
They are not running histories, but they are not per-commit either: the entry accumulates across
every commit on the branch, so that when the branch is PR'd it already describes the whole effort.
The summary lives in `CLAUDE.md`. Committed history is `git log`.

`changelog.md` is retired. It was a single mixed file; its role is now split across the two above.

## When to clear

**Clearing is a BRANCH event, not a commit event.** Cut a new working branch -> clear both files as
the first act on it, before any work lands. That is the only time either file is emptied.

A commit never clears them. The entry that produced the commit message stays in place and the next
piece of work on that branch merges into it, so the files always describe the branch, not the last
commit.

## Before writing either file

**Read the file itself** - the tree's state is irrelevant now, because a clean tree right after a
commit still has a live entry that must be kept:

- **File empty** -> write a fresh entry (this is a newly cut branch).
- **File non-empty** -> **merge** the new work into the existing entry: drop each new bullet into
  its category, revise the title so it covers everything the branch has done, and revise the
  summary and date. Never stack a second titled entry below the first.

**The consequence for commit messages, stated so it is not a surprise:** the message is assembled
from `user-changelog.md`, and that entry now grows over the branch - so a later commit's message
restates work already described by an earlier one. That is intended. The message describes the
branch's state at that commit, and the final one is the complete entry the PR wants. Do not trim
the entry to make one commit message tidier; the entry belongs to the branch.

The two files always describe the SAME pending change set and carry the SAME title. Write the
dev entry first (it is assembled from what the agents reported), then generalize it into the user
entry - never the reverse, or detail gets invented rather than summarized.

## `user-changelog.md`

1. First line: `## <title>` - one plain sentence describing the pending set. **No dates in the
   title.**
2. Category sections, in this fixed order, including **only** the non-empty ones:
   `**Fixed**`, `**Added**`, `**Changed**`, `**Removed**`.
3. Last line: `Summary: <one or two short sentences> (YYYY-MM-DD)`.

Rules:

- **One sentence per bullet** (two only if truly needed). Terse.
- No jargon, file paths, function names, table names, packet names or agent names.
- Describe the change a player would notice, never how it was built.
- Documentation, tooling, build and refactor work does **not** appear here unless a user would
  actually notice it. That work lives in the dev changelog's Project section.
- The summary is a plain-language recap of the whole set, not a feature-by-feature walk-through.
  If it runs past two sentences, cut it back.

## `dev-changelog.md`

1. First line: `## <title>` - the same title as `user-changelog.md`.
2. Agent sections, in this fixed order, including **only** the non-empty ones:
   `### SQL`, `### Server (login/world)`, `### Client`, `### Project`.
3. Inside each agent section, category sub-groups in this fixed order, including only the
   non-empty ones: `**Fixed**`, `**Added**`, `**Changed**`, `**Removed**`.
4. Last line: `Summary: <one or two technical sentences naming the areas touched> (YYYY-MM-DD)`.

What goes in which section:

- **SQL** - migrations, schema, seed data, the database access layer and the migration runner.
- **Server (login/world)** - both server processes and the server side of the wire protocol. Say
  which server when it matters; a change affecting both says so.
- **Client** - the client process, its assets, and the client side of the wire protocol.
- **Project** - work owned by no specialist: documentation, build scripts, versioning, tooling,
  repo layout, agent definitions.

Rules:

- Technical detail is wanted here: file paths, symbol names, table and column names, migration
  numbers, packet names, config keys.
- Still **one sentence per bullet**. Verbose means precise, not rambling - no implementation
  walk-throughs.
- A cross-boundary change appears in **both** sections it touched, each from that side's point of
  view, and each naming the contract (`requires hb_world data migration 0005`, `matches new
  msg_item_repair fields`).
- Each agent reports its own bullets; the project manager merges them. Agents never edit this
  file directly - `.claude/docs/team_workflow/7-reporting-and-changelogs.md`.

## Why

The two files answer two different questions. `user-changelog.md` is the human-facing record for
someone who does not read code, and the next commit message is assembled from it.
`dev-changelog.md` is the engineering record of the same set, split so it is obvious which area
each change landed in and which contracts crossed a boundary. Keeping one living entry in each
means a commit is described by a single current pair rather than a stack of stale fragments.
