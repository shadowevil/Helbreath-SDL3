"""PreToolUse Write|Edit|MultiEdit|NotebookEdit: the 2026-09-28 coding standards (C++ only, the
first three tools) and W3 (every write stays inside the project root; all four tools, any path).

Hits go to build/hooks/hits.jsonl. Only an id in hb_hooks.ENFORCE (empty today) denies,
by printing a PreToolUse decision; any error allows the call. The rules live in
hb_hooks.py (main() runs both checks and combines their verdicts);
`python .claude/hooks/hb_hooks.py --self-test` runs them.
"""
import os
import sys

# python -I leaves the script's own directory off sys.path
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

try:
    import hb_hooks
    hb_hooks.main()
except SystemExit:
    raise
except BaseException:
    # a broken rule library must never block, print or fail a tool call
    pass
sys.exit(0)
