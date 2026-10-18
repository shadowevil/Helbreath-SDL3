"""Run the hook rules (rules/<action>/) over recorded session transcripts and count hits per rule -
the measurement before any rule is enforced.

    python .claude/hooks/replay.py                        # this project's transcripts
    python .claude/hooks/replay.py --pre-move             # also the pre-move repos4 path
    python .claude/hooks/replay.py --show C17 --limit 20  # print hits for one rule
    python .claude/hooks/replay.py --show C17 --sample 20 # a random sample instead
    python .claude/hooks/replay.py --since 2026-09-28
    python .claude/hooks/replay.py --show W1 --sample 20  # dev-server-control hits
    python .claude/hooks/replay.py --show W2 --sample 20  # non-static-resolvable delete hits
    python .claude/hooks/replay.py --show W3 --sample 40  # writes outside the project root
    python .claude/hooks/replay.py --show G1 --sample 40  # a git command that would stage a path under working/
    python .claude/hooks/replay.py --pre-move --show W5   # a sub-agent calling the Agent tool
    python .claude/hooks/replay.py --pre-move --show S1q --sample 40   # SQL text / native client in the DB layer
    python .claude/hooks/replay.py --pre-move --show A1b --sample 40   # soft art resize (A1c client, A1d no filter)
    python .claude/hooks/replay.py --show P1d --sample 40              # a src/client popup with no kit button (P1k: prompt lang key)
    python .claude/hooks/replay.py --show P2h --sample 40              # a src/client popup placed against the view height (P2m: hand-rolled centring)
    python .claude/hooks/replay.py --show PT1 --sample 40               # a localization literal saying a feature is missing or unbuilt
    python .claude/hooks/replay.py --show WK1e --sample 40             # a shared game enumerator with a value (WK1l: migration legend, WK1c: coded column)

Offline, so it differs from the live hook: files are not read, so an Edit is judged on
its new_string alone (diffed against old_string) and a Write as a new file. The rules
that need the whole file (C5p, C18w) therefore see Writes only, and C7c sees file scope
only where the snippet shows it. Subagent transcripts are included; each tool call is
counted once by its tool_use id. Reads transcripts only; writes nothing. Output is ASCII.

W1 (Bash/PowerShell, "the dev servers are the PM's") is judged the same way the live hook
judges it: a transcript record's own `agentId` field stands in for the live event's
`agent_id` (present only inside a subagent transcript, absent on the main session's own
top-level transcript - the same signal the live PreToolUse hook input carries), and the
record's `cwd` is passed to the real is_worktree_cwd() (a live `git rev-parse` against that
historical cwd), so a call actually made from inside a worktree replays as allowed.

W2 ("delete by fully qualified path only") is judged the same way live: w2_literal_delete_paths.find_delete_hits
parses the recorded command text only, with no gating by agent or worktree - the rule applies to
everyone. A call counts once even if it has several bad targets. `powershell` (whether the tool
was PowerShell, not Bash) is passed through so a PowerShell comma-array delete target is split the
same way the live hook splits it; passing it wrong would either miss a real violation (Bash target
misread as an array) or invent one (PowerShell array misread as one literal path).

G1 ("nothing under working/ is ever tracked") is judged on the command text alone: a git command's paths are read
against the recorded `cwd`, and the project root is `--project-root` (default CLAUDE_PROJECT_DIR, else this tree's
own root) for a call made from inside it, a `repos4/Helbreath` prefix of the cwd for the pre-move history, else the cwd.
`--show G1` prints each hit with the command.

W5 ("agents do not spawn agents") is judged on every Agent/Task call: the transcript record's own
`agentId` (present only in a subagent's transcript) stands in for the live event's `agent_id`.
`--show W5` prints each hit with the spawned type, the description and the file it came from.

S1q/S1n ("lean on Schemata, never fill a gap ourselves") are judged offline like the C++ rules: an Edit on
its new_string against its old_string (a literal is NEW when new_string holds more copies of it than
old_string), a Write as a new file - so every SQL literal of a re-written existing file counts as new,
and the Write figures overstate what the live hook (which diffs against the file on disk) reports.
The summary splits Edit/MultiEdit from Write for that reason.

A1c/A1b/A1d ("art scaling is nearest neighbour or a sharp resample") are judged like the C++ rules offline: an Edit
on its new_string against its old_string, a Write as a new file (every call of a re-written script counts as new,
so the Write figures overstate the live hook), and an Edit snippet has no import to gate on, so A1d (no filter named)
sees Writes and shell scripts only. Bash/PowerShell calls are judged by a1_sharp_scaling.evaluate_shell (inline
`python -c` / heredoc scripts). The summary splits Edit/MultiEdit, Write and shell.

P1d/P1k ("every popup has a button") are judged offline like the C++ rules: whole-file Writes of a src/client .cpp only (an
Edit snippet is not the whole file, so P1d is quiet on it; P1k sees the edit's new lines). The one thing replay does read from
disk is P1d's E4 sibling header, from TODAY's tree, so a historical Write is judged against today's header. The summary splits
Edit and Write.

P2h/P2m ("every popup sits dead centre of the window") are judged offline like P1: whole-file Writes of a src/client .cpp
only for P2h/P2m/P2p (an Edit snippet is quiet there); P2o is line-local and judges Edit snippets and headers too. The sibling
header P1's classifier and P2p read is today's, as for P1. Edit and Write split.

W3 ("every write stays inside the project root") uses the recorded `cwd` as the root, exactly as
the live hook falls back to the hook input's `cwd` when CLAUDE_PROJECT_DIR is unset (never hard-
coded to Helbreath). Checked for Write/Edit/MultiEdit/NotebookEdit (w3_outside_root.evaluate_tool)
and for Bash/PowerShell (w3_outside_root.evaluate_shell, which also separately counts
W3-unresolved: a target this parser cannot statically resolve, always log-only).
"""
import argparse
import collections
import json
import os
import random
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hooklib import cpp_source  # noqa: E402
from rules.delete import w2_literal_delete_paths  # noqa: E402
from rules.dispatch import w5_agent_spawns_agent  # noqa: E402
from rules.execute import g1_working_untracked  # noqa: E402
from rules.execute import w1_dev_servers  # noqa: E402
from rules.write import a1_sharp_scaling  # noqa: E402
from rules.write import f1_vs_filters  # noqa: E402
from rules.write import p1_popup_buttons  # noqa: E402
from rules.write import p2_popup_centre  # noqa: E402
from rules.write import cpp  # noqa: E402 - importing it registers the C++ rules in cpp_source.RULES
from rules.write import s1_schemata_gap  # noqa: E402
from rules.write import w3_outside_root  # noqa: E402
from rules.write import wk1_database_values  # noqa: E402
from rules.write import pt1_player_text  # noqa: E402
from rules.write import lk1_lang_keys  # noqa: E402
from hooklib import lang_keys  # noqa: E402

