"""P2h, P2m, P2p, P2o - popups sit dead centre of the whole window (user rule 2026-10-05, RULES.md sect. 30, ui-kit.md sect. 14).

User, 2026-10-05: "all popup/alert dialogs should sit in the exact center of the width and height of the window,
regardless of UI content unless with reason". What a write to src/client shows is HOW a popup gets placed. The client
landed (2026-10-05) a dialog_manager that keeps every popup on the window centre (`dialog::is_popup()`, true for the
modal tier, an override for a normal-tier alert; `dialog::center_in_window(ctx)`), so a popup needs no placement code
at all. Where a popup really lands on screen is a runtime fact (a bridge check); this rule watches the ways code can
still defeat the manager.

Popup-shaped file: P1's classifier (E1-E4, `p1_popup_buttons.popup_evidence`, reused so the two rules agree on what
a popup is) OR a stem in EXTRA_POPUP_STEMS (the message overlay, which P1 stopped seeing once it grew a button).

P2h: a `center_in(<w>, <h>)` call in a popup file whose arguments name a VIEW height (VIEW_HEIGHT_TOKENS: the 480 view
  above the HUD, not the window), or `<popup>->center_in(...)` on a popup this file made. Not reported when it goes
  through APPROVED_HELPER. The ctor placeholder `center_in(dialog_classic_view_width, ...)` is quiet while something
  else centres the popup (an APPROVED_HELPER call in the file, or the manager: a modal-tier popup, or an `is_popup()`
  override of true in the header); with nothing else it is the only placement, so it is reported.
P2m: hand-rolled centring math in a popup file against a view constant, `(ui_view_height - panel_height) / 2` or
  `dialog_view_height / 2`, instead of the helper.
P2p: a normal-tier forced-choice popup (P1's E4 shape) whose header does not override `is_popup()` to true: the manager
  only centres what says it is a popup, so this one would be left wherever it was placed. Needs the sibling header on
  disk; with none, quiet.
P2o: a class that overrides `is_popup()` to false - opting a window out of the manager's centring. The rule allows an
  exception "with reason", so the reason is the waiver comment.

Reports only what the write changes (a new file, or a touched line). P2h/P2m/P2p need the whole .cpp (an Edit snippet is
quiet); P2o is judged on any changed line of a .h or .cpp. Waiver: a real `// centre-ok: <why>` comment (hooklib/waiver.py:
a reason, not inside a string) on the line or in the unbroken run of up to waiver.WAIVER_COMMENT_LINES comment lines above it.
Log-only: never in ENFORCE."""
import re
import time

from hooklib.cpp_source import build_source, strip_code
from hooklib.fixtures import C
from hooklib.output import SAMPLE_MAX, excerpt
from hooklib.policy import ENFORCE, MODE
from hooklib import waiver
from rules.write import p1_popup_buttons

# The shared window-centring helper on `dialog` (landed 2026-10-05 as `void center_in_window(screen_context& ctx)`).
# The one place the PM changes if the client renames it.
APPROVED_HELPER = "center_in_window"
# The virtual the manager asks, "is this a popup": true keeps the window on the window centre.
MANAGER_FLAG = "is_popup"

# Names that mean "the 480-tall view above the HUD / the 640 classic view", not the whole window.
VIEW_HEIGHT_TOKENS = ("dialog_view_height", "ui_view_height", "480")
VIEW_WIDTH_TOKENS = ("dialog_classic_view_width", "ui_view_width", "640")
PLACEHOLDER_WIDTH = "dialog_classic_view_width"  # the ctor placeholder width (dialog.h)
# Popups the shared classifier does not see: whole-file stems (overlay.cpp is the login / account message popup)
EXTRA_POPUP_STEMS = frozenset({"overlay"})
# A class a file spawns and places for itself: `auto confirm = std::make_unique<confirm_dialog>(` then `confirm->center_in(`
POPUP_CLASS_WORDS = "confirm|notification|popup|alert"

CLIENT_PREFIX = "src/client/"
WAIVER = "centre-ok"
TEXT_MAX_CHARS = 1_000_000  # a text past this is skipped, so a hostile file cannot outrun the hook timeout
CALL_LINES = 4  # a center_in call may wrap over this many lines
CALL_CHARS = 400  # and over this much text; a call longer than this is not read
NORMAL_TIER = "dialog_tier::normal"  # P2p reads a ctor that names the normal tier; base-class ctors pass a variable
LINE_MAX_CHARS = 2000  # a longer line is skipped (generated data, a minified blob): the regexes are not linear on it
OVERRIDE_LINES = 4  # an is_popup override may wrap over this many lines (Allman body)

