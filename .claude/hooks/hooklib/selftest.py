"""The `--self-test` collector: every rule module's own cases and checks, then the few checks that span
modules - every message is ASCII, ENFORCE holds only the ids the user chose, and one call's C++ deny
and W3 deny are merged. Any entry point runs it:

    python -I -S .claude/hooks/std_guard.py --self-test
"""
from hooklib.output import combine_deny
from hooklib.policy import ENFORCE


def main():
    from hooklib.cpp_source import Source
    from hooklib.fixtures import C
    from rules.delete import w2_literal_delete_paths
    from rules.dispatch import w5_agent_spawns_agent
    from rules.execute import w1_dev_servers
    from rules.write import cpp
    from rules.write import w3_outside_root

    modules = (cpp, w1_dev_servers, w2_literal_delete_paths, w3_outside_root, w5_agent_spawns_agent)
    n_cases = 0
    failures = []
    for mod in modules:
        count, found = mod.run_self_test()
        n_cases += count
        failures.extend(found)
    MSG = {}
    for mod in modules:
        MSG.update(mod.MSG)
    # every message and log line is ASCII
    for rid, msg in MSG.items():
        try:
            msg.encode("ascii")
        except UnicodeEncodeError:
            failures.append("%s message is not ASCII" % rid)
    # only the ids the USER chose to enforce (W2 and W3, 2026-09-28); an agent never widens this
    if not ENFORCE <= frozenset({"W2", "W3"}):
        failures.append("ENFORCE holds an id the user did not choose to enforce")
    # combine_deny merges a std-rules deny with a W3 (tool) deny on the SAME call
    ev8 = {"tool_name": "Write", "cwd": w3_outside_root.W3_ROOT, "tool_input": {"file_path": "C:\\snap-f1\\x.md"}}
    w3_hits8 = w3_outside_root.evaluate_tool(ev8)
    verdict8 = w3_outside_root.decide_write_path(ev8, w3_hits8, enforce=frozenset({"W3"}))
    src9 = Source("short a = 0;\n", C, None, True, "Write")
    verdict9 = cpp.decide_source(src9, [("C18s", [(0, "short a = 0;")])], enforce=frozenset({"C18s"}))
    combined = combine_deny(verdict9, verdict8)
    combo_reason = (combined or {}).get("hookSpecificOutput", {}).get("permissionDecisionReason", "")
    if "C18s" not in combo_reason or "W3" not in combo_reason:
        failures.append("combine_deny did not merge a std-rules deny with a W3 (tool) deny")
    # rules: the C++ ids plus W1, W2 and W3 - the figure the monolith printed (W5 was never in it)
    print("self-test: %d cases, %d rules, %d failure(s)" % (n_cases, len(cpp.rule_ids()) + 3, len(failures)))
    for f in failures:
        print("  FAIL " + f.encode("ascii", "backslashreplace").decode("ascii"))
    return 0 if not failures else 1
