"""The C++ coding-standard rules (user rules of 2026-09-28): one module per RULES.md section, each
registering its rule function(s) in hooklib.cpp_source.RULES with @rule and carrying its own MSG and
CASES. This aggregate imports them in RULES.md order - the order hits are logged, a deny is worded
and replay prints - merges their messages, and gives the entry point the uniform rule-module
interface (evaluate_tool, log_rows, decide) over one shared Source, so a file is read, lexed and
diffed once per call however many rules there are."""
import json
import time

from hooklib.cpp_source import RULES, Source, evaluate, evaluate_event, repo_rel
from hooklib.fixtures import C
from hooklib.output import SAMPLE_MAX
from hooklib.policy import ENFORCE, MODE
from rules.write.cpp import (c01_scope_indent, c02_short_comments, c03_constant_placement, c04_types_in_headers,
                             c05_pragma_and_includes, c07_using_namespace, c08_anonymous_namespace, c10_switch,
                             c11_initialized, c12_magic_numbers, c15_c_strings, c16_anonymous_structs,
                             c17_raw_arrays, c18_fixed_width_integers, c21_true_path_line)

# importing a module registers its rules, so this (RULES.md) order is also the registry's order
RULE_MODULES = (c01_scope_indent, c02_short_comments, c03_constant_placement, c04_types_in_headers,
                c05_pragma_and_includes, c07_using_namespace, c08_anonymous_namespace, c10_switch,
                c11_initialized, c12_magic_numbers, c15_c_strings, c16_anonymous_structs, c17_raw_arrays,
                c18_fixed_width_integers, c21_true_path_line)
MSG = {rid: text for mod in RULE_MODULES for rid, text in mod.MSG.items()}


def rule_ids():
    """Every registered C++ rule id."""
    return {rid for rid, _fn, _n in RULES}


def evaluate_tool(event):
    """[(src, rule id, [(line index, excerpt), ...]), ...] for a Write/Edit/MultiEdit of C++ under
    src/; [] for anything else."""
    src, hits = evaluate_event(event)
    return [(src, rid, found) for rid, found in hits]


def log_rows(event, tool_hits, shell_hits, ms):
    ts = time.strftime("%Y-%m-%dT%H:%M:%S%z")
    return [{
        "ts": ts, "mode": "enforce" if rid in ENFORCE else MODE, "rule": rid,
        "tool": event.get("tool_name"), "file": src.rel, "whole": src.whole, "n": len(found),
        "lines": [ln + 1 for ln, _ in found[:SAMPLE_MAX]],
        "sample": [t for _, t in found[:SAMPLE_MAX]],
        "session": event.get("session_id"), "agent": event.get("agent_id"),
        "ms": ms, "msg": MSG.get(rid, ""),
    } for src, rid, found in tool_hits]


def decide_source(src, hits, enforce=None):
    """The PreToolUse deny for the hits whose id is enforced, or None. Log-only ids never deny."""
    enforce = ENFORCE if enforce is None else enforce
    denied = [(rid, found) for rid, found in hits if rid in enforce]
    if not denied:
        return None
    reasons = ["%s: %s:%d `%s` - %s" % (rid, src.rel, found[0][0] + 1, found[0][1], MSG.get(rid, ""))
               for rid, found in denied]
    return {"hookSpecificOutput": {"hookEventName": "PreToolUse", "permissionDecision": "deny",
                                   "permissionDecisionReason": " | ".join(reasons)}}


def decide(event, tool_hits, shell_hits, enforce=None):
    """decide_source over this call's one Source."""
    if not tool_hits:
        return None
    return decide_source(tool_hits[0][0], [(rid, found) for _src, rid, found in tool_hits], enforce)


def run_self_test():
    """(case count, [failure, ...]): every rule module's own CASES and checks, then the ones that
    span them - which paths are policed, and the deny path."""
    n_cases = 0
    failures = []
    for mod in RULE_MODULES:
        count, found = mod.run_self_test()
        n_cases += count
        failures.extend(found)
    # paths: vendored, scratch and non-C++ files are not ours
    for p in ("C:/r/Helbreath/external/hba/include/a.h", "C:/r/Helbreath/working/.claude-working/x.cpp",
              "C:/r/Helbreath/src/tools/scripts/a.py", "C:/r/Helbreath/reference/original/src/client/a.cpp"):
        if repo_rel(p) is not None:
            failures.append("path should be skipped: " + p)
    if repo_rel("C:\\r\\Helbreath\\src\\client\\game\\a.cpp") != "src/client/game/a.cpp":
        failures.append("repo_rel failed on a Windows path")
    # the deny path: an enforced id denies with an ASCII PreToolUse decision, a log-only id does not
    src = Source("short a = 0;\nint b[4] = {};\n", C, None, True, "Write")
    hits = evaluate(src)
    verdict = decide_source(src, hits, enforce=frozenset({"C18s"}))
    out = (verdict or {}).get("hookSpecificOutput", {})
    if out.get("permissionDecision") != "deny" or "C18s" not in out.get("permissionDecisionReason", "") \
            or "C17" in out.get("permissionDecisionReason", ""):
        failures.append("an ENFORCE id did not deny alone")
    else:
        try:
            json.dumps(verdict, ensure_ascii=True).encode("ascii")
        except UnicodeEncodeError:
            failures.append("deny output is not ASCII")
    if decide_source(src, hits, enforce=frozenset({"C2"})) is not None or \
            decide_source(src, hits, enforce=frozenset()) is not None:
        failures.append("a log-only id denied")
    return n_cases, failures