MSG = {**cpp.MSG, **w1_dev_servers.MSG, **g1_working_untracked.MSG, **w2_literal_delete_paths.MSG, **w3_outside_root.MSG,
       **w5_agent_spawns_agent.MSG, **s1_schemata_gap.MSG, **a1_sharp_scaling.MSG,
       **p1_popup_buttons.MSG, **p2_popup_centre.MSG, **f1_vs_filters.MSG,
       **wk1_database_values.MSG, **pt1_player_text.MSG, **lk1_lang_keys.MSG}

PROJECTS = os.path.join(os.path.expanduser("~"), ".claude", "projects")
DEFAULT_ROOT = os.path.join(PROJECTS, "C--Users-ShadowEvil-source-Helbreath-SDL-Helbreath")
PRE_MOVE_ROOT = os.path.join(PROJECTS, "C--Users-ShadowEvil-source-repos4-Helbreath")
PRE_MOVE_REPO = re.compile(r"^(.*?repos4[\\/]Helbreath)", re.I)


def g1_project_root(cwd, current_root):
    """The project root a recorded call's cwd belongs to: this project's, the pre-move repo's, else the cwd itself."""
    if not cwd:
        return current_root
    norm = os.path.normcase(os.path.normpath(cwd))
    if norm == os.path.normcase(current_root) or norm.startswith(os.path.normcase(current_root) + os.sep):
        return current_root
    m = PRE_MOVE_REPO.match(cwd)
    return m.group(1) if m else cwd


