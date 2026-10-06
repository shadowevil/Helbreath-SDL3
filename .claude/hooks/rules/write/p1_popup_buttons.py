"""P1d, P1k - every popup has a button (user rule 2026-10-03, RULES.md sect. 29, ui-kit.md sect. 14).

Only the structural slice of the rule is checkable from a write to src/client. The prompt text lives in
lang.json inside general.hba, so a hook cannot read it; what it can see is the popup class, the dismissal
code and the names of localization keys.

P1d: a .cpp under src/client that builds a popup and has no kit-button draw call anywhere in the file.
  A popup is any one of (E1-E4, the first match names the line reported):
    E1  its constructor initialises the notification_dialog base (the modal, no-X base)
    E2  a dialog / closable_dialog / conditional_close_dialog constructor passes dialog_tier::modal
    E3  it dismisses on Esc/Enter or any click with no hit-tested control (no `.contains(` in the file)
    E4  its header (read from disk) makes it non-closable AND non-dismissable, and it wraps a message
P1k: a changed line that fetches a localization key naming a keystroke prompt (continue_hint, press_any, press_esc, esc_to, click_to_continue, any_key).

A rule reports only what the write changes, like the C++ rules: a new file, a write that removes the last
button call, or a write that touches the reported line. Whole files only (an Edit snippet is quiet).
Waiver: a real `// popup-ok: <why>` comment (hooklib/waiver.py: a reason, not inside a string) on the reported line or in the
unbroken run of up to waiver.WAIVER_COMMENT_LINES comment lines above it (for a file the
heuristics take for a popup and is not one). A busy / waiting popup is NOT waivable: the 2026-10-03 clause
"Waiting popups get their Cancel late" gives it a Cancel after one shared delay, so it needs a button call too.
The delay itself, its single shared constant and the Cancel's return screen are not visible to a write hook.
Log-only: never in ENFORCE."""
import re
import time

from hooklib.cpp_source import build_source, read_file
from hooklib.fixtures import C
from hooklib.output import SAMPLE_MAX, excerpt
from hooklib.policy import ENFORCE, MODE
from hooklib import waiver

MSG = {
    "P1d": "A popup with no button. Every popup carries at least one clickable kit button (draw_kit_button); "
           "a press-Esc or click-anywhere prompt is never the only way out (user rule 2026-10-03, ui-kit.md "
           "sect. 14 'Every popup has a button'). Add an OK / Confirm / Cancel button, keep Esc as the keyboard "
           "twin of the dismiss button, and bold the label of the action the popup asks for. A disconnect or "
           "login-failure notice gets a button beside the Esc key. A busy / waiting popup gets a Cancel too, shown "
           "only after one shared named delay (ui-kit.md sect. 14 'Waiting popups get their Cancel late'). A "
           "file that is not a popup takes a `// popup-ok: <why>` comment on or just above the reported line.",
    "P1k": "A localization key that names a keystroke prompt (continue_hint / press_esc / esc_to ...). A popup never tells the "
           "user to press Esc as its only way out (user rule 2026-10-03, ui-kit.md sect. 14): check the popup "
           "draws a kit button and name the key for the button, not the keystroke. The prompt text itself lives "
           "in lang.json inside general.hba, which a write hook cannot read; this only sees the key name. A "
           "deliberate keyboard hint next to a button takes a `// popup-ok: <why>` comment.",
}

CLIENT_PREFIX = "src/client/"
WAIVER = "popup-ok"
TEXT_MAX_CHARS = 1_000_000  # a text past this is skipped, so a hostile file cannot outrun the hook timeout
INIT_WINDOW = 3  # lines of a constructor initializer read for dialog_tier::modal

