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
