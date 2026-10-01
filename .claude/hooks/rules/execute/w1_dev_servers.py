"""W1 - the dev servers are the PM's (RULES.md sect. 23). Log-only: never in ENFORCE.

    evaluate_shell(event)  Bash/PowerShell -> [("W1", action)] when a sub-agent outside its own
                           worktree starts, stops or restarts a dev server, else []
"""
import os
import re
import subprocess
import time

from hooklib.output import deny
from hooklib.policy import ENFORCE, MODE
from hooklib.shell import shell_tokens, split_top_level

MSG = {
    "W1": "Sub-agent controlling the dev servers. The PM is the only one who starts, stops or restarts "
          "them (user rule 2026-09-28, team_workflow.md: \"They should request a restart - unless it's "
          "because they are in their own worktree to which fair\"): send main a request instead of "
          "running dev_servers.ps1, stopping/starting worldserver or loginserver, or launching "
          "bin/server/*.exe yourself. An agent working in its own git worktree may run its own servers.",
}

# a run of dev_servers.ps1: the script path plus something that actually executes it, not a
# read (grep/cat/Select-String/sed/awk/head/tail/wc/Get-FileHash/Get-Item/...) that merely
# mentions the filename (audit finding, 2026-09-28)
DEV_SERVERS_SCRIPT = re.compile(r"dev_servers\.ps1", re.I)
READ_VERB = re.compile(r"\b(?:grep|rg|ag|select-string|sls|findstr|cat|type|head|tail|less|more|"
                        r"get-content|gc|sed|awk|wc|get-filehash|get-item|md5sum|ls|dir)\b", re.I)
EXEC_MARKER = re.compile(r"\b(?:powershell(?:\.exe)?|pwsh(?:\.exe)?|start-process|invoke-expression|iex)\b"
                          r"|(?:^|[;&|]\s*)\.[\\/]"
                          r"|&\s*['\"]", re.I)
STOP_PROC = re.compile(r"\bstop-process\b[^\n]{0,80}?\b(worldserver|loginserver)\b", re.I)
TASKKILL = re.compile(r"\btaskkill\b[^\n]{0,80}?\b(worldserver|loginserver)(?:\.exe)?\b", re.I)
EXE_NAMES = ("worldserver.exe", "loginserver.exe")


def exe_launch(toks):
    """The exe name if this segment's tokens actually LAUNCH worldserver.exe/loginserver.exe -
    the exe is the segment's own command, or Start-Process's target (positional or -FilePath) -
    not merely read, hashed, copied or grepped (audit finding, 2026-09-28: `Get-Item`, `ls`,
    `md5sum`, `Get-FileHash`, `cp`, `sed` over the path are not launches)."""
    if not toks:
        return None
    head_l = toks[0].lower()
    if head_l.endswith(EXE_NAMES):
        return toks[0]
    if head_l != "start-process":
        return None
    i = 1
    while i < len(toks):
        t = toks[i]
        tl = t.lower()
        if tl == "-filepath" and i + 1 < len(toks):
            if toks[i + 1].lower().endswith(EXE_NAMES):
                return toks[i + 1]
            i += 2
            continue
        if not t.startswith("-") and tl.endswith(EXE_NAMES):
            return t
        i += 1
    return None


def dev_server_action(cmd):
    """What dev-server control this command string performs ('dev_servers.ps1', 'stop worldserver',
    'taskkill loginserver', 'start worldserver', ...), or None. Judges the command text only - it
    never runs anything itself."""
    if DEV_SERVERS_SCRIPT.search(cmd) and not (READ_VERB.search(cmd) and not EXEC_MARKER.search(cmd)):
        return "dev_servers.ps1"
    m = STOP_PROC.search(cmd)
    if m:
        return "stop " + m.group(1).lower()
    m = TASKKILL.search(cmd)
    if m:
        return "taskkill " + m.group(1).lower()
    for seg in split_top_level(cmd):
        # powershell=False: comma-splitting is irrelevant to exe-launch detection (only the
        # segment's own head token / Start-Process's target matter, never a comma-array argument)
        exe = exe_launch(shell_tokens(seg, powershell=False) or [])
        if exe:
            return "start " + exe.lower()
    return None


def is_worktree_cwd(cwd):
    """Whether cwd sits in a linked git worktree rather than the main checkout: --git-common-dir
    (shared, points at the main repo's .git) differs from --git-dir (this checkout's own, under
    .git/worktrees/<name> for a linked one). False (assume main checkout) on any doubt - a sub-agent
    that is not provably in its own worktree stays subject to W1."""
    if not cwd or not os.path.isdir(cwd):
        return False
    try:
        def git(arg):
            out = subprocess.run(["git", "rev-parse", arg], cwd=cwd, capture_output=True,
                                  text=True, timeout=3, check=False)
            return out.stdout.strip() if out.returncode == 0 else ""
        common = git("--git-common-dir")
        gitdir = git("--git-dir")
        if not common or not gitdir:
            return False
        return os.path.normcase(os.path.abspath(os.path.join(cwd, common))) != \
            os.path.normcase(os.path.abspath(os.path.join(cwd, gitdir)))
    except Exception:
        return False


