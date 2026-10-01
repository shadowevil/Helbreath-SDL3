"""The C++ coding-standard rules (user rules of 2026-09-28): one module per RULES.md section, each
registering its rule function(s) in hooklib.cpp_source.RULES with @rule and carrying its own MSG and
CASES. This aggregate imports them in RULES.md order - the order hits are logged, a deny is worded
and replay prints - merges their messages, and gives the entry point the uniform rule-module
interface (evaluate_tool, log_rows, decide) over one shared Source, so a file is read, lexed and
diffed once per call however many rules there are."""
import json
import os
import random
import tempfile
import time

from hooklib import cpp_source, output
from hooklib.cpp_source import (DIFF_EXACT_MAX, RULES, Source, changed_lines, diff_cost, evaluate, evaluate_event,
                                repo_rel)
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


DIFF_SECONDS = 1.0  # what the line diff may take on a pathological input; the hook timeout is 10 s
REORDER_SEED = 20260929  # fixed, so the random shapes are the same every run
ALPHABET_SIZE = 8  # a tiny alphabet: every line repeats hundreds of times
BREADCRUMB_CALLS = 20  # calls of a rule that raises every time; the log must keep only BREADCRUMB_REPEAT_MAX rows


def code_like(count):
    """`count` lines of C++-like text: mostly unique statements, some repeated braces and blank lines."""
    return ["" if i % 10 == 9 else "\t}" if i % 10 in (3, 6) else "\tint value_%d = %d;" % (i, i) for i in range(count)]


def pair_swapped(lines):
    """The lines with every adjacent pair swapped: a pure reorder, no line added or removed."""
    out = list(lines)
    for i in range(0, len(out) - 1, 2):
        out[i], out[i + 1] = out[i + 1], out[i]
    return out


def interleaved(old_count, pairs):
    """(old lines, new lines, truly changed new indices): old is `old_count` unique lines; new is a header,
    `pairs` x (an old line, a fresh line), then a last line old lacks. difflib walks the whole old side on
    every search here, so a cost that counts only the equal pairs is far too low."""
    before = ["	int value_%d = %d;" % (i, i) for i in range(old_count)]
    after = ["header"]
    for i in range(pairs):
        after += [before[2 * i], "fresh_%d" % i]
    after.append("last")
    return before, after, {0, len(after) - 1} | {2 + 2 * i for i in range(pairs)}


def long_gap(old_count, triples):
    """(old lines, new lines, truly changed new indices): two unique anchor lines with `old_count` unique
    old lines between them on one side, and on the other `triples` x (an old line twice, a fresh line), so
    no line in the gap is an anchor and the gap itself has to be diffed or over-reported."""
    middle = ["	int value_%d = %d;" % (i, i) for i in range(old_count)]
    before = ["anchor_a"] + middle + ["anchor_z"]
    after = ["header", "anchor_a"]
    for i in range(triples):
        after += [middle[20 * i], middle[20 * i], "fresh_%d" % i]
    after += ["anchor_z", "trailer"]
    return before, after, {0, len(after) - 1} | {4 + 3 * i for i in range(triples)}


def timed_changed(before, after):
    began = time.perf_counter()
    got = changed_lines("\n".join(before), "\n".join(after))
    return got, time.perf_counter() - began


