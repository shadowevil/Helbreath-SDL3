"""LK1 - no raw keys: a new lang key gets its lang.json entry in the same change that first uses it (user rule 2026-10-17:
"no raw keys, it should have been part of the process when you created the raw key"; CLAUDE.md "No raw keys", RULES.md
sect. 35).

lang.json is an entry inside stage/client/data/general.hba, so the keys come from hooklib/lang_keys.py (hbacli, cached).

LK1c: a changed line of src/client C++ calls lang::get / lang::format / lang::localized with a string-literal id that is
  not in lang.json.
LK1k: a changed line carries a key-shaped literal ("group.name") whose first segment is a lang.json group and which is not
  in lang.json (a table row, a constexpr id). A literal ending in `_` or `.` is a prefix a key is built from and is skipped.

Partly checkable: this sees only the id at the moment of the edit. The entry lands through the Workbench, so code written
before its entry fires and is not a violation yet; and an id built at run time cannot be seen. The build-time check
(src/tools/scripts/check_lang_keys.py) is the one that can tell whether the change is done.
A rule reports only the lines the write changes. Waiver: `// lang-ok: <why>` (non-blank reason) on the line or in the
unbroken run of comment lines above it, for an id that is not a lang.json key (a server-cache key, an asset path).
Log-only: never in ENFORCE."""
import re
import time

from hooklib import lang_keys, waiver
from hooklib.cpp_source import build_source
from hooklib.output import SAMPLE_MAX, excerpt
from hooklib.policy import ENFORCE, MODE

MSG = {
    "LK1c": "lang::get / format / localized with an id that is not in lang.json. No raw keys (user rule 2026-10-17): a "
            "new lang key gets its lang.json entry in the same change that first uses it, and a change that shows a raw "
            "key is not done. Add the entry to data/lang.json in general.hba (Workbench set_entry_text, verify by "
            "re-reading it) before you call this done. An id that is not a lang.json key takes a "
            "`// lang-ok: <why>` comment on or just above the line.",
    "LK1k": "A key-shaped literal in a lang.json group that is not in lang.json. No raw keys (user rule 2026-10-17): add "
            "the entry to data/lang.json in general.hba in the same change that first uses the key. A literal that is "
            "not a lang.json key (a server-cache id, an asset name) takes a `// lang-ok: <why>` comment on or just "
            "above the line.",
}

CLIENT_PREFIX = "src/client/"
WAIVER = "lang-ok"
TEXT_MAX_CHARS = 1_000_000  # a text past this is skipped, so a hostile file cannot outrun the hook timeout
LANG_CALL = re.compile(r"\blang::(?:get|format|localized)\s*\(\s*\"(?P<key>[\w.]+)\"")
KEY_SHAPED = re.compile(r"\"(?P<key>[a-z][a-z0-9_]*(?:\.[a-z0-9_]+)+)\"")
WIDGET_ID = re.compile(r"\badd_widget\w*\(\s*\w+\s*,\s*\"(?P<key>[\w.]+)\"")  # agent-bridge widget ids, not lang ids
NOT_KEYS = (".h", ".hpp", ".cpp", ".json", ".hba", ".png", ".log", ".txt", ".ttf", ".wav", ".ogg", ".exe", ".dll")


def candidate_lines(src):
    """[(line index, [call ids], [key-shaped ids])] for the changed code lines that name an id at all."""
    out = []
    for i, code in enumerate(src.code):
        if not src.is_changed(i) or code.lstrip().startswith("#include") or not code.strip() or '"' not in code:
            continue
        raw = src.raw[i]
        calls = [m.group("key") for m in LANG_CALL.finditer(raw)]
        widgets = {m.group("key") for m in WIDGET_ID.finditer(raw)}
        shaped = [m.group("key") for m in KEY_SHAPED.finditer(raw) if m.group("key") not in widgets]
        if calls or shaped:
            out.append((i, calls, shaped))
    return out