BUTTON_CALL = re.compile(r"\bdraw_\w*button\w*\s*\(")
INIT_BASE = re.compile(r"(?:^|\))\s*:\s*(?P<base>\w*dialog\w*)\s*\(")
PLAIN_BASES = frozenset({"dialog", "closable_dialog", "conditional_close_dialog"})
ESC_COMPARE = re.compile(r"\bkey\s*==\s*key_code::escape\b")
ENTER_COMPARE = re.compile(r"\bkey\s*==\s*key_code::enter\b")
CLICK_EVENT = re.compile(r"\bmouse_button_down\b")
HIT_TEST = re.compile(r"\.contains\s*\(")
NO_CLOSE = re.compile(r"\bcan_close\s*\(\s*\)\s*const\s*override\s*\{\s*return\s+false\s*;")
NO_DISMISS = re.compile(r"\bdismissable\s*\(\s*\)\s*const\s*override\s*\{\s*return\s+false\s*;")
WRAPS_MESSAGE = re.compile(r"\bwrap_text\s*\(")
LANG_GET = re.compile(r"\blang::get\s*\(\s*\"(?P<key>[\w.]+)\"")
# keystroke-PROMPT shapes only: a bare esc/escape or a click_/press_/tap_ prefix is a keybinding or setting label
PROMPT_KEY = re.compile(r"continue_hint|dismiss_hint|click_to_continue|(?:^|_)press_(?:any|esc)|"
                        r"(?:^|_)esc(?:ape)?_(?:to|hint)|(?:^|_)any_key")


def popup_evidence(src, header_text):
    """[(line index, why), ...] for the popup(s) this whole .cpp builds; [] when it builds none."""
    code = src.code
    joined = "\n".join(code)
    # E4's two file-level facts, computed once (not per constructor line: that was quadratic)
    no_x_header = header_text is not None and NO_CLOSE.search(header_text) and NO_DISMISS.search(header_text)
    e4_file = bool(no_x_header) and WRAPS_MESSAGE.search(joined) is not None
    out = []
    for i, line in enumerate(code):
        m = INIT_BASE.search(line)
        if not m:
            continue
        base = m.group("base")
        if base == "notification_dialog":
            out.append((i, "E1"))
        elif base in PLAIN_BASES and "dialog_tier::modal" in "\n".join(code[i:i + INIT_WINDOW]):
            out.append((i, "E2"))
        elif base in PLAIN_BASES and e4_file:
            out.append((i, "E4"))
    esc_lines = [i for i, c in enumerate(code) if ESC_COMPARE.search(c)]
    if esc_lines and ENTER_COMPARE.search(joined) and CLICK_EVENT.search(joined) and not HIT_TEST.search(joined):
        out.append((esc_lines[0], "E3"))
    return out


def popup_lines(src, header_text, old_text):
    """[(line index, excerpt), ...] for P1d: a popup built here with no button call in the file, reported when
    the write creates the file, removes the last button call, or touches the reported line."""
    if not (src.is_source and src.whole) or BUTTON_CALL.search("\n".join(src.code)):
        return []
    evidence = popup_evidence(src, header_text)
    if not evidence:
        return []
    lost_button = old_text is not None and BUTTON_CALL.search(old_text) is not None
    out = []
    for i, _why in evidence:
        if (lost_button or src.is_changed(i)) and not waiver.for_source(src, WAIVER).covers(i):
            out.append((i, excerpt(src.raw[i])))
    return out


def prompt_key_lines(src):
    """[(line index, excerpt), ...] for P1k: changed lines fetching a keystroke-prompt localization key."""
    out = []
    for i, code in enumerate(src.code):
        if not src.is_changed(i) or "lang::get" not in code:
            continue
        m = LANG_GET.search(src.raw[i])
        if m and PROMPT_KEY.search(m.group("key").rsplit(".", 1)[-1]) and not waiver.for_source(src, WAIVER).covers(i):
            out.append((i, excerpt(src.raw[i])))
    return out


def sibling_header(path):
    """The text of the header next to a .cpp path, or None."""
    low = path.lower()
    if not low.endswith(".cpp"):
        return None
    return read_file(path[:-4] + ".h")


