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
    from rules.execute import g1_working_untracked, w1_dev_servers
    from rules.read import d1_whole_file_dump
    from rules.write import a1_sharp_scaling
    from rules.write import f1_vs_filters
    from rules.write import lk1_lang_keys
    from rules.write import pt1_player_text
    from rules.write import wk1_database_values
    from rules.write import cpp
    from hooklib import output, waiver
    from rules.write import p1_popup_buttons
    from rules.write import p2_popup_centre
    from rules.write import s1_schemata_gap
    from rules.write import w3_outside_root

    modules = (cpp, w1_dev_servers, g1_working_untracked, w2_literal_delete_paths, w3_outside_root, w5_agent_spawns_agent, s1_schemata_gap,
               a1_sharp_scaling, p1_popup_buttons, p2_popup_centre, f1_vs_filters, wk1_database_values, pt1_player_text, lk1_lang_keys, d1_whole_file_dump, waiver, output)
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
    # one module's error never drops another's enforced deny: a module that raises in evaluate, and one
    # whose hit raises in decide, sit beside W3 and the W3 deny still comes out; each raise leaves one
    # ASCII breadcrumb row (module, phase, exception type) in a temporary hits log, and a breadcrumb that
    # cannot be written raises nothing
    import json
    import os
    import tempfile
    import types
    from hooklib import runner

    def boom(_event, *_rest):
        raise RuntimeError("secret detail")
    broken = types.SimpleNamespace(__name__="rules.x.broken", evaluate_tool=boom, evaluate_shell=boom, decide=boom,
                                   log_rows=boom, MSG={})
    half = types.SimpleNamespace(__name__="rules.x.half", evaluate_tool=lambda _e: [("hit",)], decide=boom,
                                 log_rows=boom, MSG={})
    real_path = output.HITS_PATH
    n_cases += 6
    with tempfile.TemporaryDirectory(prefix="isolation_selftest_") as tmp:
        output.HITS_PATH = os.path.join(tmp, "hooks", "hits.jsonl")
        try:
            results = runner.run(ev8, [broken, half, w3_outside_root])
            if results[0][1:] != ([], []):
                failures.append("runner.run kept the findings of a module that raised")
            isolated_reason = ((runner.decide_all(ev8, [(m, th, sh) for m, th, sh in results if th or sh]) or {})
                               .get("hookSpecificOutput", {}).get("permissionDecisionReason", ""))
            if "W3" not in isolated_reason:
                failures.append("a module that raised dropped the enforced W3 deny")
            if runner.decide_all(ev8, [(broken, [("hit",)], [])]) is not None:
                failures.append("decide_all denied on a module whose decide raised")
            try:
                with open(output.HITS_PATH, encoding="ascii") as fh:
                    crumbs = [json.loads(line) for line in fh.read().splitlines()]
            except OSError:
                crumbs = []
            samples = [c["sample"][0] for c in crumbs if c.get("rule") == "hook-error"]
            if not (any(x.startswith("rules.x.broken evaluate_tool RuntimeError") for x in samples)
                    and any(x.startswith("rules.x.broken evaluate_shell RuntimeError") for x in samples)
                    and any(x.startswith("rules.x.broken decide RuntimeError") for x in samples)):
                failures.append("no breadcrumb for a raising module: %r" % (samples,))
            if any("secret detail" in json.dumps(c) for c in crumbs):
                failures.append("a breadcrumb carried the exception message")
            # a breadcrumb that cannot be written (the log path is under a plain file) raises nothing
            blocker = os.path.join(tmp, "blocker")
            with open(blocker, "w", encoding="ascii") as fh:
                fh.write("x")
            output.HITS_PATH = os.path.join(blocker, "hooks", "hits.jsonl")
            try:
                output.breadcrumb(broken, "evaluate_tool", RuntimeError("x"), ev8)
                runner.run(ev8, [broken])
            except Exception as exc:
                failures.append("a breadcrumb raised: %r" % (exc,))
        finally:
            output.HITS_PATH = real_path
    # rules: the C++ ids plus W1, W2 and W3 - the figure the monolith printed (W5 was never in it)
    print("self-test: %d cases, %d rules, %d failure(s)" % (n_cases, len(cpp.rule_ids()) + 3, len(failures)))
    for f in failures:
        print("  FAIL " + f.encode("ascii", "backslashreplace").decode("ascii"))
    return 0 if not failures else 1