def judge_lines(src, keys, prefixes):
    """{"LK1c": [(line, excerpt)], "LK1k": [...]} for the candidate lines whose ids are not in `keys`."""
    found = {"LK1c": [], "LK1k": []}
    for i, calls, shaped in candidate_lines(src):
        rid = None
        if any(k not in keys for k in calls):
            rid = "LK1c"
        else:
            for k in shaped:
                if k in keys or k in calls or k.endswith(NOT_KEYS) or k.endswith("_") or k.split(".", 1)[0] not in prefixes:
                    continue
                rid = "LK1k"
        if rid is not None and not waiver.for_source(src, WAIVER).covers(i):
            found[rid].append((i, excerpt(src.raw[i])))
    return found


def evaluate_tool(event, offline=False, keys=None, prefixes=None):
    """[(rel, rule id, [(line index, excerpt), ...], whole), ...] for a Write/Edit/MultiEdit of src/client C++.
    `keys` stands in for lang.json (replay, self-test); None reads the real one and is silent when it cannot.
    `prefixes` overrides the lang.json groups LK1k judges against (replay's every-key-use pass)."""
    tool = event.get("tool_name") or ""
    ti = event.get("tool_input")
    if tool not in ("Write", "Edit", "MultiEdit") or not isinstance(ti, dict):
        return []
    path = ti.get("file_path")
    if not isinstance(path, str) or CLIENT_PREFIX not in path.replace("\\", "/").lower():
        return []
    if not path.lower().endswith((".cpp", ".h")):
        return []
    norm = path.replace("\\", "/").lower()
    if norm.startswith("working/") or "/working/" in norm:
        return []  # scratch is never in scope
    src = build_source(tool, ti, offline)
    if src is None or not src.rel.lower().startswith(CLIENT_PREFIX) or len(src.text) > TEXT_MAX_CHARS:
        return []
    if '"' not in src.text or not candidate_lines(src):
        return []
    if keys is None:
        keys = lang_keys.get()
        if keys is None:
            return []
    found = judge_lines(src, keys, lang_keys.prefixes(keys) if prefixes is None else prefixes)
    return [(src.rel, rid, lines, src.whole) for rid, lines in found.items() if lines]


def log_rows(event, tool_hits, shell_hits, ms):
    ts = time.strftime("%Y-%m-%dT%H:%M:%S%z")
    return [{
        "ts": ts, "mode": "enforce" if rid in ENFORCE else MODE, "rule": rid,
        "tool": event.get("tool_name"), "file": rel, "whole": whole, "n": len(found),
        "lines": [ln + 1 for ln, _ in found[:SAMPLE_MAX]], "sample": [t for _, t in found[:SAMPLE_MAX]],
        "session": event.get("session_id"), "agent": event.get("agent_id"),
        "ms": ms, "msg": MSG.get(rid, ""),
    } for rel, rid, found, whole in tool_hits]


def decide(event, tool_hits, shell_hits, enforce=None):
    """The PreToolUse deny for the hits whose id is enforced, or None. Never in the real ENFORCE."""
    enforce = ENFORCE if enforce is None else enforce
    reasons = ["%s: %s:%d `%s` - %s" % (rid, rel, found[0][0] + 1, found[0][1], MSG.get(rid, ""))
               for rel, rid, found, _whole in tool_hits if rid in enforce]
    if not reasons:
        return None
    return {"hookSpecificOutput": {"hookEventName": "PreToolUse", "permissionDecision": "deny",
                                   "permissionDecisionReason": " | ".join(reasons)}}


# ---- self-test -------------------------------------------------------------------------------------
KEYS = frozenset({"chat.title", "chat.input", "settings.tab_general", "login.remember", "item.type.sword", "ok"})
PATH = "src/client/x_screen.cpp"
TIMING_LINES = 20000
TIMING_SECONDS = 2.0  # the hook timeout is 10 s


def call(key, fn="get"):
    return 'void f()\n{\n\tauto s = lang::%s("%s");\n}\n' % (fn, key)