def evaluate_tool(event, offline=False):
    """[(rel, rule id, [(line index, excerpt), ...], whole), ...] for a Write/Edit/MultiEdit of src/client C++."""
    tool = event.get("tool_name") or ""
    ti = event.get("tool_input")
    if tool not in ("Write", "Edit", "MultiEdit") or not isinstance(ti, dict):
        return []
    path = ti.get("file_path")
    if not isinstance(path, str) or CLIENT_PREFIX not in path.replace("\\", "/").lower():
        return []
    if not (path.lower().endswith(".cpp") or path.lower().endswith(".h")):
        return []
    src = build_source(tool, ti, offline)
    if src is None or not src.rel.lower().startswith(CLIENT_PREFIX) or len(src.text) > TEXT_MAX_CHARS:
        return []
    hits = []
    if src.is_source:
        old = None if offline else read_file(path)
        found = popup_lines(src, sibling_header(path), old)
        if found:
            hits.append((src.rel, "P1d", found, src.whole))
    found = prompt_key_lines(src)
    if found:
        hits.append((src.rel, "P1k", found, src.whole))
    return hits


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
E4_REPEAT_CONSTRUCTORS = 8000  # the repro size that took 32 s before the file-level facts were hoisted
E4_REPEAT_SECONDS = 1.0  # what that file may take now; the hook timeout is 10 s
HEADER = "src/client/x_dialog.h"
NO_X_HEADER = ("class x_dialog : public dialog\n{\n\tbool dismissable() const override { return false; }\n"
               "\tbool can_close() const override { return false; }\n};\n")
BUTTON = "\tdraw_kit_button(target, buttons, font, rect, lang::get(\"world.ok\"), id, hover, false);\n"
NOTIFY_CTOR = ("x_dialog::x_dialog()\n\t: notification_dialog(dialog_id::x, std::string(lang::get(\"world.title\")))\n{\n}\n")
DISMISS_ANY = ("bool x_overlay::handle_event(const event& incoming)\n{\n"
               "\tconst bool done = incoming.type == event_type::mouse_button_down ||\n"
               "\t\t(incoming.key == key_code::enter || incoming.key == key_code::escape);\n\treturn done;\n}\n")

