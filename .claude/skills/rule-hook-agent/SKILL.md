---
name: rule-hook-agent
description: PM only. Use whenever the user states a new standard, rule or ruling ("this is the standard", "going forward", "from now on", "never ...", "always ...", "must ..."). Records the rule where it belongs, then has an agent decide whether a Claude Code hook can enforce it and, if so, stage it in log-only mode with self-tests and a replay measurement.
---

# rule-hook-agent

Adapted from helbreath_war on 2026-09-28 at the user's request. The user's words there, 2026-09-22:
"anytime I say this is a new standard or something along those lines, we should launch that to
determine if it's hook worthy." And: "Compliance is key."

A written rule is a request; a hook is enforcement. Every new standard is asked "can a hook check
this?" when it is made, not in a later sweep.

## When to run it

Any user message that sets or changes a standard: "this is the standard", "going forward", "from now
on", "never", "always", "must", "we do not want X ever", or a correction of how agents work ("you are
not allowed to", "stop doing"). Do not wait to be asked or for the rule's own work to finish. Run it
once per rule; one message with several rules is one brief.

## Step 1 - the PM records the rule (before dispatching)

1. Quote it exactly, dated `(user rule, YYYY-MM-DD)`, where it is owned: `CLAUDE.md` if it is
   binding, the matching `.claude/docs/` file for a working rule, `.claude/agents/<role>.md` for one
   role, a `.claude/design/decisions/` file for a design rule. `backup.ps1 save` first; add a Project bullet
   to `dev-changelog.md`.
2. Save or update a memory (`feedback` or `project`) so it survives the session.

## Step 2 - dispatch the agent

Agent type `claude`, background. Model per `.claude/docs/team_workflow.md`: Sonnet to add a rule to
the existing framework, Opus when the framework does not exist yet or the rule is hard to classify.
One hooks agent at a time - if one is running (`ListAgents`), SendMessage it the rule instead.

> The user stated a new standard on <date>: "<exact words>", recorded at <file:line>. Decide whether
> a Claude Code hook can enforce it, and if so stage it.
>
> The framework is `.claude/hooks/`: `hb_hooks.py` (rule table, one message per rule id saying what
> to do instead, `--self-test`), `replay.py` (runs the rules over past session transcripts in
> `~/.claude/projects/C--Users-ShadowEvil-source-Helbreath-SDL-Helbreath/*.jsonl`), `RULES.md` (one
> section per rule) and the wiring in `.claude/settings.json`. **If it does not exist yet, create
> the minimum of it**: stdlib-only Python run as bare `python`, log-only by default, hits appended to
> `build/hooks/hits.jsonl`. `helbreath_war/projects/.claude/hooks/` may be read for reference; copy
> nothing wholesale.
>
> 1. Classify: (a) already covered - name the rule id; (b) hookable; (c) partly checkable - say
>    which part; (d) not hookable - say why. Say whether a build-time check under
>    `src/tools/scripts/` or a git hook would fit better.
> 2. For (b)/(c): add a rule in LOG-ONLY mode - a new id, its message, must-fire and
>    must-not-fire self-test cases, and a `replay.py` run with the hit count and a false-positive
>    sample. Never put it in the enforce set; that is not your call.
> 3. Work on a copy of `.claude/hooks/` and `.claude/settings.json` in `<PM scratchpad>/hooks/`,
>    never on the live files. After every edit run `python -m py_compile` and
>    `hb_hooks.py --self-test` first. Hooks fail open, are fast, print ASCII only (the console is
>    cp1252) and never block while log-only. Touch nothing else in the repo.
> 4. Add the rule's section to `RULES.md`: the rule, its source, the class, the id, the
>    measurements. The rule's text in its owning doc will point at the id.
> 5. Report: the staged path, class, rule id, self-test result, replay numbers, and whether you
>    think it is ready to enforce.

## Step 3 - after it reports

1. A second `claude` agent (Sonnet, briefed read-only: it reports and edits nothing) audits the
   staged rule. Findings go back to the hooks agent.
2. Install (PM, project work): `backup.ps1 save` over `.claude/hooks/` and `.claude/settings.json`,
   copy the staged files in, re-run `--self-test` from the live path, and point the rule's text in
   its owning doc at the id.
3. Tell the user in a line or two: hookable or not, the id, log-only, and the enforce recommendation.
4. **Enforcing is the user's call** until they delegate it. The helbreath_war delegation of
   2026-09-22 was given for that workspace, not this one. Recommend a rule for enforcement once it
   has run log-only on live traffic, its hits are all true positives, and a review has passed it.