# (path, text, rule id, must fire?) - each judged as a whole-file Write against KEYS
CASES = [
    (PATH, call("chat.missing"), "LK1c", True),
    (PATH, call("chat.missing", "format"), "LK1c", True),
    (PATH, call("chat.missing", "localized"), "LK1c", True),
    (PATH, call("zzz.unknown"), "LK1c", True),
    (PATH, call("nodots"), "LK1c", True),
    ("C:\\r\\Helbreath\\src\\client\\x_screen.h", call("chat.missing"), "LK1c", True),
    (PATH, call("chat.title"), "LK1c", False),
    (PATH, call("ok"), "LK1c", False),
    (PATH, call("item.type.sword", "format"), "LK1c", False),
    (PATH, 'void f()\n{\n\tauto s = lang::get(key);\n}\n', "LK1c", False),
    (PATH, 'void f()\n{\n\tauto s = lang::get(std::string(prefix) + "chat.missing");\n}\n', "LK1c", False),
    (PATH, '// lang::get("chat.missing")\nint a = 0;\n', "LK1c", False),
    (PATH, 'int a = 0; /* lang::get("chat.missing") */\n', "LK1c", False),
    (PATH, 'const char* t = "lang::get(\\"chat.missing\\")";\n', "LK1c", False),
    (PATH, 'void f()\n{\n\t// lang-ok: a server-cache id\n\tauto s = lang::get("chat.missing");\n}\n', "LK1c", False),
    (PATH, 'void f()\n{\n\tauto s = lang::get("chat.missing"); // lang-ok: a server-cache id\n}\n', "LK1c", False),
    (PATH, '// lang-ok:\n' + call("chat.missing"), "LK1c", True),
    ("src/server/x.cpp", call("chat.missing"), "LK1c", False),
    ("src/shared/x.cpp", call("chat.missing"), "LK1c", False),
    ("src/client/x.txt", call("chat.missing"), "LK1c", False),
    ("working/src/client/x.cpp", call("chat.missing"), "LK1c", False),
    (PATH, 'static constexpr std::string_view k_id = "chat.missing";\n', "LK1k", True),
    (PATH, '{ "login.newbutton", 3 },\n', "LK1k", True),
    (PATH, 'static constexpr std::string_view k_id = "chat.title";\n', "LK1k", False),
    (PATH, 'auto p = std::string("settings.tab_") + name;\n', "LK1k", False),
    (PATH, 'auto p = "chat.";\n', "LK1k", False),
    (PATH, '#include "chat.h"\n', "LK1k", False),
    (PATH, '#define K_ID "chat.missing"\n', "LK1k", True),
    (PATH, 'auto p = "chat.missing.png";\n', "LK1k", False),
    (PATH, 'auto p = "data/lang.json";\n', "LK1k", False),
    (PATH, 'auto p = "foo.bar";\n', "LK1k", False),
    (PATH, 'auto p = "chat.Missing";\n', "LK1k", False),
    (PATH, 'auto p = "1.5";\n', "LK1k", False),
    (PATH, '// auto p = "chat.missing";\n', "LK1k", False),
    (PATH, '// lang-ok: not a lang key\nauto p = "chat.missing";\n', "LK1k", False),
    (PATH, 'add_widget(out, "login.newbutton", widget_kind::button, x);\n', "LK1k", False),
    (PATH, 'add_widget_value(out, "login.newbutton", widget_kind::text_field, x);\n', "LK1k", False),
    (PATH, call("chat.missing"), "LK1k", False),  # one line is one id: the call is LK1c, not also LK1k
]


def as_event(path, text, tool="Write"):
    return {"tool_name": tool, "tool_input": {"file_path": path, "content": text}}


def judge(path, text):
    """The rule ids a whole-file Write of `text` hits against KEYS."""
    return {rid for _rel, rid, _f, _w in evaluate_tool(as_event(path, text), offline=True, keys=KEYS)}


