"""The `--self-test` collector: every module's own cases and checks, then the checks that span modules - every
message is ASCII, ENFORCE is empty, deny verdicts merge, and one module's error never drops another's deny.

    python -I -S .claude/hooks/std_guard.py --self-test
"""
from hooklib.policy import ENFORCE


def main():
    from rules.write import lk1_lang_keys
    from hooklib import output, waiver

    modules = (lk1_lang_keys, waiver, output)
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
    # the project enforces nothing (HB-0703); an agent never widens this
    if ENFORCE:
        failures.append("ENFORCE must be empty: the global guards enforce")
    # combine_deny merges two denies into one decision
    combined = output.combine_deny(output.deny("RULE-A reason"), output.deny("RULE-B reason"))
    combo_reason = (combined or {}).get("hookSpecificOutput", {}).get("permissionDecisionReason", "")
    if "RULE-A" not in combo_reason or "RULE-B" not in combo_reason:
        failures.append("combine_deny did not merge two denies")
    # one module's error never drops another's enforced deny: a module that raises in evaluate, and one
    # whose hit raises in decide, sit beside an enforcing stub and its deny still comes out; each raise leaves one
    # ASCII breadcrumb row (module, phase, exception type) in a temporary hits log, and a breadcrumb that
    # cannot be written raises nothing
    import json
    import os
    import tempfile
    import types
    from hooklib import runner

    def boom(_event, *_rest):
        raise RuntimeError("secret detail")
    ev8 = {"tool_name": "Write", "tool_input": {"file_path": "x.md", "content": "x"}}
    enforcing = types.SimpleNamespace(__name__="rules.x.enforcing", evaluate_tool=lambda _e: [("hit",)],
                                      log_rows=lambda *_a: [], MSG={},
                                      decide=lambda _e, _t, _s, enforce=None: output.deny("ENF deny"))
    broken = types.SimpleNamespace(__name__="rules.x.broken", evaluate_tool=boom, evaluate_shell=boom, decide=boom,
                                   log_rows=boom, MSG={})
    half = types.SimpleNamespace(__name__="rules.x.half", evaluate_tool=lambda _e: [("hit",)], decide=boom,
                                 log_rows=boom, MSG={})
    real_path = output.HITS_PATH
    n_cases += 6
    with tempfile.TemporaryDirectory(prefix="isolation_selftest_") as tmp:
        output.HITS_PATH = os.path.join(tmp, "hooks", "hits.jsonl")
        try:
            results = runner.run(ev8, [broken, half, enforcing])
            if results[0][1:] != ([], []):
                failures.append("runner.run kept the findings of a module that raised")
            isolated_reason = ((runner.decide_all(ev8, [(m, th, sh) for m, th, sh in results if th or sh]) or {})
                               .get("hookSpecificOutput", {}).get("permissionDecisionReason", ""))
            if "ENF" not in isolated_reason:
                failures.append("a module that raised dropped the enforced deny")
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
    # rules: LK1c and LK1k
    print("self-test: %d cases, %d rules, %d failure(s)" % (n_cases, len(lk1_lang_keys.MSG), len(failures)))
    for f in failures:
        print("  FAIL " + f.encode("ascii", "backslashreplace").decode("ascii"))
    return 0 if not failures else 1
