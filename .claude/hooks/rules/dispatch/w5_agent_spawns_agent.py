"""W5 - agents do not spawn agents (RULES.md sect. 26). Log-only: never in ENFORCE; enforcing is the
user's call.

    evaluate_tool(event)  Agent/Task -> [(target subagent_type, agent_id, description)] when the
                          call comes from inside a sub-agent, else []
"""
import io
import json
import os
import sys
import time

from hooklib import output
from hooklib.output import excerpt
from hooklib.policy import ENFORCE, MODE

MSG = {
    "W5": "Sub-agent spawning an agent. Agents do not spawn agents; only the PM dispatches "
          "(CLAUDE.md \"the team\"; incident 2026-09-28, a filer sub-agent spawned 8 agents): do not "
          "call the Agent tool from inside an agent. Report what you need dispatched, and why, to the "
          "PM in your final report instead.",
}

AGENT_TOOLS = ("Agent", "Task")  # `Task` is the older name of the Agent tool


def evaluate_agent_spawn_event(event):
    """(target subagent_type, agent_id, description) when a call to the Agent tool is made from
    INSIDE a sub-agent, else None. Keyed on `agent_id` alone: it is present only in a sub-agent's
    hook input. `agent_type` is not a signal - a main session started with `--agent` carries it too.
    The PM (no agent_id) may always dispatch."""
    if (event.get("tool_name") or "") not in AGENT_TOOLS:
        return None
    agent_id = event.get("agent_id")
    if not agent_id:
        return None
    ti = event.get("tool_input")
    ti = ti if isinstance(ti, dict) else {}
    target = str(ti.get("subagent_type") or "(default)")
    return target, agent_id, str(ti.get("description") or "")


def evaluate_tool(event):
    """[hit] for a sub-agent's Agent/Task call, else []."""
    hit = evaluate_agent_spawn_event(event)
    return [] if hit is None else [hit]


def log_rows(event, tool_hits, shell_hits, ms):
    rows = []
    for target, agent_id, description in tool_hits:
        rows.append({
            "ts": time.strftime("%Y-%m-%dT%H:%M:%S%z"), "mode": "enforce" if "W5" in ENFORCE else MODE,
            "rule": "W5", "tool": event.get("tool_name"), "file": None, "whole": None, "n": 1,
            "lines": [], "sample": [excerpt("spawn %s: %s" % (target, description))],
            "session": event.get("session_id"), "agent": agent_id, "agent_type": event.get("agent_type"),
            "ms": ms, "msg": MSG.get("W5", ""),
        })
    return rows


def decide_agent_spawn(event, hit, enforce=None):
    """The PreToolUse deny for a W5 hit once "W5" is in ENFORCE, else None. Never in the real
    ENFORCE today: enforcing is the user's call."""
    enforce = ENFORCE if enforce is None else enforce
    if hit is None or "W5" not in enforce:
        return None
    target, _agent_id, description = hit
    reason = "W5: sub-agent tried to spawn %s (%s) - %s" % (target, excerpt(description), MSG.get("W5", ""))
    return {"hookSpecificOutput": {"hookEventName": "PreToolUse", "permissionDecision": "deny",
                                   "permissionDecisionReason": reason}}


def decide(event, tool_hits, shell_hits, enforce=None):
    return decide_agent_spawn(event, tool_hits[0] if tool_hits else None, enforce)


# (tool_name, agent_id, agent_type, must fire)
W5_CASES = [
    ("Agent", "a1b2c3", "server", True),              # a sub-agent dispatching: the incident
    ("Agent", "a1b2c3", None, True),                  # agent_type absent: agent_id alone decides
    ("Task", "a1b2c3", "Explore", True),              # older tool name
    ("Agent", "x", "general-purpose", True),
    ("Agent", None, None, False),                     # the PM dispatching
    ("Agent", "", None, False),                       # empty agent_id is not a sub-agent
    ("Task", None, None, False),
    ("Agent", None, "client", False),                 # main session started with --agent: agent_type only
    ("Task", "", "client", False),
    ("Bash", "a1b2c3", "server", False),              # not the Agent tool
    ("PowerShell", "a1b2c3", None, False),
    ("Write", "a1b2c3", "sql", False),
    ("SendMessage", "a1b2c3", "server", False),       # messaging an existing agent is not spawning one
    ("Skill", "a1b2c3", None, False),
    ("", "a1b2c3", None, False),
    ("agent", "a1b2c3", None, False),                 # the tool name is exact
]
W5_EXTRA_CASES = 4 + 2 + 3  # malformed events, log-only/enforce checks, main_agent payloads


