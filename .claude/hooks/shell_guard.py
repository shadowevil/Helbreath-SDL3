"""PreToolUse Bash|PowerShell: three rules over the typed command line (W1, W2, W3).

W1: "the PM is the only one who starts, stops or restarts the dev servers" (user rule 2026-09-28,
team_workflow.md). Log-only - never in hb_hooks.ENFORCE.

W2: "delete by fully qualified path only" (user rule 2026-09-28, environment.md sect. 1). Written
enforce-ready but staged log-only; moving its id into hb_hooks.ENFORCE is the PM's call, not this
hook's.

Hits go to build/hooks/hits.jsonl. Any error allows the call and prints nothing. The rules live in
hb_hooks.py (evaluate_shell_event, log_shell_hits, decide_shell, main_shell);
`python .claude/hooks/hb_hooks.py --self-test` runs them.
"""
import os
import sys

# python -I leaves the script's own directory off sys.path
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

try:
    import hb_hooks
    hb_hooks.main_shell()
except SystemExit:
    raise
except BaseException:
    # a broken rule library must never block, print or fail a tool call
    pass
sys.exit(0)
