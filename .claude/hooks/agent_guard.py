"""PreToolUse Agent|Task: one rule over an agent dispatch (W5).

W5: "Agents do not spawn agents; only the PM dispatches" (CLAUDE.md "the team"; incident 2026-09-28,
a filer sub-agent spawned 8 agents). Fires when the hook input carries `agent_id`, which is present
only inside a sub-agent. Log-only - never in hb_hooks.ENFORCE; enforcing is the user's call.

Hits go to build/hooks/hits.jsonl. Any error allows the call and prints nothing. The rule lives in
hb_hooks.py (evaluate_agent_spawn_event, log_agent_spawn_hits, decide_agent_spawn, main_agent);
`python .claude/hooks/hb_hooks.py --self-test` runs it.
"""
import os
import sys

# python -I leaves the script's own directory off sys.path
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

try:
    import hb_hooks
    hb_hooks.main_agent()
except SystemExit:
    raise
except BaseException:
    # a broken rule library must never block, print or fail a tool call
    pass
sys.exit(0)