# (rule, path, text, header text for the sibling or None, must fire)
CASES = [
    # P1d E1: a notification_dialog with and without a button
    ("P1d", C, NOTIFY_CTOR + "void x_dialog::render_contents()\n{\n\tbody.draw_text_centered(a);\n}\n", None, True),
    ("P1d", C, NOTIFY_CTOR + "void x_dialog::render_contents()\n{\n" + BUTTON + "}\n", None, False),
    # E2: a plain dialog on the modal tier
    ("P1d", C, "x::x()\n\t: dialog(dialog_id::x, std::string{}, dialog_tier::modal)\n{\n}\n", None, True),
    ("P1d", C, "x::x()\n\t: dialog(dialog_id::x, std::string{}, dialog_tier::normal)\n{\n}\n", None, False),
    ("P1d", C, "x::x()\n\t: closable_dialog(id, std::string{},\n\t\t  dialog_tier::modal)\n{\n}\n", None, True),
    # E3: Esc / Enter / any click dismisses, nothing hit-tested
    ("P1d", C, DISMISS_ANY, None, True),
    ("P1d", C, DISMISS_ANY + "bool a = m_ok.contains(x, y);\n", None, False),
    ("P1d", C, DISMISS_ANY + BUTTON, None, False),
    ("P1d", C, "key_code map_key(int k)\n{\n\tcase 27: return key_code::escape;\n}\n", None, False),
    # E4: the header makes it non-closable and non-dismissable and the cpp wraps a message
    ("P1d", C, "x::x()\n\t: dialog(dialog_id::x, std::string{}, dialog_tier::normal)\n{\n}\n"
               "void x::render_contents()\n{\n\tbody.wrap_text(m_message, w);\n}\n", NO_X_HEADER, True),
    ("P1d", C, "x::x()\n\t: dialog(dialog_id::x, std::string{}, dialog_tier::normal)\n{\n}\n"
               "void x::render_contents()\n{\n\tdraw_minimap(target);\n}\n", NO_X_HEADER, False),
    ("P1d", C, "x::x()\n\t: dialog(dialog_id::x, std::string{}, dialog_tier::normal)\n{\n}\n"
               "void x::render_contents()\n{\n\tbody.wrap_text(m_message, w);\n}\n", None, False),
    ("P1d", C, "x::x()\n\t: dialog(dialog_id::x, std::string{}, dialog_tier::normal)\n{\n}\n"
               "void x::render_contents()\n{\n\tbody.wrap_text(m_message, w);\n}\n",
     NO_X_HEADER.replace("dismissable() const override { return false; }", ""), False),
    # a confirm_dialog descendant gets its buttons from the base; a header or a non-client file is not judged
    ("P1d", C, "x::x()\n\t: confirm_dialog(id, t, m, 5.0, a, b)\n{\n}\n", None, False),
    ("P1d", HEADER, "class x : public notification_dialog\n{\n};\n", None, False),
    ("P1d", "src/server/x.cpp", NOTIFY_CTOR, None, False),
    # waiver
    ("P1d", C, "x::x()\n\t// popup-ok: not a popup, a dim veil\n\t: notification_dialog(a, b)\n{\n}\n",
     None, False),
    ("P1d", C, "x::x()\n\t// the notice\n\t: notification_dialog(a, b)\n{\n}\n", None, True),
    # P1k: keystroke-prompt keys
    ("P1k", C, "const auto t = lang::get(\"overlay.continue_hint\");\n", None, True),
    ("P1k", C, "const auto t = lang::get(\"world.press_esc_to_leave\");\n", None, True),
    ("P1k", C, "const auto t = lang::get(\"login.esc_hint\");\n", None, True),
    ("P1k", C, "const auto t = lang::get(\"world.press_any_key\");\n", None, True),
    ("P1k", C, "const auto t = lang::get(\"overlay.click_to_continue\");\n", None, True),
    ("P1k", C, "const auto t = lang::get(\"login.esc_to_cancel\");\n", None, True),
    ("P1k", C, "const auto t = lang::get(\"world.any_key\");\n", None, True),
    # settings and keybinding labels are not prompts
    ("P1k", C, "const auto t = lang::get(\"settings.click_sound\");\n", None, False),
    ("P1k", C, "const auto t = lang::get(\"controls.click_to_move\");\n", None, False),
    ("P1k", C, "const auto t = lang::get(\"controls.press_to_talk\");\n", None, False),
    ("P1k", C, "const auto t = lang::get(\"audio.tap_volume\");\n", None, False),
    ("P1k", C, "const auto t = lang::get(\"key.escape\");\n", None, False),
    ("P1k", C, "const auto t = lang::get(\"spell.escape\");\n", None, False),
    ("P1k", C, "const auto t = lang::get(\"world.desc_to_show\");\n", None, False),
    ("P1k", C, "const auto t = lang::get(\"world.connection_lost_ok\");\n", None, False),
    ("P1k", C, "const auto t = lang::get(\"settings.escalation_note\");\n", None, False),
    ("P1k", C, "const auto t = lang::get(\"world.pressure\");\n", None, False),
    ("P1k", C, "// lang::get(\"overlay.continue_hint\") is gone\nint a = 0;\n", None, False),
    ("P1k", C, "const auto t = lang::get(\"overlay.continue_hint\"); // popup-ok: beside the OK button\n", None, False),
    ("P1k", "src/server/x.cpp", "const auto t = lang::get(\"overlay.continue_hint\");\n", None, False),
    # the shared waiver parser (hooklib/waiver.py, 2026-10-05): a real `//` comment, `popup-ok:` leading, a reason after it
    ("P1d", C, "x::x()\n\t// popup-ok:\n\t: notification_dialog(a, b)\n{\n}\n", None, True),
    ("P1d", C, "x::x()\n\t// popup-ok:    \n\t: notification_dialog(a, b)\n{\n}\n", None, True),
    ("P1d", C, "x::x()\n\t: notification_dialog(a, \"// popup-ok: why\")\n{\n}\n", None, True),
    ("P1d", C, "x::x()\n\t: notification_dialog(a, b) // popup-ok:\n{\n}\n", None, True),
    ("P1d", C, "x::x()\n\t: notification_dialog(a, b) // popup-ok: a dim veil\n{\n}\n", None, False),
    ("P1d", C, "x::x()\n\t//popup-ok: a dim veil\n\t: notification_dialog(a, b)\n{\n}\n", None, False),
    ("P1d", C, "x::x()\n\t// not popup-ok: a dim veil\n\t: notification_dialog(a, b)\n{\n}\n", None, True),
    ("P1d", C, "x::x()\n\t/* popup-ok: a dim veil */\n\t: notification_dialog(a, b)\n{\n}\n", None, True),
    ("P1d", C, "x::x()\n\t// popup-ok: a dim veil\n\t// and nothing more\n\t: notification_dialog(a, b)\n{\n}\n", None, False),
    ("P1d", C, "x::x()\n\t// popup-ok: a dim veil\n\tint a = 0;\n\t: notification_dialog(a, b)\n{\n}\n", None, True),
    ("P1d", C, "x::x()\n\t// popup-ok: a dim veil\n\n\t: notification_dialog(a, b)\n{\n}\n", None, True),
    ("P1d", C, "const char* s = R\"(\n// popup-ok: why\n)\"; x::x() : notification_dialog(a, b)\n{\n}\n", None, True),
    ("P1d", C, "const char* s = R\"(\nplain\n)\"; x::x() : notification_dialog(a, b) // popup-ok: why\n{\n}\n", None, False),
    ("P1k", C, "const auto t = lang::get(\"overlay.continue_hint\"); // popup-ok:\n", None, True),
    ("P1k", C, "const auto t = lang::get(\"overlay.continue_hint\"); // popup-ok:   \n", None, True),
    ("P1k", C, "const auto t = lang::get(\"overlay.continue_hint\"); const char* s = \"// popup-ok: why\";\n", None, True),
    ("P1k", C, "// popup-ok: beside the OK button\nconst auto t = lang::get(\"overlay.continue_hint\");\n", None, False),
    # a line that is only comment tokens is a comment line: `/* x */ // popup-ok: why` waives, a block-comment line keeps the run
    ("P1d", C, "x::x()\n\t/* x */ // popup-ok: a dim veil\n\t: notification_dialog(a, b)\n{\n}\n", None, False),
    ("P1d", C, "x::x()\n\t/* x */ // popup-ok:\n\t: notification_dialog(a, b)\n{\n}\n", None, True),
    ("P1d", C, "x::x()\n\t// popup-ok: a dim veil\n\t/* the veil */\n\t: notification_dialog(a, b)\n{\n}\n", None, False),
    ("P1d", C, "x::x()\n\t// popup-ok: a dim veil\n\t/* the\n\t   veil */\n\t: notification_dialog(a, b)\n{\n}\n", None, False),
    ("P1d", C, "x::x()\n\t// popup-ok: a dim veil\n\tint a = 0; /* x */\n\t: notification_dialog(a, b)\n{\n}\n", None, True),
    ("P1k", C, "/* x */ // popup-ok: beside the button\nconst auto t = lang::get(\"overlay.continue_hint\");\n", None, False),
]


