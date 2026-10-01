"""PreToolUse Agent|Task. A call to the Agent tool is a dispatch, so the call runs rules/dispatch/ (W5,
agents do not spawn agents - log-only; enforcing is the user's call). Fires only when the hook input
carries `agent_id`, which is present only inside a sub-agent.

Hits go to build/hooks/hits.jsonl. Only an id in hooklib/policy.py ENFORCE denies (W5 is not in it);
any error allows the call and prints nothing.

    python -I -S .claude/hooks/agent_guard.py --self-test   (runs every rule module's self-test)
"""
import os
import sys

# python -I leaves the script's own directory off sys.path; hooklib/ and rules/ import from it
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

ACTIONS_FOR_TOOL = {"Agent": ("dispatch",), "Task": ("dispatch",)}


def main():
    try:
        from hooklib import runner
        from rules.dispatch import w5_agent_spawns_agent
        runner.main(ACTIONS_FOR_TOOL, {"dispatch": (w5_agent_spawns_agent,)})
    except SystemExit:
        raise
    except BaseException:
        pass  # a broken rule library must never block, print or fail a tool call
    sys.exit(0)


if __name__ == "__main__":
    if "--self-test" in sys.argv:
        from hooklib import selftest
        sys.exit(selftest.main())
    main()