HOW = ("It needs no placement code: the dialog manager keeps every popup on the window centre (is_popup(), true for the "
       "modal tier, an override for a normal-tier alert; " + APPROVED_HELPER + "(ctx) seats a window by hand), "
       "whatever the HUD or open windows do.")
MSG = {
    "P2h": "A popup placed against the view height, not the whole window. Every popup / alert sits in the exact centre "
           "of the window's width AND height (user rule 2026-10-05, ui-kit.md sect. 14 'Popups sit dead centre of the "
           "window'). center_in(..., dialog_view_height) centres in the 480 view above the HUD. " + HOW + " Delete the "
           "call, or route it through " + APPROVED_HELPER + ". A popup with a real reason to sit elsewhere takes a "
           "`// centre-ok: <why>` comment on or just above the placement line.",
    "P2m": "Hand-rolled centring math in a popup against a view constant, e.g. (ui_view_height - panel_height) / 2. A "
           "popup sits in the exact centre of the whole window (user rule 2026-10-05, ui-kit.md sect. 14). " + HOW +
           " Use it instead of re-deriving the centre. A popup with a real reason to sit elsewhere takes a "
           "`// centre-ok: <why>` comment on or just above the line.",
    "P2p": "A normal-tier popup that does not say it is one. The dialog manager keeps a window on the window centre only "
           "when is_popup() is true (modal tier by default); a normal-tier alert (a forced-choice notice that is not "
           "modal) must override `bool is_popup() const override { return true; }` in its header, or it is left "
           "wherever it was placed (user rule 2026-10-05, ui-kit.md sect. 14). A file that is not a popup takes a "
           "`// centre-ok: <why>` comment on or just above the reported line.",
    "P2o": "A window opts out of the popup centring: is_popup() returns false. Popups sit in the exact centre of the "
           "whole window unless there is a reason (user rule 2026-10-05, ui-kit.md sect. 14); state the reason in a "
           "`// centre-ok: <why>` comment on or just above this line, or drop the override.",
}


def _alt(tokens):
    return "|".join(re.escape(t) for t in tokens)


VIEW_HEIGHT = re.compile(r"\b(?:%s)\b" % _alt(VIEW_HEIGHT_TOKENS))
VIEW_ANY = _alt(VIEW_HEIGHT_TOKENS + VIEW_WIDTH_TOKENS)
HALVED_VIEW = re.compile(r"\(\s*(?:%s)\b\s*-[^;]*?\)\s*/\s*2\b|\b(?:%s)\b\s*/\s*2\b" % (VIEW_ANY, VIEW_ANY))
HELPER_CALL = re.compile(r"\b%s\s*\(" % re.escape(APPROVED_HELPER))
CENTER_CALL = re.compile(r"(?P<recv>(?:\b\w+\s*(?:->|\.)\s*)?)\bcenter_in\s*\(")
# `bool is_popup() const [noexcept] override|final [override|final] { return true|false; }`, one line or an Allman body
FLAG_HEAD = r"\b%s\s*\(\s*\)\s*const\s*(?:noexcept\s*)?(?:(?:override|final)\s*){1,2}\{\s*return\s+" % re.escape(MANAGER_FLAG)
IS_POPUP_TRUE = re.compile(FLAG_HEAD + r"true\s*;")
IS_POPUP_FALSE = re.compile(FLAG_HEAD + r"false\s*;")
MADE_POPUP = re.compile(r"\b(?P<name>\w+)\s*=\s*std::make_unique\s*<\s*\w*(?:%s)\w*\s*>" % POPUP_CLASS_WORDS)


def call_args(code, i, start):
    """The argument text of the call whose `(` ends at column `start` of line i (wrapped over CALL_LINES lines), or
    None when it is not closed within the bound."""
    text = code[i][start:] + "".join(" " + code[j] for j in range(i + 1, min(len(code), i + CALL_LINES)))
    depth = 1
    for k, ch in enumerate(text[:CALL_CHARS]):
        if ch == "(":
            depth += 1
        elif ch == ")":
            depth -= 1
            if depth == 0:
                return text[:k]
    return None


def first_arg(args):
    depth = 0
    for k, ch in enumerate(args):
        if ch in "([{":
            depth += 1
        elif ch in ")]}":
            depth -= 1
        elif ch == "," and depth == 0:
            return args[:k].strip()
    return args.strip()


def manager_centred(evidence, header_text):
    """Whether the dialog manager keeps this popup centred: a modal-tier popup (E1 notification base, E2 explicit
    modal tier: is_popup() defaults to true there) or a header that overrides is_popup() to true."""
    if any(why in ("E1", "E2") for _i, why in evidence):
        return True
    return header_opts_in(header_text)