def as_event(path, text):
    return {"tool_name": "Write", "tool_input": {"file_path": path, "content": text}}


def judge(path, text, header):
    """The rule ids a whole-file Write of `text` hits, with `header` standing in for the sibling header."""
    from hooklib.cpp_source import Source, repo_rel
    rel = repo_rel(path)
    if rel is None or not rel.lower().startswith(CLIENT_PREFIX):
        return set()
    src = Source(text, rel, None, True, "Write")
    out = set()
    if src.is_source and popup_lines(src, header, None):
        out.add("P1d")
    if prompt_key_lines(src):
        out.add("P1k")
    return out


def run_self_test():
    """(case count, [failure, ...]): the table, the on-disk path (sibling header, removed button, untouched
    popup), the log line, the deny path, a hostile input."""
    import json
    import os
    import tempfile
    failures = []
    count = len(CASES)
    for rid in MSG:
        if not any(c[0] == rid and c[4] for c in CASES) or not any(c[0] == rid and not c[4] for c in CASES):
            failures.append("%s lacks a must-fire or must-not-fire case" % rid)
    for rid, path, text, header, want in CASES:
        got = rid in judge(path, text, header)
        if got != want:
            failures.append("%s must %s: %s %r" % (rid, "fire" if want else "not fire", path, text[:80]))
    # the real entry: Write through evaluate_tool, offline (no disk read), a Windows path
    count += 3
    ev = as_event("C:\\r\\Helbreath\\src\\client\\x_dialog.cpp", NOTIFY_CTOR)
    if not any(r == "P1d" for _rel, r, _f, _w in evaluate_tool(ev, offline=True)):
        failures.append("P1d must fire through evaluate_tool on a Windows path")
    if evaluate_tool({"tool_name": "Read", "tool_input": {"file_path": "src/client/x.cpp"}}):
        failures.append("evaluate_tool judged a Read")
    snippet = {"tool_name": "Edit", "tool_input": {"file_path": "src/client/x_dialog.cpp", "old_string": "a",
                                                    "new_string": NOTIFY_CTOR}}
    if evaluate_tool(snippet, offline=True):
        failures.append("an Edit snippet (not the whole file) must stay quiet")
    # on disk: the sibling header and the old file steer the verdict
    count += 6
    with tempfile.TemporaryDirectory(prefix="p1_selftest_") as tmp:
        client = os.path.join(tmp, "src", "client")
        os.makedirs(client)
        cpp_path = os.path.join(client, "x_dialog.cpp")
        with open(os.path.join(client, "x_dialog.h"), "w", encoding="ascii", newline="") as fh:
            fh.write(NO_X_HEADER)
        e4 = ("x::x()\n\t: dialog(dialog_id::x, std::string{}, dialog_tier::normal)\n{\n}\n"
              "void x::render_contents()\n{\n\tbody.wrap_text(m_message, w);\n}\n")
        with open(cpp_path, "w", encoding="ascii", newline="") as fh:
            fh.write("int a = 0;\n")
        # a write that turns a plain file into a no-button popup whose header is on disk: E4 fires
        if not any(r == "P1d" for _rel, r, _f, _w in evaluate_tool(as_event(cpp_path, e4))):
            failures.append("P1d E4 did not read the sibling header from disk")
        with open(cpp_path, "w", encoding="ascii", newline="") as fh:
            fh.write(e4)
        # touching an unrelated line of a no-button popup already on disk: quiet (only changed lines count)
        edit = {"tool_name": "Edit", "tool_input": {"file_path": cpp_path, "old_string": "m_message", "new_string": "m_text"}}
        if any(r == "P1d" for _rel, r, _f, _w in evaluate_tool(edit)):
            failures.append("P1d fired on an edit that did not touch the popup's lines")
        # but an Edit that rewrites the reported constructor line fires
        edit2 = {"tool_name": "Edit", "tool_input": {"file_path": cpp_path, "old_string": "std::string{}",
                                                      "new_string": "std::string(a)"}}
        if not any(r == "P1d" for _rel, r, _f, _w in evaluate_tool(edit2)):
            failures.append("P1d did not fire on an edit of the reported constructor line")
        # removing the last button call from a popup that had one fires, wherever the edit lands
        with_button = NOTIFY_CTOR + "void x_dialog::render_contents()\n{\n" + BUTTON + "\tint k = 0;\n}\n"
        with open(cpp_path, "w", encoding="ascii", newline="") as fh:
            fh.write(with_button)
        drop = {"tool_name": "Edit", "tool_input": {"file_path": cpp_path, "old_string": BUTTON, "new_string": ""}}
        if not any(r == "P1d" for _rel, r, _f, _w in evaluate_tool(drop)):
            failures.append("P1d did not fire when the last button call was removed")
        # a popup that keeps its button is quiet when edited
        keep = {"tool_name": "Edit", "tool_input": {"file_path": cpp_path, "old_string": "int k = 0;", "new_string": "int k = 1;"}}
        if any(r == "P1d" for _rel, r, _f, _w in evaluate_tool(keep)):
            failures.append("P1d fired on a popup that still has its button")
        # a missing sibling header is not an error (fails open, no E4)
        os.remove(os.path.join(client, "x_dialog.h"))
        if any(r == "P1d" for _rel, r, _f, _w in evaluate_tool(as_event(cpp_path, e4))):
            failures.append("P1d E4 fired without a header")
    # the log line and the deny path: log-only ids never deny, an ENFORCE id would
    count += 5
    hits = evaluate_tool(as_event("src/client/x_dialog.cpp", NOTIFY_CTOR), offline=True)
    rows = log_rows({"tool_name": "Write"}, hits, [], 1)
    if not rows or rows[0]["rule"] != "P1d" or rows[0]["mode"] != MODE or not rows[0]["sample"]:
        failures.append("log_rows did not record a log-only P1d row")
    else:
        try:
            json.dumps(rows, ensure_ascii=True).encode("ascii")
        except UnicodeEncodeError:
            failures.append("log row is not ASCII")
    if decide({"tool_name": "Write"}, hits, []) is not None:
        failures.append("a log-only P1d denied")
    if "P1d" in ENFORCE or "P1k" in ENFORCE:
        failures.append("P1d/P1k are in the real ENFORCE set")
    verdict = decide({"tool_name": "Write"}, hits, [], enforce=frozenset({"P1d"}))
    reason = ((verdict or {}).get("hookSpecificOutput") or {}).get("permissionDecisionReason", "")
    if "P1d" not in reason:
        failures.append("an enforced P1d did not deny")
    # hostile: a very long run of non-popup lines is judged fast, and a huge file is skipped
    count += 2
    big = "int a = 0;\n" * 100_000
    began = time.perf_counter()
    judge(C, big, None)
    if time.perf_counter() - began > 2.0:
        failures.append("a 100k-line file took over 2 s")
    if evaluate_tool(as_event("src/client/x.cpp", NOTIFY_CTOR + "// " + "x" * (TEXT_MAX_CHARS + 1) + "\n"), offline=True):
        failures.append("an over-cap file was judged")
    # E4 repro: many constructor lines, one wrap_text at the end, a non-closable header. The file-level facts
    # are computed once, so this is linear (it took 32 s at 8,000 constructors when wrap_text was rescanned
    # per constructor line)
    count += 2
    e4_big = "x::x()\n\t: dialog(a, b, c)\n{}\n" * E4_REPEAT_CONSTRUCTORS + "void f()\n{\n\tbody.wrap_text(m, w);\n}\n"
    began = time.perf_counter()
    e4_hit = "P1d" in judge(C, e4_big, NO_X_HEADER)
    took = time.perf_counter() - began
    if took > E4_REPEAT_SECONDS:
        failures.append("E4 over %d constructors took %.1f s (budget %.1f s)"
                        % (E4_REPEAT_CONSTRUCTORS, took, E4_REPEAT_SECONDS))
    if not e4_hit:
        failures.append("E4 did not fire on the many-constructor repro")
    return count, failures
