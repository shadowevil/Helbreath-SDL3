# Advisor usage log

User rule, 2026-11-18: "going forward we measure any agent that uses advisor". Tokens are measured from the agent's
transcript. Costs are derived at API list prices and are for comparison only. Advisor tokens come from
`usage.iterations` entries of type `advisor_message`.

## Cost per 1% of weekly usage

Gauge: list-price $ spent between two `get_usage` readings / weekly % gained. The plan reports whole percents, so
quote a ratio only after at least 3 points have moved.

| Reading (UTC) | Weekly all | Weekly Fable | Note |
|---|---|---|---|
| 2026-11-22 ~05:00 | 0% | 0% | baseline; about $5 of agent spend and this session since the reset still read 0% |
| 2026-11-22 ~05:50 | 0% | 0% | after the re-review, repack and deploy; still 0% |

Back-calculation (derived, 2026-11-22): every local transcript in the previous week (11-15 01:00 to 11-22 01:00 UTC),
which ended at the weekly limit, sums to about $2,329 list price (Opus $1,704, Fable $435, Sonnet $191). If that
week reached 100%, 1% is about $23 list price. This is unverified: it leaves out usage from other machines and
claude.ai, and the exact time the limit was hit was not found. User 2026-11-22: "the dollar value is fine" - no
further calibration work.

## Per-agent log

| Date | Task | Agent model | Advisor model | Calls | Advisor in / out | Agent cost | Advisor cost | Total | Review result |
|---|---|---|---|---|---|---|---|---|---|
| 2026-11-18 | Client support for new player models | Sonnet 5.5 | Fable 5.2 | 1 | 204,243 / 20,755 | $6.03 | $2.46 | $8.49 (first pass) | FAIL, 4 must-fix |
| 2026-11-21 | Same agent, fix passes 2-3 (briefed FORBIDDEN) | Sonnet 5.5 | Fable 5.2 | 0 new (1 total) | 0 new | $4.96 ($10.99 cumulative) | $0 | $4.96 ($13.45 cumulative) | PASS, 3 nits |