def evaluate_dev_server_event(event, worktree_check=is_worktree_cwd):
    """(action, agent_id) when a sub-agent, outside its own worktree, is controlling the dev
    servers - else None. The PM (no agent_id on the event) may always control them."""
    if (event.get("tool_name") or "") not in ("Bash", "PowerShell"):
        return None
    agent_id = event.get("agent_id")
    if not agent_id:
        return None
    cmd = (event.get("tool_input") or {}).get("command") or ""
    if not cmd:
        return None
    action = dev_server_action(cmd)
    if action is None:
        return None
    if worktree_check(event.get("cwd") or ""):
        return None
    return action, agent_id


def evaluate_shell(event, worktree_check=is_worktree_cwd):
    """[("W1", action)] for a sub-agent controlling the dev servers outside its own worktree, else []."""
    hits = []
    hit = evaluate_dev_server_event(event, worktree_check=worktree_check)
    if hit is not None:
        action, _agent_id = hit
        hits.append(("W1", action))
    return hits


def log_rows(event, tool_hits, shell_hits, ms):
    ts = time.strftime("%Y-%m-%dT%H:%M:%S%z")
    return [{
        "ts": ts, "mode": "enforce" if rid in ENFORCE else MODE, "rule": rid,
        "tool": event.get("tool_name"), "file": None, "whole": None, "n": 1,
        "lines": [], "sample": [detail],
        "session": event.get("session_id"), "agent": event.get("agent_id"),
        "ms": ms, "msg": MSG.get(rid, ""),
    } for rid, detail in shell_hits]


def decide(event, tool_hits, shell_hits, enforce=None):
    """The PreToolUse deny once "W1" is enforced, or None. Never in the real ENFORCE."""
    enforce = ENFORCE if enforce is None else enforce
    reasons = ["W1: %s - %s" % (detail, MSG.get(rid, "")) for rid, detail in shell_hits if rid in enforce]
    return deny(" | ".join(reasons)) if reasons else None


# W1 cases: (tool, agent_id, cwd is a worktree, command, must fire)
DEV_SERVER_CASES = [
    ("Bash", "a1", False, "powershell -File src/tools/scripts/dev_servers.ps1", True),
    ("PowerShell", "a1", False, "Stop-Process -Name worldserver -Force", True),
    ("Bash", "a1", False, "taskkill /F /IM loginserver.exe", True),
    ("PowerShell", "a1", False, "Start-Process bin\\server\\worldserver.exe", True),
    ("Bash", "a1", False, "& 'bin/server/loginserver.exe'", True),
    ("Bash", None, False, "powershell -File src/tools/scripts/dev_servers.ps1", False),  # the PM may
    ("PowerShell", "a1", True, "Stop-Process -Name worldserver -Force", False),  # its own worktree
    ("Bash", "a1", False, "pwsh src/tools/scripts/world_boot_verify.ps1", False),
    ("Bash", "a1", False, "pwsh src/tools/scripts/world_self_test_verify.ps1", False),
    ("Bash", "a1", False, "pwsh src/tools/scripts/handoff_verify.ps1", False),
    ("Bash", "a1", False, "cat bin/server/supervisor.log", False),
    ("Bash", "a1", False, "cat bin/server/supervisor.pid", False),
    ("PowerShell", "a1", False, "Get-Process worldserver", False),
    ("Bash", "a1", False, 'grep -rn "worldserver" src/tools/scripts/dev_servers.ps1', False),
    ("Write", "a1", False, "Stop-Process -Name worldserver", False),  # not a shell tool at all
    ("Bash", "a1", False, "", False),  # no command
    # audit fix, 2026-09-28: reading/hashing/copying the exe is not launching it
    ("Bash", "a1", False, "Get-Item bin/server/worldserver.exe", False),
    ("Bash", "a1", False, "ls bin/server/worldserver.exe", False),
    ("Bash", "a1", False, "md5sum bin/server/worldserver.exe", False),
    ("PowerShell", "a1", False, "Get-FileHash bin/server/worldserver.exe", False),
    ("Bash", "a1", False, "cp bin/server/worldserver.exe D:\\backup\\", False),
    ("Bash", "a1", False, "sed -n '1p' bin/server/worldserver.exe", False),
    ("PowerShell", "a1", False, "Start-Process -FilePath bin\\server\\worldserver.exe", True),
]


def run_self_test():
    """(case count, [failure, ...]) for W1."""
    failures = []
    # W1: a sub-agent (agent_id set) outside its own worktree, controlling the dev servers
    if "W1" not in MSG:
        failures.append("W1 has no message")
    for tool, agent_id, in_worktree, cmd, want in DEV_SERVER_CASES:
        ev2 = {"tool_name": tool, "agent_id": agent_id, "cwd": "C:/repo", "tool_input": {"command": cmd}}
        got = evaluate_dev_server_event(ev2, worktree_check=lambda c, w=in_worktree: w) is not None
        if got != want:
            failures.append("W1 must %s: tool=%s agent=%r wt=%s cmd=%r"
                             % ("fire" if want else "not fire", tool, agent_id, in_worktree, cmd[:70]))
    if not any(c[4] for c in DEV_SERVER_CASES) or not any(not c[4] for c in DEV_SERVER_CASES):
        failures.append("W1 lacks a must-fire or must-not-fire case")
    return len(DEV_SERVER_CASES), failures
