# agent bridge playbook sect. 7 - gotchas (a pointer)

*Part of [`agent_bridge_playbook.md`](../agent_bridge_playbook.md) (the index). A stub for old "sect. 7" citations.*

Every gotcha now sits under `## Gotchas` at the end of the sidecar for its area: sects. 3, 3b, 3c, 4, 5, 6 and 8 (sects. 2,
2a, 2b and 3a have none). Each index entry names its gotchas; to find one you remember by symptom,
`grep -n "## Gotchas" .claude/docs/agent_bridge_playbook/*.md`, then read that section. Before concluding a feature is
broken, read the `## Gotchas` of the area you were driving (a silent world click, stale widget bounds, a wait registered
after its trigger and a swallowed HUD click are the usual false alarms).