def run_self_test():
    """(case count, [failure, ...]) for W5."""
    import tempfile
    failures = []
    if "W5" not in MSG:
        failures.append("W5 has no message")
    for tool, agent_id, agent_type, want in W5_CASES:
        ev = {"tool_name": tool, "tool_input": {"subagent_type": "server", "description": "x", "prompt": "p"}}
        if agent_id is not None:
            ev["agent_id"] = agent_id
        if agent_type is not None:
            ev["agent_type"] = agent_type
        got = evaluate_agent_spawn_event(ev) is not None
        if got != want:
            failures.append("W5 must %s: tool=%r agent_id=%r agent_type=%r"
                            % ("fire" if want else "not fire", tool, agent_id, agent_type))
    if not any(c[3] for c in W5_CASES) or not any(not c[3] for c in W5_CASES):
        failures.append("W5 lacks a must-fire or must-not-fire case")
    # a malformed event never raises and never fires without an agent_id
    for bad in ({}, {"tool_name": "Agent"}, {"tool_name": "Agent", "agent_id": "a", "tool_input": None},
                {"tool_name": "Agent", "agent_id": "a", "tool_input": "junk"}):
        try:
            hit = evaluate_agent_spawn_event(bad)
        except Exception as exc:
            failures.append("W5 raised on %r: %r" % (bad, exc))
            continue
        if bad.get("agent_id") and (hit is None or hit[0] != "(default)"):
            failures.append("W5 must fire with a default target on %r" % (bad,))
        if not bad.get("agent_id") and hit is not None:
            failures.append("W5 fired without an agent_id on %r" % (bad,))
    ev = {"tool_name": "Agent", "agent_id": "a1", "session_id": "s1",
          "tool_input": {"subagent_type": "Explore", "description": "sweep\nthe tree"}}
    hit = evaluate_agent_spawn_event(ev)
    if hit is None or hit[0] != "Explore":
        failures.append("W5 did not report the target subagent_type")
    # log-only: the real ENFORCE never denies W5 (only the user enforces), a forced enforce does
    if "W5" in ENFORCE:
        failures.append("W5 is in ENFORCE; enforcing is the user's call")
    if decide_agent_spawn(ev, hit) is not None or decide_agent_spawn(ev, hit, enforce=frozenset()) is not None:
        failures.append("W5 denied while log-only")
    out = (decide_agent_spawn(ev, hit, enforce=frozenset({"W5"})) or {}).get("hookSpecificOutput", {})
    if out.get("permissionDecision") != "deny" or "W5" not in out.get("permissionDecisionReason", "") \
            or "PM" not in out.get("permissionDecisionReason", ""):
        failures.append("W5 did not deny when enforced")
    else:
        try:
            json.dumps(out, ensure_ascii=True).encode("ascii")
        except UnicodeEncodeError:
            failures.append("W5 deny output is not ASCII")
    if decide_agent_spawn(ev, None, enforce=frozenset({"W5"})) is not None:
        failures.append("W5 denied with no hit")
    # agent_guard end to end, in process: the log line goes to a temp path, the PM logs nothing,
    # log-only prints nothing, and a broken payload is silent and allows
    import agent_guard
    real_hits, real_stdin, real_stdout = output.HITS_PATH, sys.stdin, sys.stdout
    with tempfile.TemporaryDirectory(prefix="w5_selftest_") as tmp:
        output.HITS_PATH = os.path.join(tmp, "hooks", "hits.jsonl")
        try:
            for payload, want_lines in ((json.dumps(ev), 1),
                                        (json.dumps({"tool_name": "Agent", "tool_input": {}}), 0),
                                        ("not json", 0)):
                sys.stdin = io.StringIO(payload)
                sys.stdout = captured = io.StringIO()
                try:
                    agent_guard.main()
                except SystemExit as exc:
                    if exc.code not in (0, None):
                        failures.append("W5 agent_guard exited %r" % (exc.code,))
                sys.stdout = real_stdout
                if captured.getvalue():
                    failures.append("W5 agent_guard printed while log-only: %r" % captured.getvalue()[:60])
                try:
                    with open(output.HITS_PATH, encoding="ascii") as fh:
                        n = len(fh.read().splitlines())
                    os.remove(output.HITS_PATH)
                except OSError:
                    n = 0
                if n != want_lines:
                    failures.append("W5 agent_guard logged %d line(s), want %d, for %r" % (n, want_lines, payload[:40]))
        finally:
            output.HITS_PATH, sys.stdin, sys.stdout = real_hits, real_stdin, real_stdout
    return len(W5_CASES) + W5_EXTRA_CASES, failures