def run_self_test():
    """(case count, [failure, ...]): the table, the Edit snippet, the log line, the deny path, fail-open, hostile input."""
    import json
    import os
    import tempfile
    failures = []
    count = len(CASES)
    for rid in MSG:
        if not any(c[2] == rid and c[3] for c in CASES) or not any(c[2] == rid and not c[3] for c in CASES):
            failures.append("%s lacks a must-fire or must-not-fire case" % rid)
    for path, text, rid, want in CASES:
        if (rid in judge(path, text)) != want:
            failures.append("%s must %s: %s %r" % (rid, "fire" if want else "not fire", path, text[:80]))
    count += 8
    if evaluate_tool({"tool_name": "Read", "tool_input": {"file_path": PATH}}, keys=KEYS):
        failures.append("evaluate_tool judged a Read")
    snippet = {"tool_name": "Edit", "tool_input": {"file_path": PATH, "old_string": "a", "new_string": call("chat.missing")}}
    got = evaluate_tool(snippet, offline=True, keys=KEYS)
    if not got or got[0][1] != "LK1c" or got[0][2][0][0] != 2:
        failures.append("an Edit snippet must report LK1c on the call's line: %r" % (got,))
    fixed = {"tool_name": "Edit", "tool_input": {"file_path": PATH, "old_string": 'lang::get("chat.missing")',
                                                  "new_string": 'lang::get("chat.title")'}}
    if evaluate_tool(fixed, offline=True, keys=KEYS):
        failures.append("an Edit that fixes the id still fired")
    multi = {"tool_name": "MultiEdit", "tool_input": {"file_path": PATH, "edits": [
        {"old_string": "a", "new_string": call("chat.missing")}]}}
    if not evaluate_tool(multi, offline=True, keys=KEYS):
        failures.append("a MultiEdit did not fire LK1c")
    if evaluate_tool({"tool_name": "Write", "tool_input": {"file_path": None, "content": "x"}}, keys=KEYS):
        failures.append("a Write with no path was judged")
    hits = evaluate_tool(as_event(PATH, call("chat.missing")), offline=True, keys=KEYS)
    rows = log_rows(as_event(PATH, ""), hits, [], 1)
    if len(rows) != 1 or rows[0]["mode"] != "log-only" or rows[0]["rule"] != "LK1c" or rows[0]["lines"] != [3]:
        failures.append("LK1c log row is wrong: %r" % (rows,))
    try:
        json.dumps(rows).encode("ascii")
    except (UnicodeEncodeError, ValueError):
        failures.append("LK1c log row is not ASCII")
    if decide({}, hits, []) is not None or decide({}, hits, [], enforce=frozenset({"LK1c"})) is None:
        failures.append("LK1c must be log-only and deny only when enforced")
    # fail open: with no archive and no hbacli under the project dir, the live path is silent
    count += 1
    saved = os.environ.get("CLAUDE_PROJECT_DIR")
    with tempfile.TemporaryDirectory(prefix="lk1_selftest_") as tmp:
        os.environ["CLAUDE_PROJECT_DIR"] = tmp
        lang_keys._memo.clear()
        if evaluate_tool(as_event(PATH, call("chat.missing")), offline=True):
            failures.append("LK1 fired with no lang.json to read; it must fail open")
    if saved is None:
        os.environ.pop("CLAUDE_PROJECT_DIR", None)
    else:
        os.environ["CLAUDE_PROJECT_DIR"] = saved
    lang_keys._memo.clear()
    # hostile: a very large file of unclosed calls stays fast
    count += 1
    big = 'auto s = lang::get("chat.missing" + \n' * TIMING_LINES
    t0 = time.perf_counter()
    evaluate_tool(as_event(PATH, big), offline=True, keys=KEYS)
    if time.perf_counter() - t0 > TIMING_SECONDS:
        failures.append("LK1 took too long on %d unclosed calls" % TIMING_LINES)
    return count, failures
