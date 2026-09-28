---
name: pattern-skill-agent
description: PM only. Use when the same medium-to-large piece of work has now been done the same way three times (a wave, a deploy, a merge, a verification pass), when the user says "we keep doing this" or "make this a skill", and when a session's work wraps up. Logs the instance in the candidates ledger and, once a pattern is established, has a skill drafted from the real instances, proven concise and correct, and installed only on the user's OK.
---

# pattern-skill-agent

Adapted from helbreath_war on 2026-09-28 at the user's request. The user's words there, 2026-09-25:
"once we have established a repeating pattern, we can create a skill for it so it is done the same
way everytime. However, we need to make sure it's concise and correct before we implement it."

`rule-hook-agent` turns a **rule** into a hook. This turns a **procedure** into a skill. A pattern
that carries a new rule goes to `rule-hook-agent` as well.

## What qualifies

Work of several steps, often across roles or tools, that went the same way each time and costs
something when a step is missed or reordered. Not a one-liner, not a rule (that is a hook), and not
a fixed command sequence with no judgement in it - that is a script under `src/tools/scripts/`, and
the skill, if any, calls it.

## Step 1 - log the instance (PM, every time)

Add a row to [`../CANDIDATES.md`](../CANDIDATES.md) under the pattern, or open a new pattern:
date, session id, what was done, and one line on how it differed from the last time. Do it when the
work finishes, not in a later sweep - the rows are the evidence.

**Established** = three logged instances that followed the same steps (two, if the user asks for the
skill). A step that varied between instances is either a parameter of the skill or a sign the
pattern is not settled yet.

## Step 2 - draft (one agent)

Agent type `claude`, background, model per `.claude/docs/team_workflow.md` (Pick each agent's model):
Sonnet by default, Opus when the instances disagree or an earlier draft failed. One skills agent at
a time; if one is running (`ListAgents`), SendMessage it instead. Brief it with the ledger rows and:

> Draft `SKILL.md` for the pattern "<pattern>" in `<PM scratchpad>/skills/<name>/`, never in the
> repo. Evidence: <ledger rows>. Model the shape on `.claude/skills/rule-hook-agent/SKILL.md`.
>
> 1. **From the instances only.** Read each instance's transcript or commits. Every step must appear
>    in at least two instances; say which. Nothing invented, nothing "nice to have".
> 2. **Point, don't copy.** A rule that lives in `CLAUDE.md`, `.claude/docs/` or `.claude/agents/`
>    is linked, not restated. Restated rules drift.
> 3. **Verify every name.** Each path, script, flag, tool and agent type is checked to exist (`ls`,
>    `Get-Help`, Grep). List what you checked.
> 4. **Dry run.** Walk the most recent instance through the draft on paper. Report each place the
>    draft would have done something different, and which is right.
> 5. **Concise.** The `description` says when to use it, in two sentences at most. Body under 80
>    lines. A step that is one command is one line. ASCII only.
> 6. Write nothing in the repo. Report: the draft's path, the step-to-instance table, the names
>    checked, the dry-run differences, and any rule found inside the pattern.

## Step 3 - prove it before installing

1. A second `claude` agent (Sonnet, briefed read-only: it reports and edits nothing) reads the draft
   against the ledger rows and the owning docs: correct (no unsupported step, no contradicted rule,
   no dead name) and concise (nothing that could go). Findings go back to the drafting agent.
2. Show the user the draft's path and three lines: what it covers, when it triggers, what it
   replaces. **Install only on the user's OK.**
3. Install (PM, project work): `backup.ps1 save -NewFiles` for the new file, copy it to
   `.claude/skills/<name>/SKILL.md`, mark the pattern `skill: <name>` in the ledger, add a Project
   bullet to `dev-changelog.md`, and save a memory pointing at the skill.

## Step 4 - first live use

The next time the pattern comes up, run the skill and log that instance too. Where the skill and
what actually had to happen differ, fix the skill, not the instance. A skill that has been worked
around twice is wrong; take it back to Step 2.
