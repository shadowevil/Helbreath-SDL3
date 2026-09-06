## The changelogs now accumulate across a branch instead of resetting at every commit

### Project

**Changed**
- Both changelogs are cleared **when a new branch is cut, never at a commit** (user rule, 2026-09-05), so the living entry accumulates the whole branch's work and is complete by the time the branch is PR'd.
- The "which state am I in" test changed with it: read the FILE, not the tree. Empty file -> fresh entry (a newly cut branch); non-empty -> merge into it. `git status --porcelain` no longer decides, because a clean tree right after a commit still carries a live entry that must be kept.
- `changelog_format.md` gained a "When to clear" section stating that clearing is a branch event, and records the consequence for commit messages: the entry grows over the branch, so a later commit's message restates work an earlier one already described - intended, and not a reason to trim the entry.
- `CLAUDE.md`'s git bullet and changelog bullet, and `team_workflow.md`'s change-set lifecycle steps 6-8, all restated to match; step 8 no longer clears anything.

Summary: the changelog lifecycle moved from per-commit to per-branch across `CLAUDE.md`, `claude_docs/changelog_format.md` and `claude_docs/team_workflow.md`, with the file's own emptiness replacing the working tree as the signal for fresh-vs-merge. (2026-09-05)
