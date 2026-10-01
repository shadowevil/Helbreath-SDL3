"""The hit log and the PreToolUse deny. Every hit is one ASCII JSON line in build/hooks/hits.jsonl,
which rotates to .1 at 5 MB; the only thing ever printed is a deny, as ASCII JSON."""
import json
import os
import sys
import time

# this file is .claude/hooks/hooklib/output.py: the hooks dir is one up, the repo root two above that
HOOKS_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
REPO = os.path.dirname(os.path.dirname(HOOKS_DIR))
HITS_PATH = os.path.join(REPO, "build", "hooks", "hits.jsonl")
LOG_MAX_BYTES = 5 * 1024 * 1024
BREADCRUMB_TAIL_BYTES = 16 * 1024  # how much of the log's end is checked for repeats of a breadcrumb
BREADCRUMB_REPEAT_MAX = 5  # identical breadcrumbs kept in that tail; a rule that raises on every call stops growing the log
SAMPLE_MAX = 3
EXCERPT_MAX = 160


def excerpt(s):
    s = " ".join(s.split())
    return s[:EXCERPT_MAX]


def append_rows(rows):
    """Append hit rows to HITS_PATH, one JSON object per line, rotating the file to .1 past
    LOG_MAX_BYTES first. HITS_PATH is read at call time, so a self-test may point it elsewhere."""
    os.makedirs(os.path.dirname(HITS_PATH), exist_ok=True)
    try:
        if os.path.getsize(HITS_PATH) > LOG_MAX_BYTES:
            os.replace(HITS_PATH, HITS_PATH + ".1")
    except OSError:
        pass
    with open(HITS_PATH, "a", encoding="ascii", newline="\n") as fh:
        for row in rows:
            fh.write(json.dumps(row, ensure_ascii=True) + "\n")


def breadcrumb_repeats(sample):
    """How many breadcrumb rows with this sample sit in the last BREADCRUMB_TAIL_BYTES of the log."""
    try:
        with open(HITS_PATH, "rb") as fh:
            fh.seek(0, os.SEEK_END)
            fh.seek(max(0, fh.tell() - BREADCRUMB_TAIL_BYTES))
            tail = fh.read().decode("ascii", "replace")
    except OSError:
        return 0
    needle = json.dumps([sample], ensure_ascii=True)
    return sum(1 for line in tail.splitlines() if '"rule": "hook-error"' in line and needle in line)


def breadcrumb(module, phase, exc, event=None):
    """One ASCII row in the hits log when a rule module raised and was skipped: the module (a module
    object or a name), the phase (evaluate_tool, decide, evaluate, ...) and the exception TYPE, never its
    message. A row identical to BREADCRUMB_REPEAT_MAX others in the log's tail is dropped, so a rule that
    raises on every call cannot flood the log. Never raises: a breadcrumb cannot fail a hook."""
    try:
        name = module if isinstance(module, str) else str(getattr(module, "__name__", None) or type(module).__name__)
        sample = excerpt("%s %s %s" % (name, phase, type(exc).__name__))
        if breadcrumb_repeats(sample) >= BREADCRUMB_REPEAT_MAX:
            return
        event = event if isinstance(event, dict) else {}
        append_rows([{
            "ts": time.strftime("%Y-%m-%dT%H:%M:%S%z"), "mode": "error", "rule": "hook-error",
            "tool": event.get("tool_name"), "file": None, "whole": None, "n": 1, "lines": [],
            "sample": [sample],
            "session": event.get("session_id"), "agent": event.get("agent_id"), "ms": 0,
            "msg": "a rule module raised and was skipped; its findings and verdict for this call are lost",
        }])
    except Exception:
        pass


def deny(reason):
    """A PreToolUse deny carrying `reason`."""
    return {"hookSpecificOutput": {"hookEventName": "PreToolUse", "permissionDecision": "deny",
                                   "permissionDecisionReason": reason}}


def combine_deny(*verdicts):
    """One PreToolUse deny combining every non-None verdict's reason, or None if none denied. A
    PreToolUse hook returns a single decision, so std_guard's C++-standards deny and W3's
    write-outside-root deny (independent checks on the same Write/Edit/MultiEdit/NotebookEdit call)
    are merged here rather than one silently overwriting the other."""
    reasons = [v["hookSpecificOutput"]["permissionDecisionReason"] for v in verdicts if v]
    if not reasons:
        return None
    return {"hookSpecificOutput": {"hookEventName": "PreToolUse", "permissionDecision": "deny",
                                   "permissionDecisionReason": " | ".join(reasons)}}


def print_verdict(verdict):
    sys.stdout.write(json.dumps(verdict, ensure_ascii=True))
    sys.stdout.flush()
