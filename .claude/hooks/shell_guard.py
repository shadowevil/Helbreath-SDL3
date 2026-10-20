"""PreToolUse Bash|PowerShell. A typed command line can execute, delete and write, so the call runs
rules/execute/ (W1, the dev servers are the PM's; G1, nothing under working/ is staged - both log-only), rules/delete/ (W2, delete by fully
qualified path only) and rules/write/ (W3, every write - redirects, copies, moves, deletes - stays inside the
project root; A1, an inline Python script that resizes art with a soft filter; F1f/F1p/F1s, a script that files a family
member flat in a .vcxproj.filters - both log-only), in that order, then rules/read/ (D1, a long file printed whole by cat / sed -n / Get-Content - log-only).

Hits go to build/hooks/hits.jsonl. Only an id in hooklib/policy.py ENFORCE ({"W2", "W3"}) denies, by
printing one PreToolUse decision merging every rule's reason; any error allows the call.

    python -I -S .claude/hooks/shell_guard.py --self-test   (runs every rule module's self-test)
"""
import os
import sys

# python -I leaves the script's own directory off sys.path; hooklib/ and rules/ import from it
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

ACTIONS_FOR_TOOL = {"Bash": ("execute", "delete", "write", "read"), "PowerShell": ("execute", "delete", "write", "read")}


def main():
    try:
        from hooklib import runner
        from rules.delete import w2_literal_delete_paths
        from rules.execute import g1_working_untracked, w1_dev_servers
        from rules.read import d1_whole_file_dump
        from rules.write import a1_sharp_scaling
        from rules.write import f1_vs_filters
        from rules.write import w3_outside_root
        runner.main(ACTIONS_FOR_TOOL, {"execute": (w1_dev_servers, g1_working_untracked), "delete": (w2_literal_delete_paths,),
                                       "write": (w3_outside_root, a1_sharp_scaling, f1_vs_filters),
                                       "read": (d1_whole_file_dump,)})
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
