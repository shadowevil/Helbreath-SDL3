"""PreToolUse Write|Edit|MultiEdit|NotebookEdit. The project keeps exactly one hook rule (HB-0703, 2026-10-20):
LK1c/LK1k (no raw keys: a src/client lang id that is not in lang.json), log-only. Every other rule that lived here
was retired; the global guards in ~/.claude/hooks enforce what is still enforced (writes outside the project, W2 deletes).

Hits go to build/hooks/hits.jsonl. Only an id in hooklib/policy.py ENFORCE (empty) denies; any error allows the call.

    python -I -S .claude/hooks/std_guard.py --self-test     (runs every module's self-test)
"""
import os
import sys

# python -I leaves the script's own directory off sys.path; hooklib/ and rules/ import from it
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

ACTIONS_FOR_TOOL = {"Write": ("write",), "Edit": ("write",), "MultiEdit": ("write",), "NotebookEdit": ("write",)}


def main():
    try:
        from hooklib import runner
        from rules.write import lk1_lang_keys
        runner.main(ACTIONS_FOR_TOOL, {"write": (lk1_lang_keys,)})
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