def diff_bound_self_test():
    """(case count, [failure, ...]) for cpp_source.changed_lines: exact on normal edits, bounded (and an
    over-report, never a miss) on the shapes that took 63 s and more against a 10 s hook timeout, and
    computed once for the same two texts."""
    failures = []
    count = 0
    # a normal edit: exactly the lines it replaces or inserts (the deleted line has no new index)
    old = ["l%d" % i for i in range(10)]
    new = ["l0", "X1", "l2", "l3", "l5", "Y6a", "Y6b", "l7", "l8", "l9", "Z10"]
    count += 1
    if changed_lines("\n".join(old), "\n".join(new)) != {1, 5, 6, 10}:
        failures.append("changed_lines is not exact on a small edit")
    # two far-apart edits in a large repetitive file: exactly those two lines, computed, not over-reported
    # (the whole span is over the bound, so this is the anchored path)
    base = code_like(3200)
    edited = list(base)
    edited[100] += " // a"
    edited[3100] += " // b"
    got, took = timed_changed(base, edited)
    count += 1
    if got != {100, 3100} or diff_cost(base[100:3101], edited[100:3101]) <= DIFF_EXACT_MAX:
        failures.append("changed_lines over-reported two far-apart edits: %d lines" % len(got))
    if took > DIFF_SECONDS:
        failures.append("two far-apart edits took %.1f s (budget %.1f s)" % (took, DIFF_SECONDS))
    # shapes past the bound, each a truly changed set that must be reported and each under DIFF_SECONDS:
    # the every-7th-line rewrite of a 12k-line file (63 s unbounded), a repetitive 500-line rewrite
    # (2.8 s), adjacent pairs swapped in 8,000 and in 11,736 unique lines (a pure reorder, 4.5 s and
    # 11.6 s), two independent 12,000-line random sequences over an alphabet of 8 (9.2 s), a long old side
    # against a short new one (11.7k and 30k old lines against 4.4k: 4.6 s and 12.9 s) and a 40k/3k gap
    # between two anchors (8.9 s)
    big = code_like(12000)
    rewritten = [line + " // x" if i % 7 == 0 else line for i, line in enumerate(big)]
    rng = random.Random(REORDER_SEED)
    soup = ["s%d;" % rng.randrange(ALPHABET_SIZE) for _ in range(12000)]
    soup_edit = ["s%d;" % rng.randrange(ALPHABET_SIZE) for _ in range(12000)]
    unique_8k = ["\tint value_%d = %d;" % (i, i) for i in range(8000)]
    unique_12k = ["\tint value_%d = %d;" % (i, i) for i in range(11736)]
    shapes = (("every 7th line", big, rewritten, {i for i in range(len(big)) if i % 7 == 0}),
              ("500 repetitive lines", ["x;"] * 500, ["x;" if i % 2 else "y;" for i in range(500)],
               set(range(0, 500, 2))),
              ("8k pair swap", unique_8k, pair_swapped(unique_8k), None),
              ("11,736 pair swap", unique_12k, pair_swapped(unique_12k), None),
              ("alphabet-8 12k independent", soup, soup_edit, {i for i in range(len(soup)) if soup[i] != soup_edit[i]}),
              ("11.7k old, 4.4k interleaved", *interleaved(11700, 2200)),
              ("30k old, 4.4k interleaved", *interleaved(30000, 2200)),
              ("40k/3k gap between anchors", *long_gap(40000, 1000)))
    for label, before, after, truly in shapes:
        got, took = timed_changed(before, after)
        count += 1
        if took > DIFF_SECONDS:
            failures.append("changed_lines took %.1f s on %s (budget %.1f s)" % (took, label, DIFF_SECONDS))
        if truly is not None and not truly <= got:
            failures.append("changed_lines missed %d changed lines on %s" % (len(truly - got), label))
        if truly is None and any(i not in got and i + 1 not in got for i in range(0, len(after) - 1, 2)):
            failures.append("changed_lines missed a swapped pair on %s" % label)
        if diff_cost(before, after) <= DIFF_EXACT_MAX:
            failures.append("%s is under DIFF_EXACT_MAX: the bound is not exercised" % label)
    # the same two texts are diffed once: a second call answers from the memo, and hands out a copy
    texts = ("\n".join(old), "\n".join(new))
    first = changed_lines(*texts)
    real = cpp_source.diff_lines
    cpp_source.diff_lines = None
    try:
        second = changed_lines(*texts)
        second.add(999)
        third = changed_lines(*texts)
    except TypeError:
        second = third = None
    finally:
        cpp_source.diff_lines = real
    count += 1
    if second is None or first != {1, 5, 6, 10} or third != first:
        failures.append("changed_lines did not answer a repeat call from the memo")
    return count, failures


def raising_rule(_src):
    raise ValueError("secret detail")


def evaluate_breadcrumb_self_test():
    """(case count, [failure, ...]): a C rule that raises leaves a breadcrumb, the rules after it still
    run, and a rule that raises on every call cannot grow the log past BREADCRUMB_REPEAT_MAX rows."""
    failures = []
    real_path = output.HITS_PATH
    src = Source("short a = 0;\n", C, None, True, "Write")
    with tempfile.TemporaryDirectory(prefix="cpp_breadcrumb_selftest_") as tmp:
        output.HITS_PATH = os.path.join(tmp, "hooks", "hits.jsonl")
        RULES.insert(0, ("Zboom", raising_rule, None))
        try:
            for _ in range(BREADCRUMB_CALLS):
                hits = evaluate(src)
            try:
                with open(output.HITS_PATH, encoding="ascii") as fh:
                    rows = [json.loads(line) for line in fh.read().splitlines()]
            except OSError:
                rows = []
        finally:
            RULES.remove(("Zboom", raising_rule, None))
            output.HITS_PATH = real_path
    crumbs = [r for r in rows if r.get("rule") == "hook-error"]
    if not any(rid == "C18s" for rid, _found in hits):
        failures.append("a raising C rule stopped the rules after it")
    if not crumbs or not crumbs[0]["sample"][0].startswith("cpp_source.rule_Zboom evaluate ValueError"):
        failures.append("no breadcrumb for a raising C rule: %r" % (crumbs[:1],))
    if any("secret detail" in json.dumps(r) for r in rows):
        failures.append("a C-rule breadcrumb carried the exception message")
    if len(crumbs) != output.BREADCRUMB_REPEAT_MAX:
        failures.append("%d identical breadcrumbs over %d calls (want %d)"
                        % (len(crumbs), BREADCRUMB_CALLS, output.BREADCRUMB_REPEAT_MAX))
    return 4, failures


def run_self_test():
    """(case count, [failure, ...]): every rule module's own CASES and checks, then the ones that
    span them - which paths are policed, the line diff's bound, and the deny path."""
    n_cases, failures = diff_bound_self_test()
    count, found = evaluate_breadcrumb_self_test()
    n_cases += count
    failures.extend(found)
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
    # the hb_schema library is policed like the rest of src/ (the SQL agent's area, added 2026-09-29)
    for p, want in (("C:/r/Helbreath/src/schema/ensure.cpp", "src/schema/ensure.cpp"),
                    ("src/schema/models/models.h", "src/schema/models/models.h"),
                    ("C:/r/Helbreath/src/schema/hb_schema.vcxproj", None),
                    ("C:/r/Helbreath/src/props/common.props", None)):
        if repo_rel(p) != want:
            failures.append("repo_rel(%s) should be %s" % (p, want))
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
