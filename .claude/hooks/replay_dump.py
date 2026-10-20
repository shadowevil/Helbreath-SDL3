"""Replay rule D1 (a long file printed whole by cat / sed -n / Get-Content) over recorded transcripts.

    python replay_dump.py collect [--out candidates.jsonl]   # parse every transcript once
    python replay_dump.py report  [--in candidates.jsonl] [--cat 300] [--sed 200]

collect keeps every Bash/PowerShell call the rule's parser takes for an uncut dump, whatever the file length, with
the tool result that came back (its characters and lines: the file's length AT THE TIME, which the live hook would
have measured the same way) and what the agent did next with the same file. report applies thresholds to that.
Reads transcripts only. Output is ASCII.
"""
import argparse
import glob
import json
import os
import re
import sys
from collections import Counter, defaultdict

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from rules.read import d1_whole_file_dump as d1  # noqa: E402

ROOT = os.path.join(os.path.expanduser("~"), ".claude", "projects", "C--Users-ShadowEvil-source-Helbreath-SDL-Helbreath")
HUGE = 10 ** 9
# the live location is <repo>/.claude/hooks; scratch belongs under the repo's working/, never the cwd
REPO = os.environ.get("CLAUDE_PROJECT_DIR") or os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
DEFAULT_DATA = os.path.join(REPO, "working", ".claude-working", "hooks", "d1_candidates.jsonl")
TOOL_USE = re.compile(r'"name":\s*"(Bash|PowerShell|Read|Grep|Glob|Edit|Write|Agent|Task|mcp__[^"]*)"')
RESULT_ID = re.compile(r'"tool_use_id":\s*"([^"]+)"')
FOLLOW_WINDOW = 15  # tool calls after a dump searched for the same file
NARROW_CMD = re.compile(r"\b(grep|rg|head|tail|sed\s+-n|select-string|findstr|sls)\b", re.I)


def result_text(content):
    if isinstance(content, str):
        return content
    if isinstance(content, list):
        return "".join(b.get("text", "") for b in content if isinstance(b, dict))
    return ""


def meta_for(path):
    m = path[:-6] + ".meta.json"
    try:
        with open(m, encoding="utf-8") as fh:
            j = json.load(fh)
        return "%s/%s" % (j.get("agentType", "?"), j.get("model", "?")), j.get("description", "")
    except (OSError, ValueError):
        return "unknown", ""


def files_of(detail):
    """The path words inside a hit detail string ('cat a b (N lines)')."""
    body = detail.split(" (")[0]
    return body.split()[1:] if not body.startswith("sed") else body.split()[3:]


def collect(out_path):
    paths = sorted(glob.glob(os.path.join(ROOT, "*.jsonl"))) + sorted(glob.glob(os.path.join(ROOT, "*", "subagents", "*.jsonl")))
    seen_ids = set()
    n_calls = 0
    n_cand = 0
    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    with open(out_path, "w", encoding="ascii") as out:
        for path in paths:
            is_sub = os.sep + "subagents" + os.sep in path
            kind, desc = meta_for(path) if is_sub else ("main", "")
            calls = []  # (id, name, input_text_lower, narrow flag) in order
            pending = {}  # id -> candidate record
            try:
                fh = open(path, encoding="utf-8", errors="replace")
            except OSError:
                continue
            with fh:
                for line in fh:
                    if '"tool_use"' in line and TOOL_USE.search(line):
                        try:
                            rec = json.loads(line)
                        except ValueError:
                            continue
                        content = (rec.get("message") or {}).get("content")
                        if not isinstance(content, list):
                            continue
                        for b in content:
                            if not (isinstance(b, dict) and b.get("type") == "tool_use"):
                                continue
                            tid = b.get("id")
                            if tid in seen_ids:
                                continue
                            seen_ids.add(tid)
                            name = b.get("name")
                            inp = b.get("input") or {}
                            text = json.dumps(inp).lower()
                            narrow = False
                            if name == "Read":
                                narrow = "offset" in inp or "limit" in inp
                            elif name in ("Bash", "PowerShell"):
                                narrow = bool(NARROW_CMD.search(inp.get("command") or ""))
                            elif name == "Grep":
                                narrow = True
                            calls.append((tid, name, text, narrow))
                            if name in ("Bash", "PowerShell"):
                                n_calls += 1
                                cmd = inp.get("command") or ""
                                if not cmd:
                                    continue
                                if not re.search(r"\b(?:cat|sed|type|gc|get-content)\b", cmd, re.I):
                                    continue
                                cwd = rec.get("cwd") or ""
                                struct = d1.dump_measures(cmd, cwd, name == "PowerShell", counter=lambda p: HUGE)
                                if struct:
                                    disk = d1.dump_measures(cmd, cwd, name == "PowerShell")  # the live hook's own measure
                                    hits = [m[2] for m in struct]
                                    pending[tid] = {"id": tid, "idx": len(calls) - 1, "tool": name, "cmd": cmd[:400], "hits": hits,
                                                    "disk": [[m[0], m[1]] for m in disk], "struct": [[m[0], m[1]] for m in struct],
                                                    "kind": kind, "desc": desc[:80], "file": os.path.basename(path),
                                                    "ts": rec.get("timestamp", "")[:19], "cwd": cwd}
                    elif pending and '"tool_result"' in line:
                        m = RESULT_ID.search(line)
                        if not m or m.group(1) not in pending:
                            continue
                        try:
                            rec = json.loads(line)
                        except ValueError:
                            continue
                        for b in (rec.get("message") or {}).get("content") or []:
                            if isinstance(b, dict) and b.get("type") == "tool_result" and b.get("tool_use_id") in pending:
                                c = pending.pop(b["tool_use_id"])
                                text = result_text(b.get("content"))
                                c["chars"] = len(text)
                                c["lines"] = text.count("\n") + (1 if text and not text.endswith("\n") else 0)
                                c["err"] = bool(b.get("is_error"))
                                c["trunc"] = bool(re.search(r"truncated|too large|saved to", text[:300] + text[-300:], re.I))
                                c["head"] = text[:120]
                                c["_text"] = text
                                c["_done"] = True
                                pending[b["tool_use_id"] + "#done"] = c
            done = [c for k, c in pending.items() if k.endswith("#done")]
            total = len(calls)
            for c in done:
                words = []
                for h in c["hits"]:
                    words += files_of(h)
                bases = {os.path.basename(w.replace("\\", "/")).lower() for w in words if w}
                bases = {b for b in bases if len(b) > 2}
                narrow = full = edit = 0
                for _tid, name, text, nar in calls[c["idx"] + 1:c["idx"] + 1 + FOLLOW_WINDOW]:
                    if any(b in text for b in bases):
                        if name in ("Edit", "Write"):
                            edit += 1
                        elif name not in ("Read", "Grep", "Bash", "PowerShell"):
                            continue
                        elif nar:
                            narrow += 1
                        else:
                            full += 1
                c["follow_narrow"] = narrow
                c["follow_full"] = full
                c["follow_edit"] = edit
                c["nsegs"] = len(d1.segments(c["cmd"], c["tool"] == "PowerShell"))
                c["after"] = total - c["idx"] - 1
                c.pop("_text", None)
                c.pop("_done", None)
                n_cand += 1
                out.write(json.dumps(c, ensure_ascii=True) + "\n")
    print("transcripts: %d, shell calls: %d, structural dump candidates with a result: %d" % (len(paths), n_calls, n_cand))