def ascii(s):
    return str(s).encode("ascii", "backslashreplace").decode("ascii")


TOOL_NAMES = ("Write", "Edit", "MultiEdit", "NotebookEdit", "Bash", "PowerShell", "Agent", "Task")


def tool_calls(roots, since):
    """Yield (timestamp, session, tool_use block, agent_id, cwd) for every Write/Edit/MultiEdit/
    Bash/PowerShell call, once each. agent_id is the transcript record's own `agentId` field -
    present only in a subagent's transcript, the offline stand-in for the live PreToolUse event's
    `agent_id` (also absent on the main session)."""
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
                            if block.get("name") not in TOOL_NAMES:
                                continue
                            bid = block.get("id")
                            if bid in seen:
                                continue
                            seen.add(bid)
                            yield ts, rec.get("sessionId") or name, block, rec.get("agentId"), rec.get("cwd")


def output_repo():
    from hooklib import output
    return output.REPO


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", action="append", help="transcript directory (repeatable)")
    ap.add_argument("--pre-move", action="store_true", help="also replay the pre-move repos4 transcripts")
    ap.add_argument("--since", help="YYYY-MM-DD")
    ap.add_argument("--project-root", default=os.environ.get("CLAUDE_PROJECT_DIR") or output_repo(),
                    help="this project's root, for G1 (default CLAUDE_PROJECT_DIR)")
    ap.add_argument("--filters-snapshot", help="a directory of <project>.vcxproj.filters files F1 reads for a shell command (default: the project root on disk)")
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
    shell_calls = 0
    w1_calls = 0
    w1_shown = []
    w2_calls = 0
    w2_hits = 0
    w2_shown = []
    g1_calls = 0
    g1_shown = []
    w3_tool_calls = 0
    w3_shell_calls = 0
    w3_shell_hits = 0
    w3_unresolved_calls = 0
    w3_shown = []
    timings = []
    agent_calls = 0
    w5_shown = []
    s1_by = collections.defaultdict(lambda: {"calls": 0, "lines": 0, "files": set(), "Write": 0, "Edit": 0})
    s1_judged = {"Write": 0, "Edit": 0}
    s1_shown = []
    a1_by = collections.defaultdict(lambda: {"calls": 0, "lines": 0, "files": set(), "Write": 0, "Edit": 0, "shell": 0})
    a1_shown = []
    p1_by = collections.defaultdict(lambda: {"calls": 0, "lines": 0, "files": set(), "Write": 0, "Edit": 0})
    p1_shown = []
    p2_by = collections.defaultdict(lambda: {"calls": 0, "lines": 0, "files": set(), "Write": 0, "Edit": 0})
    p2_shown = []
    f1_by = collections.defaultdict(lambda: {"calls": 0, "lines": 0, "files": set(), "Write": 0, "Edit": 0, "shell": 0})
    f1_shown = []
    wk_by = collections.defaultdict(lambda: {"calls": 0, "lines": 0, "files": set(), "Write": 0, "Edit": 0})
    wk_shown = []
    pt_by = collections.defaultdict(lambda: {"calls": 0, "lines": 0, "files": set(), "Write": 0, "Edit": 0})
    pt_shown = []
    lk_keys = lang_keys.get()  # today's lang.json ids (None: LK1 not measured)
    lk_prefixes = lang_keys.prefixes(lk_keys) if lk_keys else frozenset()
    lk_by = collections.defaultdict(lambda: {"calls": 0, "lines": 0, "files": set(), "Write": 0, "Edit": 0, "later": 0, "missing": 0})
    lk_shown = []
    for ts, session, block, agent_id, cwd in tool_calls(roots, args.since):
        calls += 1
        name = block.get("name")
        cmd = (block.get("input") or {}).get("command") or ""
        if name in w5_agent_spawns_agent.AGENT_TOOLS:
            agent_calls += 1
            w5 = w5_agent_spawns_agent.evaluate_agent_spawn_event(
                {"tool_name": name, "agent_id": agent_id, "tool_input": block.get("input") or {}})
            if w5 is not None:
                w5_shown.append((ts, session, agent_id, name) + w5[0::2])
            continue
        if name in ("Write", "Edit", "MultiEdit", "NotebookEdit"):
            if name != "NotebookEdit":
                event = {"tool_name": name, "tool_input": block.get("input") or {}}
                src, hits = cpp_source.evaluate_event(event, offline=True)
                if src is not None:
                    judged += 1
                    for rid, found in hits:
                        agg = by_rule[rid]
                        agg["calls"] += 1
                        agg["lines"] += len(found)
                        agg["files"].add(src.rel)
                        if args.show == rid:
                            for ln, text in found:
                                shown.append((ts, src.rel, name, ln + 1, text))
            if name != "NotebookEdit":
                s1_event = {"tool_name": name, "tool_input": block.get("input") or {}}
                s1_path = s1_schemata_gap.db_layer_rel((block.get("input") or {}).get("file_path"))
                if s1_path is not None:
                    s1_judged["Write" if name == "Write" else "Edit"] += 1
                for rel, rid, found, _whole in s1_schemata_gap.evaluate_tool(s1_event, offline=True):
                    agg = s1_by[rid]
                    agg["calls"] += 1
                    agg["lines"] += len(found)
                    agg["files"].add(rel)
                    agg["Write" if name == "Write" else "Edit"] += 1
                    if args.show == rid:
                        for ln, text in found:
                            s1_shown.append((ts, rel, name, ln + 1, text))
            if name != "NotebookEdit":
                a1_event = {"tool_name": name, "tool_input": block.get("input") or {}}
                for rel, rid, found, _whole in a1_sharp_scaling.evaluate_tool(a1_event, offline=True):
                    agg = a1_by[rid]
                    agg["calls"] += 1
                    agg["lines"] += len(found)
                    agg["files"].add(rel)
                    agg["Write" if name == "Write" else "Edit"] += 1
                    if args.show == rid:
                        for ln, text in found:
                            a1_shown.append((ts, rel, name, ln + 1, text))
            if name != "NotebookEdit":
                p1_event = {"tool_name": name, "tool_input": block.get("input") or {}}
                for rel, rid, found, _whole in p1_popup_buttons.evaluate_tool(p1_event, offline=True):
                    agg = p1_by[rid]
                    agg["calls"] += 1
                    agg["lines"] += len(found)
                    agg["files"].add(rel)
                    agg["Write" if name == "Write" else "Edit"] += 1
                    if args.show == rid:
                        for ln, text in found:
                            p1_shown.append((ts, rel, name, ln + 1, text))
            if name != "NotebookEdit":
                p2_event = {"tool_name": name, "tool_input": block.get("input") or {}}
                for rel, rid, found, _whole in p2_popup_centre.evaluate_tool(p2_event, offline=True):
                    agg = p2_by[rid]
                    agg["calls"] += 1
                    agg["lines"] += len(found)
                    agg["files"].add(rel)
                    agg["Write" if name == "Write" else "Edit"] += 1
                    if args.show == rid:
                        for ln, text in found:
                            p2_shown.append((ts, rel, name, ln + 1, text))
            if name != "NotebookEdit":
                f1_event = {"tool_name": name, "tool_input": block.get("input") or {}}
                for rel, rid, found, _whole in f1_vs_filters.evaluate_tool(f1_event, offline=True):
                    agg = f1_by[rid]
                    agg["calls"] += 1
                    agg["lines"] += len(found)
                    agg["files"].add(rel)
                    agg["Write" if name == "Write" else "Edit"] += 1
                    if args.show == rid:
                        for ln, text in found:
                            f1_shown.append((ts, rel, name, ln + 1, text))
            if name != "NotebookEdit":
                wk_event = {"tool_name": name, "tool_input": block.get("input") or {}}
                for rel, rid, found, _whole in wk1_database_values.evaluate_tool(wk_event, offline=True):
                    agg = wk_by[rid]
                    agg["calls"] += 1
                    agg["lines"] += len(found)
                    agg["files"].add(rel)
                    agg["Write" if name == "Write" else "Edit"] += 1
                    if args.show == rid:
                        for ln, text in found:
                            wk_shown.append((ts, rel, name, ln + 1, text))
            if name != "NotebookEdit":
                pt_event = {"tool_name": name, "tool_input": block.get("input") or {}}
                for rel, rid, found, _whole in pt1_player_text.evaluate_tool(pt_event, offline=True):
                    agg = pt_by[rid]
                    agg["calls"] += 1
                    agg["lines"] += len(found)
                    agg["files"].add(rel)
                    agg["Write" if name == "Write" else "Edit"] += 1
                    if args.show == rid:
                        for ln, text in found:
                            pt_shown.append((ts, rel, name, ln + 1, text))
            if name != "NotebookEdit" and lk_keys:
                lk_event = {"tool_name": name, "tool_input": block.get("input") or {}}
                # every key use written, judged against an empty lang.json, then split by today's lang.json
                for rel, rid, found, _whole in lk1_lang_keys.evaluate_tool(lk_event, offline=True, keys=frozenset(), prefixes=lk_prefixes):
                    agg = lk_by[rid]
                    agg["calls"] += 1
                    agg["lines"] += len(found)
                    agg["files"].add(rel)
                    agg["Write" if name == "Write" else "Edit"] += 1
                    for ln, text in found:
                        if rid == "LK1c":
                            ids = [m.group("key") for m in lk1_lang_keys.LANG_CALL.finditer(text)]
                        else:
                            wid = {m.group("key") for m in lk1_lang_keys.WIDGET_ID.finditer(text)}
                            ids = [m.group("key") for m in lk1_lang_keys.KEY_SHAPED.finditer(text) if m.group("key") not in wid]
                        resolved = bool(ids) and all(i in lk_keys for i in ids)
                        agg["later" if resolved else "missing"] += 1
                        if args.show in (rid, rid + "-missing") and (args.show == rid or not resolved):
                            lk_shown.append((ts, rel, name, ln + 1, ("[in lang.json today] " if resolved else "[NOT in lang.json today] ") + text))
            w3ev = {"tool_name": name, "cwd": cwd, "tool_input": block.get("input") or {}}
            t0 = time.perf_counter()
            w3_hits = w3_outside_root.evaluate_tool(w3ev)
            timings.append(time.perf_counter() - t0)
            if w3_hits:
                w3_tool_calls += 1
                if args.show == "W3":
                    for raw, bad in w3_hits:
                        w3_shown.append((ts, session, name, "(tool)", raw, bad))
        else:  # Bash or PowerShell: W1, W2 and W3
            shell_calls += 1
            event = {"tool_name": name, "agent_id": agent_id, "cwd": cwd, "tool_input": {"command": cmd}}
            hit = w1_dev_servers.evaluate_dev_server_event(event)
            if hit is not None:
                action, _agent_id = hit
                w1_calls += 1
                if args.show == "W1":
                    w1_shown.append((ts, session, name, action, cmd))
            if cmd:
                if f1_vs_filters.FILTERS_SUFFIX in cmd:
                    f1_event = dict(event, project_dir=g1_project_root(cwd, os.path.normpath(args.project_root)))
                    if args.filters_snapshot:
                        f1_event["filters_snapshot_dir"] = args.filters_snapshot
                    for rid, text in f1_vs_filters.evaluate_shell(f1_event):
                        agg = f1_by[rid]
                        agg["calls"] += 1
                        agg["lines"] += 1
                        agg["files"].add(session)
                        agg["shell"] += 1
                        if args.show == rid:
                            f1_shown.append((ts, session[:12], name, 0, text))
                for rid, text in a1_sharp_scaling.evaluate_shell(event):
                    agg = a1_by[rid]
                    agg["calls"] += 1
                    agg["lines"] += 1
                    agg["files"].add(session)
                    agg["shell"] += 1
                    if args.show == rid:
                        a1_shown.append((ts, session[:12], name, 0, text))
                if "git" in cmd.lower():
                    g1_event = dict(event, project_dir=g1_project_root(cwd, os.path.normpath(args.project_root)))
                    g1_found = g1_working_untracked.evaluate_shell(g1_event)
                    if g1_found:
                        g1_calls += 1
                        for _rid, (seg, sub, target, reason) in g1_found:
                            g1_shown.append((ts, session, name, sub, target, reason, cmd))
                found = w2_literal_delete_paths.find_delete_hits(cmd, name == "PowerShell")
                if found:
                    w2_calls += 1
                    w2_hits += len(found)
                    if args.show == "W2":
                        for seg, verb, target, reason in found:
                            w2_shown.append((ts, session, name, verb, target, reason, cmd))
                t0 = time.perf_counter()
                w3s_hits = w3_outside_root.evaluate_shell(event)
                timings.append(time.perf_counter() - t0)
                if any(r == "W3" for r, _ in w3s_hits):
                    w3_shell_calls += 1
                if any(r == "W3-unresolved" for r, _ in w3s_hits):
                    w3_unresolved_calls += 1
                for rid, detail in w3s_hits:
                    if rid != "W3":
                        continue
                    w3_shell_hits += 1
                    if args.show == "W3":
                        seg, verb, raw, bad = detail
                        w3_shown.append((ts, session, name, verb, raw, bad))

    print("roots: %s" % ", ".join(ascii(os.path.basename(r)) for r in roots))
    print("write/edit calls: %d, C++ under src/ judged: %d" % (calls - shell_calls - agent_calls, judged))
    print("%-5s %6s %6s %6s  %s" % ("rule", "calls", "lines", "files", "message"))
    for rid, _fn, _needs in cpp_source.RULES:
        agg = by_rule.get(rid, {"calls": 0, "lines": 0, "files": set()})
        print("%-5s %6d %6d %6d  %s" % (rid, agg["calls"], agg["lines"], len(agg["files"]),
                                         ascii(MSG[rid][:70])))
    print("DB-layer C++ writes judged by S1: %d Edit/MultiEdit, %d Write" % (s1_judged["Edit"], s1_judged["Write"]))
    for rid in s1_schemata_gap.MSG:
        agg = s1_by.get(rid, {"calls": 0, "lines": 0, "files": set(), "Write": 0, "Edit": 0})
        print("%-5s %6d calls (%d Edit, %d Write) %6d lines %6d files  %s"
              % (rid, agg["calls"], agg["Edit"], agg["Write"], agg["lines"], len(agg["files"]), ascii(MSG[rid][:60])))
    for rid in a1_sharp_scaling.MSG:
        agg = a1_by.get(rid, {"calls": 0, "lines": 0, "files": set(), "Write": 0, "Edit": 0, "shell": 0})
        print("%-5s %6d calls (%d Edit, %d Write, %d shell) %6d lines %6d files  %s"
              % (rid, agg["calls"], agg["Edit"], agg["Write"], agg["shell"], agg["lines"], len(agg["files"]),
                 ascii(MSG[rid][:50])))
    for rid in p1_popup_buttons.MSG:
        agg = p1_by.get(rid, {"calls": 0, "lines": 0, "files": set(), "Write": 0, "Edit": 0})
        print("%-5s %6d calls (%d Edit, %d Write) %6d lines %6d files  %s"
              % (rid, agg["calls"], agg["Edit"], agg["Write"], agg["lines"], len(agg["files"]), ascii(MSG[rid][:60])))
    for rid in f1_vs_filters.MSG:
        agg = f1_by.get(rid, {"calls": 0, "lines": 0, "files": set(), "Write": 0, "Edit": 0, "shell": 0})
        print("%-5s %6d calls (%d Edit, %d Write, %d shell) %6d lines %6d files  %s"
              % (rid, agg["calls"], agg["Edit"], agg["Write"], agg["shell"], agg["lines"], len(agg["files"]),
                 ascii(MSG[rid][:50])))
    for rid in p2_popup_centre.MSG:
        agg = p2_by.get(rid, {"calls": 0, "lines": 0, "files": set(), "Write": 0, "Edit": 0})
        print("%-5s %6d calls (%d Edit, %d Write) %6d lines %6d files  %s"
              % (rid, agg["calls"], agg["Edit"], agg["Write"], agg["lines"], len(agg["files"]), ascii(MSG[rid][:60])))
    for rid in pt1_player_text.MSG:
        agg = pt_by.get(rid, {"calls": 0, "lines": 0, "files": set(), "Write": 0, "Edit": 0})
        print("%-5s %6d calls (%d Edit, %d Write) %6d lines %6d files  %s"
              % (rid, agg["calls"], agg["Edit"], agg["Write"], agg["lines"], len(agg["files"]), ascii(MSG[rid][:60])))
    for rid in lk1_lang_keys.MSG:
        agg = lk_by.get(rid, {"calls": 0, "lines": 0, "files": set(), "Write": 0, "Edit": 0, "later": 0, "missing": 0})
        print("%-5s %6d calls (%d Edit, %d Write) %6d lines %6d files, key in lang.json today %d, missing today %d  %s"
              % (rid, agg["calls"], agg["Edit"], agg["Write"], agg["lines"], len(agg["files"]), agg["later"], agg["missing"], ascii(MSG[rid][:40])))
    for rid in wk1_database_values.MSG:
        agg = wk_by.get(rid, {"calls": 0, "lines": 0, "files": set(), "Write": 0, "Edit": 0})
        print("%-5s %6d calls (%d Edit, %d Write) %6d lines %6d files  %s"
              % (rid, agg["calls"], agg["Edit"], agg["Write"], agg["lines"], len(agg["files"]), ascii(MSG[rid][:60])))
    print("\nbash/powershell calls: %d, W1 hits: %d  %s"
          % (shell_calls, w1_calls, ascii(MSG["W1"][:70])))
    print("bash/powershell calls: %d, G1 calls flagged: %d, hits: %d  %s"
          % (shell_calls, g1_calls, len(g1_shown), ascii(MSG["G1"][:70])))
    print("bash/powershell calls: %d, W2 calls flagged: %d, W2 target hits: %d  %s"
          % (shell_calls, w2_calls, w2_hits, ascii(MSG["W2"][:70])))
    print("write/edit/notebook calls: %d, W3 (tool) flagged: %d  %s"
          % (calls - shell_calls - agent_calls, w3_tool_calls, ascii(MSG["W3"][:70])))
    print("agent/task calls: %d, W5 hits: %d  %s"
          % (agent_calls, len(w5_shown), ascii(MSG["W5"][:70])))
    print("bash/powershell calls: %d, W3 (shell) calls flagged: %d, target hits: %d, "
          "W3-unresolved calls: %d"
          % (shell_calls, w3_shell_calls, w3_shell_hits, w3_unresolved_calls))
    if timings:
        st = sorted(timings)
        n = len(st)
        print("W3 per-call timing (parse+resolve only, no interpreter start-up): min %.3fms  "
              "median %.3fms  p95 %.3fms  max %.3fms  (n=%d)"
              % (st[0] * 1000, st[n // 2] * 1000, st[int(n * 0.95)] * 1000, st[-1] * 1000, n))
    if args.show and args.show not in ("W1", "W2", "W3", "W5", "G1"):
        all_hits = shown + s1_shown + a1_shown + p1_shown + p2_shown + f1_shown + wk_shown + pt_shown + lk_shown
        rows = list(all_hits)
        if args.sample:
            random.Random(args.seed).shuffle(rows)
            rows = rows[:args.sample]
        else:
            rows = rows[:args.limit]
        print("\n%s: %d hit line(s), showing %d" % (args.show, len(all_hits), len(rows)))
        for ts, rel, tool, ln, text in rows:
            print("  %s %-5s %s:%d  %s" % (ts[:10], tool, ascii(rel), ln, ascii(text)))
    if args.show == "W1":
        rows = w1_shown
        if args.sample:
            random.Random(args.seed).shuffle(rows)
            rows = rows[:args.sample]
        else:
            rows = rows[:args.limit]
        print("\nW1: %d hit call(s), showing %d" % (len(w1_shown), len(rows)))
        for ts, session, tool, action, cmd in rows:
            print("  %s %-10s %-12s %-20s %s" % (ts[:10], ascii(session)[:12], tool, action, ascii(cmd)[:120]))
    if args.show == "G1":
        rows = g1_shown
        if args.sample:
            random.Random(args.seed).shuffle(rows)
            rows = rows[:args.sample]
        else:
            rows = rows[:args.limit]
        print("\nG1: %d hit(s) in %d call(s), showing %d" % (len(g1_shown), g1_calls, len(rows)))
        for ts, session, tool, sub, target, reason, cmd in rows:
            print("  %s %-10s %-12s %-14s %-30s %s" % (ts[:10], ascii(session)[:12], tool, sub,
                                                       ascii(target)[:30], ascii(reason)[:60]))
            print("      cmd: %s" % ascii(cmd)[:160])
    if args.show == "W5":
        rows = w5_shown
        if args.sample:
            random.Random(args.seed).shuffle(rows)
            rows = rows[:args.sample]
        else:
            rows = rows[:args.limit]
        print("\nW5: %d hit call(s), showing %d" % (len(w5_shown), len(rows)))
        for ts, session, agent_id, tool, target, description in sorted(rows):
            print("  %s %-10s agent=%-18s %-5s -> %-16s %s" % (ts[:19], ascii(session)[:10], ascii(agent_id)[:18],
                                                             tool, ascii(target)[:16], ascii(description)[:70]))
    if args.show == "W2":
        rows = w2_shown
        if args.sample:
            random.Random(args.seed).shuffle(rows)
            rows = rows[:args.sample]
        else:
            rows = rows[:args.limit]
        print("\nW2: %d target hit(s), showing %d" % (len(w2_shown), len(rows)))
        for ts, session, tool, verb, target, reason, cmd in rows:
            print("  %s %-10s %-12s %-8s %-30s %s" % (ts[:10], ascii(session)[:12], tool, verb,
                                                        ascii(target or "(none)")[:30], ascii(reason)))
            print("      cmd: %s" % ascii(cmd)[:160])
    if args.show == "W3":
        rows = w3_shown
        if args.sample:
            random.Random(args.seed).shuffle(rows)
            rows = rows[:args.sample]
        else:
            rows = rows[:args.limit]
        print("\nW3: %d hit(s), showing %d" % (len(w3_shown), len(rows)))
        for ts, session, tool, verb, raw, bad in rows:
            print("  %s %-10s %-12s %-14s %-40s -> %s" % (ts[:10], ascii(session)[:12], tool, verb,
                                                            ascii(raw)[:40], ascii(bad)))


if __name__ == "__main__":
    main()