def header_opts_in(header_text):
    """Whether a sibling header (comments stripped, so a commented-out override does not count) overrides is_popup()
    to true. None (no header on disk) is False."""
    if header_text is None:
        return False
    code = "\n".join(line for line in strip_code(header_text)[0] if len(line) <= LINE_MAX_CHARS)
    return IS_POPUP_TRUE.search(code) is not None


def opt_out_lines(src, waivers):
    """[(rule id, line index, excerpt), ...] for P2o: a changed line of a .h/.cpp declaring is_popup() false."""
    out = []
    code = src.code
    for i, line in enumerate(code):
        if (MANAGER_FLAG not in line or not ("override" in line or "final" in line) or len(line) > LINE_MAX_CHARS
                or not src.is_changed(i)):
            continue
        window = " ".join(code[i:i + OVERRIDE_LINES])
        if IS_POPUP_FALSE.search(window) and not waivers.covers(i):
            out.append(("P2o", i, excerpt(src.raw[i])))
    return out


def centre_lines(src, header_text):
    """[(rule id, line index, excerpt), ...]: P2o on any changed line; for a popup-shaped whole .cpp also the
    view-height placements (P2h), hand-rolled centring against a view constant (P2m) and the normal-tier popup that
    does not say it is one (P2p), on changed lines only."""
    waivers = waiver.for_source(src, WAIVER)
    out = opt_out_lines(src, waivers)
    if not (src.is_source and src.whole):
        return out
    code = src.code
    joined = "\n".join(code)
    made = {m.group("name") for m in MADE_POPUP.finditer(joined)}
    evidence = p1_popup_buttons.popup_evidence(src, header_text)
    stem = src.low.rsplit("/", 1)[-1].rsplit(".", 1)[0]
    popup_file = bool(evidence) or stem in EXTRA_POPUP_STEMS
    if not popup_file and not made:
        return out
    centred_by_other = HELPER_CALL.search(joined) is not None or manager_centred(evidence, header_text)
    for i, line in enumerate(code):
        if (len(line) > LINE_MAX_CHARS or not src.is_changed(i) or HELPER_CALL.search(line)
                or waivers.covers(i)):
            continue
        placed = False
        for m in CENTER_CALL.finditer(line):
            recv = m.group("recv").strip()
            name = re.split(r"\s*(?:->|\.)", recv)[0] if recv else ""
            own = not name or name == "this"
            if (own and not popup_file) or (not own and name not in made):
                continue  # a window this file neither is nor made
            args = call_args(code, i, m.end())
            if args is None or not VIEW_HEIGHT.search(args):
                continue
            placed = True
            if own and first_arg(args) == PLACEHOLDER_WIDTH and centred_by_other:
                continue  # the ctor placeholder; something else centres the popup on open
            out.append(("P2h", i, excerpt(src.raw[i])))
        if popup_file and not placed and HALVED_VIEW.search(line):
            out.append(("P2m", i, excerpt(src.raw[i])))
    # P2p: a normal-tier forced-choice popup (E4) whose header never opts into the manager's centring
    if header_text is not None and not header_opts_in(header_text):
        for i, why in evidence:
            if (why == "E4" and src.is_changed(i) and not waivers.covers(i)
                    and NORMAL_TIER in "\n".join(code[i:i + p1_popup_buttons.INIT_WINDOW])):
                out.append(("P2p", i, excerpt(src.raw[i])))
    return out


def sibling_header(path):
    return p1_popup_buttons.sibling_header(path)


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
    by_rule = {}
    for rid, ln, text in centre_lines(src, sibling_header(path)):
        by_rule.setdefault(rid, []).append((ln, text))
    return [(src.rel, rid, found, src.whole) for rid, found in by_rule.items()]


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
LONG_LINE_SECONDS = 0.5  # what one 80 KB line may take (it took 1.2 s before long lines were skipped)
HELPER = APPROVED_HELPER
NOTIFY_CTOR = "x_dialog::x_dialog()\n\t: notification_dialog(dialog_id::x, std::string(lang::get(\"world.title\")))\n{\n}\n"
MODAL_CTOR = "x::x()\n\t: dialog(dialog_id::x, std::string{}, dialog_tier::modal)\n{\n}\n"
PLAIN_CTOR = "x::x()\n\t: dialog(dialog_id::x, std::string{}, dialog_tier::normal)\n{\n}\n"
WRAPS = "void x::render_contents()\n{\n\tbody.wrap_text(m_message, w);\n}\n"
E4_CPP = PLAIN_CTOR + WRAPS  # a normal-tier forced-choice notice (P1's E4 shape) when its header is non-closable
NO_X_HEADER = ("class x : public dialog\n{\n\tbool dismissable() const override { return false; }\n"
               "\tbool can_close() const override { return false; }\n%s};\n")
