"""Run the hb_hooks rules over recorded session transcripts and count hits per rule -
the measurement before any rule is enforced.

    python .claude/hooks/replay.py                        # this project's transcripts
    python .claude/hooks/replay.py --pre-move             # also the pre-move repos4 path
    python .claude/hooks/replay.py --show C17 --limit 20  # print hits for one rule
    python .claude/hooks/replay.py --show C17 --sample 20 # a random sample instead
    python .claude/hooks/replay.py --since 2026-09-28

Offline, so it differs from the live hook: files are not read, so an Edit is judged on
its new_string alone (diffed against old_string) and a Write as a new file. The rules
that need the whole file (C5p, C18w) therefore see Writes only, and C7c sees file scope
only where the snippet shows it. Subagent transcripts are included; each tool call is
counted once by its tool_use id. Reads transcripts only; writes nothing. Output is ASCII.
"""
import argparse
import collections
import json
import os
import random
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import hb_hooks  # noqa: E402

PROJECTS = os.path.join(os.path.expanduser("~"), ".claude", "projects")
DEFAULT_ROOT = os.path.join(PROJECTS, "C--Users-ShadowEvil-source-Helbreath-SDL-Helbreath")
PRE_MOVE_ROOT = os.path.join(PROJECTS, "C--Users-ShadowEvil-source-repos4-Helbreath")


def ascii(s):
    return str(s).encode("ascii", "backslashreplace").decode("ascii")


def tool_calls(roots, since):
    """Yield (timestamp, session, tool_use block) for every Write/Edit/MultiEdit, once each."""
    seen = set()
    for root in roots:
        for dirpath, _dirs, files in os.walk(root):
            for name in sorted(files):
                if not name.endswith(".jsonl"):
                    continue
                with open(os.path.join(dirpath, name), encoding="utf-8", errors="replace") as fh:
                    for line in fh:
                        if '"tool_use"' not in line:
                            continue
                        try:
                            rec = json.loads(line)
                        except ValueError:
                            continue
                        ts = rec.get("timestamp") or ""
                        if since and ts[:10] < since:
                            continue
                        for block in (rec.get("message") or {}).get("content") or []:
                            if not isinstance(block, dict) or block.get("type") != "tool_use":
                                continue
                            if block.get("name") not in ("Write", "Edit", "MultiEdit"):
                                continue
                            bid = block.get("id")
                            if bid in seen:
                                continue
                            seen.add(bid)
                            yield ts, rec.get("sessionId") or name, block


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", action="append", help="transcript directory (repeatable)")
    ap.add_argument("--pre-move", action="store_true", help="also replay the pre-move repos4 transcripts")
    ap.add_argument("--since", help="YYYY-MM-DD")
    ap.add_argument("--show", help="print hits for this rule id")
    ap.add_argument("--limit", type=int, default=20)
    ap.add_argument("--sample", type=int, help="print a random sample of this many hits")
    ap.add_argument("--seed", type=int, default=7)
    args = ap.parse_args()

    roots = args.root or [DEFAULT_ROOT]
    if args.pre_move:
        roots.append(PRE_MOVE_ROOT)
    calls = 0
    judged = 0
    by_rule = collections.defaultdict(lambda: {"calls": 0, "lines": 0, "files": set()})
    shown = []
    for ts, session, block in tool_calls(roots, args.since):
        calls += 1
        event = {"tool_name": block.get("name"), "tool_input": block.get("input") or {}}
        src, hits = hb_hooks.evaluate_event(event, offline=True)
        if src is None:
            continue
        judged += 1
        for rid, found in hits:
            agg = by_rule[rid]
            agg["calls"] += 1
            agg["lines"] += len(found)
            agg["files"].add(src.rel)
            if args.show == rid:
                for ln, text in found:
                    shown.append((ts, src.rel, event["tool_name"], ln + 1, text))

    print("roots: %s" % ", ".join(ascii(os.path.basename(r)) for r in roots))
    print("write/edit calls: %d, C++ under src/ judged: %d" % (calls, judged))
    print("%-5s %6s %6s %6s  %s" % ("rule", "calls", "lines", "files", "message"))
    for rid, _fn, _needs in hb_hooks.RULES:
        agg = by_rule.get(rid, {"calls": 0, "lines": 0, "files": set()})
        print("%-5s %6d %6d %6d  %s" % (rid, agg["calls"], agg["lines"], len(agg["files"]),
                                         ascii(hb_hooks.MSG[rid][:70])))
    if args.show:
        rows = shown
        if args.sample:
            random.Random(args.seed).shuffle(rows)
            rows = rows[:args.sample]
        else:
            rows = rows[:args.limit]
        print("\n%s: %d hit line(s), showing %d" % (args.show, len(shown), len(rows)))
        for ts, rel, tool, ln, text in rows:
            print("  %s %-5s %s:%d  %s" % (ts[:10], tool, ascii(rel), ln, ascii(text)))


if __name__ == "__main__":
    main()