def cat_lines_of(c):
    """(kind, measured lines) of a candidate: a cat's file length is its result length; a sed's printed lines too."""
    first = c["hits"][0]
    return ("sed" if first.startswith("sed") else "cat"), c["lines"]


def report(in_path, cat_t, sed_t, show):
    rows = [json.loads(l) for l in open(in_path, encoding="ascii")]
    hit = []
    for c in rows:
        if c["err"]:
            continue
        kind, n = cat_lines_of(c)
        if (kind == "cat" and n > cat_t) or (kind == "sed" and n > sed_t):
            hit.append(c)
    chars = sum(c["chars"] for c in hit)
    by = Counter()
    byc = Counter()
    for c in hit:
        by[c["kind"]] += 1
        byc[c["kind"]] += c["chars"]
    print("thresholds cat>%d sed>%d: %d hit calls, %d result chars (%d tokens at 4 chars)" % (cat_t, sed_t, len(hit), chars, chars // 4))
    for k, v in by.most_common():
        print("  %-28s %4d hits %9d chars" % (k, v, byc[k]))
    follow = [c for c in hit if c["follow_narrow"] or c["follow_full"]]
    print("  hits followed within %d calls by another touch of the same file: %d (narrow %d, full re-read %d)"
          % (FOLLOW_WINDOW, len(follow), sum(1 for c in hit if c["follow_narrow"]), sum(1 for c in hit if c["follow_full"])))
    if show:
        for c in hit[:show]:
            print("   %s %-20s %6d ch %5d ln fn=%d ff=%d  %s" % (c["ts"][:10], c["kind"][:20], c["chars"], c["lines"],
                                                                 c["follow_narrow"], c["follow_full"], c["cmd"][:100].replace("\n", " ")))
    return hit


def sweep(in_path):
    rows = [json.loads(l) for l in open(in_path, encoding="ascii") if l.strip()]
    rows = [c for c in rows if not c["err"]]
    print("%-10s %6s %10s %10s %10s %8s" % ("cat/sed", "hits", "chars", "followed", "mean_aft", "carry_Mtok"))
    for ct, st in ((150, 100), (200, 150), (300, 200), (400, 300), (500, 400), (800, 600), (1000, 800)):
        hit = []
        for c in rows:
            kind, n = cat_lines_of(c)
            if (kind == "cat" and n > ct) or (kind == "sed" and n > st):
                hit.append(c)
        fol = sum(1 for c in hit if c["follow_narrow"] or c["follow_full"])
        aft = sum(c["after"] for c in hit) / max(1, len(hit))
        carry = sum(c["chars"] / 4.0 * c["after"] for c in hit) / 1e6
        print("%3d/%-6d %6d %10d %10d %10.1f %8.1f" % (ct, st, len(hit), sum(c["chars"] for c in hit), fol, aft, carry))


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("cmd", choices=("collect", "report", "sweep"))
    ap.add_argument("--out", default=DEFAULT_DATA)
    ap.add_argument("--in", dest="inp", default=DEFAULT_DATA)
    ap.add_argument("--cat", type=int, default=300)
    ap.add_argument("--sed", type=int, default=200)
    ap.add_argument("--show", type=int, default=0)
    a = ap.parse_args()
    if a.cmd == "collect":
        collect(a.out)
    elif a.cmd == "report":
        report(a.inp, a.cat, a.sed, a.show)
    else:
        sweep(a.inp)