OPTED_IN = "\tbool is_popup() const override { return true; }\n"
OPTED_OUT = "\tbool is_popup() const override { return false; }\n"
E4_HEADER = NO_X_HEADER % ""
E4_HEADER_POPUP = NO_X_HEADER % OPTED_IN
OVERLAY_PATH = "src/client/overlay.cpp"
CALLER = ("void shop::ask(screen_context& ctx)\n{\n\tauto confirm = std::make_unique<confirm_dialog>(a, b, c);\n"
          "\t%s\n\tspawn(std::move(confirm));\n}\n")
HEADER_PATH = "src/client/x_dialog.h"


def place(call):
    return "void x::on_open(screen_context& ctx)\n{\n\t%s\n}\n" % call


# (rule, path, text, sibling header text or None, must fire)
CASES = [
    # P2h: a popup placed against the view height
    ("P2h", C, NOTIFY_CTOR + place("center_in(ctx.target.ui_width(), dialog_view_height);"), None, True),
    ("P2h", C, NOTIFY_CTOR + place("center_in(ctx.target.ui_width(), ui_view_height);"), None, True),
    ("P2h", C, NOTIFY_CTOR + place("center_in(w, 480);"), None, True),
    ("P2h", C, MODAL_CTOR + place("this->center_in(w, dialog_view_height);"), None, True),
    ("P2h", C, NOTIFY_CTOR + place("center_in(\n\t\tctx.target.ui_width(),\n\t\tdialog_view_height);"), None, True),
    # through the helper: quiet
    ("P2h", C, NOTIFY_CTOR + place(HELPER + "(ctx);"), None, False),
    ("P2h", C, NOTIFY_CTOR + place("center_in(ctx.target.ui_width(), ctx.target.ui_height());"), None, False),
    # the ctor placeholder: quiet while something else centres the popup (the helper, the modal tier, an is_popup header)
    ("P2h", C, E4_CPP + place("center_in(dialog_classic_view_width, dialog_view_height);"), E4_HEADER, True),
    ("P2h", C, E4_CPP + place("center_in(dialog_classic_view_width, dialog_view_height);"), E4_HEADER_POPUP, False),
    ("P2h", C, E4_CPP + place("center_in(dialog_classic_view_width, dialog_view_height);") + place(HELPER + "(ctx);"), E4_HEADER, False),
    ("P2h", C, NOTIFY_CTOR + place("center_in(dialog_classic_view_width, dialog_view_height);"), None, False),
    ("P2h", C, MODAL_CTOR + place("center_in(dialog_classic_view_width, dialog_view_height);"), None, False),
    ("P2h", C, NOTIFY_CTOR + place("center_in(ctx.target.ui_width(), dialog_view_height);"), None, True),
    # not a popup file / not a view height / not placing a window
    ("P2h", C, PLAIN_CTOR + place("center_in(ctx.target.ui_width(), dialog_view_height);"), None, False),
    ("P2h", HEADER_PATH, NOTIFY_CTOR + place("center_in(w, dialog_view_height);"), None, False),
    ("P2h", "src/server/x.cpp", NOTIFY_CTOR + place("center_in(w, dialog_view_height);"), None, False),
    ("P2h", C, NOTIFY_CTOR + place("sheet->center_in(w, dialog_view_height);"), None, False),
    ("P2h", C, NOTIFY_CTOR + "void x::f()\n{\n\tint dialog_view_heightx = 0; // center_in(w, dialog_view_height)\n}\n", None, False),
    ("P2h", C, NOTIFY_CTOR + "void dialog::center_in(int view_width, int view_height)\n{\n\tm_panel.x = (view_width - m_panel.width) / 2;\n}\n", None, False),
    # a popup this file made, placed by the caller (the file itself is not popup-shaped)
    ("P2h", "src/client/shop_dialog.cpp", CALLER % "confirm->center_in(ctx.target.ui_width(), dialog_view_height);", None, True),
    ("P2h", "src/client/shop_dialog.cpp", CALLER % ("confirm->" + HELPER + "(ctx);"), None, False),
    ("P2h", "src/client/shop_dialog.cpp", CALLER.replace("confirm_dialog", "sheet_dialog") % "confirm->center_in(w, dialog_view_height);", None, False),
    ("P2h", "src/client/shop_dialog.cpp", "void f()\n{\n\tcenter_in(w, dialog_view_height);\n}\n", None, False),
    # waiver
    ("P2h", C, NOTIFY_CTOR + place("center_in(w, dialog_view_height); // centre-ok: docked to the action bar"), None, False),
    ("P2h", C, NOTIFY_CTOR + "void x::f()\n{\n\t// centre-ok: sits beside the minimap on purpose\n\tcenter_in(w, dialog_view_height);\n}\n", None, False),
    ("P2h", C, NOTIFY_CTOR + "void x::f()\n{\n\t// the notice\n\tcenter_in(w, dialog_view_height);\n}\n", None, True),
    # the stem list: overlay.cpp is a popup P1 does not see
    ("P2h", OVERLAY_PATH, place("center_in(w, dialog_view_height);"), None, True),
    ("P2h", "src/client/chat_overlay.cpp", place("center_in(w, dialog_view_height);"), None, False),
    # P2m: hand-rolled centring against a view constant
    ("P2m", C, NOTIFY_CTOR + "rect x::panel_area() const\n{\n\treturn rect{(ui_view_width - panel_width) / 2, (ui_view_height - panel_height) / 2, w, h};\n}\n", None, True),
    ("P2m", OVERLAY_PATH, "rect x::panel_area() const\n{\n\treturn rect{(ui_view_width - w) / 2, (ui_view_height - h) / 2, w, h};\n}\n", None, True),
    ("P2m", C, MODAL_CTOR + place("m_panel.y = (dialog_view_height - m_panel.height) / 2;"), None, True),
    ("P2m", C, MODAL_CTOR + place("const int mid = dialog_view_height / 2;"), None, True),
    ("P2m", C, MODAL_CTOR + place("m_panel.x = (480 - m_panel.height) / 2;"), None, True),
    ("P2m", C, MODAL_CTOR + place("m_panel.x = (ctx.target.ui_width() - m_panel.width) / 2;"), None, False),
    ("P2m", C, MODAL_CTOR + place("const int pad = (panel_width - text_w) / 2;"), None, False),
    ("P2m", C, MODAL_CTOR + place("const int top = dialog_view_height - h;"), None, False),
    ("P2m", C, MODAL_CTOR + place("m_panel.y = (dialog_view_height - m_panel.height) / 2; // centre-ok: a ticker"), None, False),
    ("P2m", C, MODAL_CTOR + place("m_panel.y = (dialog_view_height - m_panel.height) / 2; // " + HELPER + "(ctx)"), None, True),
    ("P2m", C, MODAL_CTOR + place(HELPER + "(ctx, (dialog_view_height - h) / 2);"), None, False),
    ("P2m", C, PLAIN_CTOR + place("m_panel.y = (dialog_view_height - m_panel.height) / 2;"), None, False),
    ("P2m", "src/server/x.cpp", MODAL_CTOR + place("m_panel.y = (dialog_view_height - h) / 2;"), None, False),
    # P2p: a normal-tier forced-choice popup that does not opt into the manager's centring
    ("P2p", C, E4_CPP, E4_HEADER, True),
    ("P2p", C, E4_CPP, E4_HEADER_POPUP, False),
    ("P2p", C, E4_CPP, None, False),
    ("P2p", C, PLAIN_CTOR + "void x::render_contents()\n{\n\tdraw_minimap(target);\n}\n", E4_HEADER, False),
    ("P2p", C, E4_CPP, E4_HEADER.replace("dismissable() const override { return false; }", ""), False),
    ("P2p", C, NOTIFY_CTOR, E4_HEADER, False),
    ("P2p", C, MODAL_CTOR, E4_HEADER, False),
    ("P2p", C, "x::x()\n\t// centre-ok: a docked HUD notice\n\t: dialog(dialog_id::x, std::string{}, dialog_tier::normal)\n{\n}\n" + WRAPS, E4_HEADER, False),
    ("P2p", "src/server/x.cpp", E4_CPP, E4_HEADER, False),
    ("P2p", C, "x::x(dialog_id id, dialog_tier tier)\n\t: dialog(id, std::string{}, tier)\n{\n}\n" + WRAPS, E4_HEADER, False),
    # P2o: a window opts out of the popup centring (judged on a .cpp and on a header)
    ("P2o", HEADER_PATH, "class x\n{\n" + OPTED_OUT + "};\n", None, True),
    ("P2o", C, "class x\n{\n" + OPTED_OUT + "};\n", None, True),
    ("P2o", HEADER_PATH, "class x\n{\n\t[[nodiscard]] bool is_popup() const override\n\t{\n\t\treturn false;\n\t}\n};\n", None, True),
    ("P2o", HEADER_PATH, "class x\n{\n" + OPTED_IN + "};\n", None, False),
    ("P2o", HEADER_PATH, "class x\n{\n\t[[nodiscard]] virtual bool is_popup() const { return m_tier == dialog_tier::modal; }\n};\n", None, False),
    ("P2o", HEADER_PATH, "class x\n{\n\tbool is_popup() const override { return false; } // centre-ok: a movable tool window\n};\n", None, False),
    ("P2o", HEADER_PATH, "class x\n{\n\t// centre-ok: a movable tool window\n\tbool is_popup() const override { return false; }\n};\n", None, False),
    ("P2o", HEADER_PATH, "class x\n{\n\t// is_popup() const override { return false; } was here\n};\n", None, False),
    ("P2o", "src/server/x.h", "class x\n{\n" + OPTED_OUT + "};\n", None, False),
    # review fixes: a waiver needs a reason after the colon, on a real `//` comment, directly above or on the line
    ("P2h", C, NOTIFY_CTOR + place("center_in(w, dialog_view_height); // centre-ok:"), None, True),
    ("P2h", C, NOTIFY_CTOR + place("center_in(w, dialog_view_height); // centre-ok:    "), None, True),
    ("P2h", C, NOTIFY_CTOR + place("const char* s = \"// centre-ok: why\"; center_in(w, dialog_view_height);"), None, True),
    ("P2h", C, NOTIFY_CTOR + "void x::f()\n{\n\t// centre-ok:\n\tcenter_in(w, dialog_view_height);\n}\n", None, True),
    ("P2h", C, NOTIFY_CTOR + "void x::f()\n{\n\t// centre-ok: docked\n\tint a = 0;\n\tcenter_in(w, dialog_view_height);\n}\n", None, True),
    ("P2h", C, NOTIFY_CTOR + "void x::f()\n{\n\t// centre-ok: docked\n\n\tcenter_in(w, dialog_view_height);\n}\n", None, True),
    ("P2h", C, NOTIFY_CTOR + "void x::f()\n{\n\t// centre-ok: docked\n\t// by design\n\tcenter_in(w, dialog_view_height);\n}\n", None, False),
    ("P2h", C, NOTIFY_CTOR + place("center_in(w, dialog_view_height); // centre-ok:docked"), None, False),
    ("P2h", C, NOTIFY_CTOR + "void x::f()\n{\n\t// centre-ok: too far up\n\t// a\n\t// b\n\t// c\n\tcenter_in(w, dialog_view_height);\n}\n", None, True),
    ("P2o", HEADER_PATH, "class x\n{\n\tbool is_popup() const override { return false; } // centre-ok:\n};\n", None, True),
    ("P2o", HEADER_PATH, "class x\n{\n\t// centre-ok: a tool window\n\tint a = 0;\n" + OPTED_OUT + "};\n", None, True),
    ("P2p", C, "x::x()\n\t// centre-ok: a docked notice\n\tint a = 0;\n\t: dialog(dialog_id::x, std::string{}, dialog_tier::normal)\n{\n}\n" + WRAPS, E4_HEADER, True),
    # is_popup spellings: noexcept and final, and a commented-out override does not count as opting in
    ("P2p", C, E4_CPP, NO_X_HEADER % "\tbool is_popup() const noexcept override { return true; }\n", False),
    ("P2p", C, E4_CPP, NO_X_HEADER % "\tbool is_popup() const override final { return true; }\n", False),
    ("P2p", C, E4_CPP, NO_X_HEADER % "\tbool is_popup() const final { return true; }\n", False),
    ("P2p", C, E4_CPP, NO_X_HEADER % "\t// bool is_popup() const override { return true; }\n", True),
    ("P2p", C, E4_CPP, NO_X_HEADER % "\t/* bool is_popup() const override { return true; } */\n", True),
    ("P2p", C, E4_CPP, NO_X_HEADER % "\tbool is_popup() const override { return false; }\n", True),
    ("P2o", HEADER_PATH, "class x\n{\n\tbool is_popup() const noexcept override { return false; }\n};\n", None, True),
    ("P2o", HEADER_PATH, "class x\n{\n\tbool is_popup() const final { return false; }\n};\n", None, True),
    ("P2o", HEADER_PATH, "class x\n{\n\tbool is_popup() const override final { return false; }\n};\n", None, True),
    ("P2o", HEADER_PATH, "class x\n{\n\tbool is_popup() const noexcept final { return true; }\n};\n", None, False),
    # a line past LINE_MAX_CHARS is skipped
    ("P2h", C, NOTIFY_CTOR + place("int pad = " + "0 + " * 600 + "0; center_in(w, dialog_view_height);"), None, False),
    # shared waiver parser (hooklib/waiver.py): a real comment token, the marker leading the comment
    ("P2h", C, NOTIFY_CTOR + "void x::f()\n{\n\tconst char* s = R\"(\n// centre-ok: why\n)\"; center_in(w, dialog_view_height);\n}\n", None, True),
    ("P2h", C, NOTIFY_CTOR + "void x::f()\n{\n\tconst char* s = R\"(\nplain\n)\"; center_in(w, dialog_view_height); // centre-ok: docked\n}\n", None, False),
    ("P2h", C, NOTIFY_CTOR + "void x::f()\n{\n\t// not centre-ok: docked\n\tcenter_in(w, dialog_view_height);\n}\n", None, True),
    ("P2h", C, NOTIFY_CTOR + place("center_in(w, dialog_view_height); // not centre-ok: docked"), None, True),
    ("P2h", C, NOTIFY_CTOR + place("center_in(w, dialog_view_height); /// centre-ok: docked"), None, True),
    ("P2h", C, NOTIFY_CTOR + "void x::f()\n{\n\t/* centre-ok: docked */\n\tcenter_in(w, dialog_view_height);\n}\n", None, True),
    ("P2h", C, NOTIFY_CTOR + "void x::f()\n{\n\t/* a\n\t// centre-ok: docked\n\t*/ center_in(w, dialog_view_height);\n}\n", None, True),
    ("P2h", C, NOTIFY_CTOR + "void x::f()\n{\n\t//centre-ok: docked\n\tcenter_in(w, dialog_view_height);\n}\n", None, False),
    ("P2h", C, NOTIFY_CTOR + "void x::f()\n{\n\t//   centre-ok:   docked\n\tcenter_in(w, dialog_view_height);\n}\n", None, False),
    # a line that is only comment tokens is a comment line: `/* x */ // centre-ok: why` waives, a block-comment line keeps the run
    ("P2h", C, NOTIFY_CTOR + "void x::f()\n{\n\t/* x */ // centre-ok: docked\n\tcenter_in(w, dialog_view_height);\n}\n", None, False),
    ("P2h", C, NOTIFY_CTOR + "void x::f()\n{\n\t/* x */ // centre-ok:\n\tcenter_in(w, dialog_view_height);\n}\n", None, True),
    ("P2h", C, NOTIFY_CTOR + "void x::f()\n{\n\t// centre-ok: docked\n\t/* by design */\n\tcenter_in(w, dialog_view_height);\n}\n", None, False),
    ("P2h", C, NOTIFY_CTOR + "void x::f()\n{\n\t// centre-ok: docked\n\tint a = 0; /* x */\n\tcenter_in(w, dialog_view_height);\n}\n", None, True),
]


