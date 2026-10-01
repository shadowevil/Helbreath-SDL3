"""The one PreToolUse flow every entry point shares. The entry point classifies the call into its
action(s) (ACTIONS_FOR_TOOL) and names each action's rule modules (RULE_MODULES); this runs them,
logs every hit, and prints one deny merging every module's verdict (a PreToolUse hook returns a
single decision, so two rules denying the same call are joined, never one overwriting the other).

A rule module offers evaluate_tool(event) and/or evaluate_shell(event) - each returns [] for an
event it does not judge - plus log_rows(event, tool_hits, shell_hits, ms) and decide(event,
tool_hits, shell_hits, enforce=None). Each module only ever sees its own hits.

Fails open: any error allows the call and prints nothing."""
import json
import sys
import time

from hooklib import output


def modules_for(tool, actions_for_tool, rule_modules):
    """Every rule module this tool call's action(s) select, in order, each at most once."""
    seen = []
    for action in actions_for_tool.get(tool, ()):
        for mod in rule_modules.get(action, ()):
            if mod not in seen:
                seen.append(mod)
    return seen


def isolated(mod, phase, event):
    """mod.<phase>(event), or [] when the module has none or it raises: one module's error yields no
    findings from that module and never stops the others (an enforced deny must survive a broken
    log-only rule). A raise leaves one breadcrumb row in the hits log."""
    fn = getattr(mod, phase, None)
    try:
        return fn(event) if fn else []
    except Exception as exc:
        output.breadcrumb(mod, phase, exc, event)
        return []


def run(event, modules):
    """[(module, tool_hits, shell_hits), ...] for every selected module, hit or not."""
    return [(mod, isolated(mod, "evaluate_tool", event), isolated(mod, "evaluate_shell", event)) for mod in modules]


def decide_all(event, hit):
    """One deny merging every hit module's verdict; a module whose decide() raises is skipped."""
    verdicts = []
    for mod, th, sh in hit:
        try:
            verdicts.append(mod.decide(event, th, sh))
        except Exception as exc:
            output.breadcrumb(mod, "decide", exc, event)
    return output.combine_deny(*verdicts)


def main(actions_for_tool, rule_modules):
    """Hook entry: read the event from stdin, log every hit, and deny only for an id in ENFORCE."""
    try:
        started = time.time()
        event = json.loads(sys.stdin.read() or "{}")
        results = run(event, modules_for(event.get("tool_name") or "", actions_for_tool, rule_modules))
        ms = int((time.time() - started) * 1000)
        hit = [(mod, th, sh) for mod, th, sh in results if th or sh]
        rows = []
        for mod, th, sh in hit:
            try:
                rows.extend(mod.log_rows(event, th, sh, ms))
            except Exception as exc:
                output.breadcrumb(mod, "log_rows", exc, event)
        if rows:
            try:
                output.append_rows(rows)
            except Exception:
                pass
        verdict = decide_all(event, hit)
        if verdict is not None:
            output.print_verdict(verdict)
    except Exception:
        pass
    sys.exit(0)