def as_event(path, text):
    return {"tool_name": "Write", "tool_input": {"file_path": path, "content": text}}


def judge(path, text, header=None):
    """The rule ids a whole-file Write of `text` hits, with `header` standing in for the sibling header."""
    from hooklib.cpp_source import Source, repo_rel
    rel = repo_rel(path)
    if rel is None or not rel.lower().startswith(CLIENT_PREFIX):
        return set()
    return {rid for rid, _ln, _t in centre_lines(Source(text, rel, None, True, "Write"), header)}


def run_self_test():
    """(case count, [failure, ...]): the table, the Edit paths (snippet, touched line, untouched line, a header on
    disk), the log line, the deny path, hostile inputs."""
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
            failures.append("%s must %s: %s %r" % (rid, "fire" if want else "not fire", path, text[-80:]))
    # the real entry: a Windows path, a Read, an Edit snippet (P2h is quiet, P2o is line-local so it still fires)
    count += 4
    bad = NOTIFY_CTOR + place("center_in(w, dialog_view_height);")
    if not any(r == "P2h" for _rel, r, _f, _w in evaluate_tool(as_event("C:\\r\\Helbreath\\src\\client\\x_dialog.cpp", bad), offline=True)):
        failures.append("P2h must fire through evaluate_tool on a Windows path")
    if evaluate_tool({"tool_name": "Read", "tool_input": {"file_path": "src/client/x.cpp"}}):
        failures.append("evaluate_tool judged a Read")
    snippet = {"tool_name": "Edit", "tool_input": {"file_path": "src/client/x_dialog.cpp", "old_string": "a", "new_string": bad}}
    if evaluate_tool(snippet, offline=True):
        failures.append("an Edit snippet (not the whole file) must stay quiet for P2h")
    opt = {"tool_name": "Edit", "tool_input": {"file_path": "src/client/x_dialog.h", "old_string": "a", "new_string": OPTED_OUT}}
    if not any(r == "P2o" for _rel, r, _f, _w in evaluate_tool(opt, offline=True)):
        failures.append("P2o must fire on an Edit snippet")
    # on disk: only changed lines count, and the sibling header steers P2p
    count += 5
    with tempfile.TemporaryDirectory(prefix="p2_selftest_") as tmp:
        client = os.path.join(tmp, "src", "client")
        os.makedirs(client)
        cpp_path = os.path.join(client, "x_dialog.cpp")
        h_path = os.path.join(client, "x_dialog.h")
        with open(cpp_path, "w", encoding="ascii", newline="") as fh:
            fh.write(bad + "int untouched = 0;\n")
        quiet = {"tool_name": "Edit", "tool_input": {"file_path": cpp_path, "old_string": "int untouched = 0;", "new_string": "int untouched = 1;"}}
        if evaluate_tool(quiet):
            failures.append("P2h fired on an edit that did not touch the placement line")
        touched = {"tool_name": "Edit", "tool_input": {"file_path": cpp_path, "old_string": "center_in(w, ", "new_string": "center_in(ctx.w, "}}
        if not any(r == "P2h" for _rel, r, _f, _w in evaluate_tool(touched)):
            failures.append("P2h did not fire on an edit of the placement line")
        fixed = {"tool_name": "Edit", "tool_input": {"file_path": cpp_path, "old_string": "center_in(w, dialog_view_height);", "new_string": HELPER + "(ctx);"}}
        if evaluate_tool(fixed):
            failures.append("P2h fired on the edit that fixes the placement")
        with open(h_path, "w", encoding="ascii", newline="") as fh:
            fh.write(E4_HEADER)
        if not any(r == "P2p" for _rel, r, _f, _w in evaluate_tool(as_event(cpp_path, E4_CPP))):
            failures.append("P2p did not read the sibling header from disk")
        with open(h_path, "w", encoding="ascii", newline="") as fh:
            fh.write(E4_HEADER_POPUP)
        if any(r == "P2p" for _rel, r, _f, _w in evaluate_tool(as_event(cpp_path, E4_CPP))):
            failures.append("P2p fired although the header opts in")
    # the log line and the deny path: log-only ids never deny, an ENFORCE id would
    count += 5
    hits = evaluate_tool(as_event("src/client/x_dialog.cpp", bad), offline=True)
    rows = log_rows({"tool_name": "Write"}, hits, [], 1)
    if not rows or rows[0]["rule"] != "P2h" or rows[0]["mode"] != MODE or not rows[0]["sample"]:
        failures.append("log_rows did not record a log-only P2h row")
    else:
        try:
            json.dumps(rows, ensure_ascii=True).encode("ascii")
        except UnicodeEncodeError:
            failures.append("log row is not ASCII")
    if decide({"tool_name": "Write"}, hits, []) is not None:
        failures.append("a log-only P2h denied")
    if ENFORCE & set(MSG):
        failures.append("a P2 id is in the real ENFORCE set")
    reason = ((decide({"tool_name": "Write"}, hits, [], enforce=frozenset({"P2h"})) or {})
              .get("hookSpecificOutput") or {}).get("permissionDecisionReason", "")
    if "P2h" not in reason:
        failures.append("an enforced P2h did not deny")
    # hostile: a huge no-popup file is fast, an over-cap file is skipped, an unclosed call is not read, many calls are linear
    count += 6
    began = time.perf_counter()
    judge(C, NOTIFY_CTOR + "int x = " + "center_in(w, (dialog_view_height - " * 2000 + "0;\n")
    if time.perf_counter() - began > LONG_LINE_SECONDS:
        failures.append("one 80 KB line took over %.1f s" % LONG_LINE_SECONDS)
    began = time.perf_counter()
    judge(C, "int a = 0;\n" * 100_000)
    if time.perf_counter() - began > 2.0:
        failures.append("a 100k-line file took over 2 s")
    if evaluate_tool(as_event("src/client/x.cpp", bad + "// " + "x" * (TEXT_MAX_CHARS + 1) + "\n"), offline=True):
        failures.append("an over-cap file was judged")
    if "P2h" in judge(C, NOTIFY_CTOR + "void f()\n{\n\tcenter_in(" + "(" * 500 + "dialog_view_height\n"):
        failures.append("an unclosed call was reported")
    big = NOTIFY_CTOR + "void f()\n{\n" + "\tcenter_in(w, dialog_view_height);\n" * 20_000 + "}\n"
    began = time.perf_counter()
    hit = "P2h" in judge(C, big)
    if time.perf_counter() - began > 2.0:
        failures.append("20k placements took over 2 s")
    if not hit:
        failures.append("20k placements were not reported")
    flags = "class x\n{\n" + "\tbool is_popup() const override\n" * 20_000 + "};\n"
    began = time.perf_counter()
    judge(HEADER_PATH, flags)
    if time.perf_counter() - began > 2.0:
        failures.append("20k is_popup lines took over 2 s")
    return count, failures
