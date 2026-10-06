"""A1c, A1b, A1d - art scaling is nearest neighbour or a high-sharpness resample (RULES.md sect. 28).
Log-only: never in ENFORCE.

User, 2026-10-03: "no art scaling without using nearest neighbor or a high sharpness upscale/reduction to
ensure quality". Three ids, one per place the filter is chosen:
  A1c  a changed line in src/client that selects plain linear sampling (SDL_SCALEMODE_LINEAR, the SDL2
       linear/best modes, the render-scale-quality hint, a soft stb_image_resize filter; a #define counts, a
       comparison does not), except the world `antialias.. ? LINEAR : PIXELART|NEAREST` selector expression
       and a line with a real `scale-ok: <why>` comment (hooklib/waiver.py) on it or in the comment lines just above
  A1b  a Python/OpenCV resize that NAMES a soft filter (BILINEAR, BOX, HAMMING, cv2 LINEAR or AREA)
  A1d  a Python/OpenCV resize that names no filter at all (Pillow's default depends on version and mode)
Python is judged in a written .py file and in an inline script (`python -c`, `python - <<EOF`) of a shell
command. A script that only makes a screenshot preview (screenshots / .jpg / quality=, and no stage/ or
.hba or bake mention) is not art and is skipped.

    evaluate_tool(event, offline=False)   Write/Edit/MultiEdit -> [(rel, rule id, [(line index, excerpt),
                                          ...], whole), ...]
    evaluate_shell(event)                 Bash/PowerShell -> [(rule id, excerpt), ...]

A rule reports only the lines the write CHANGES, like the C++ rules. Lanczos, nearest and bicubic pass:
bicubic is the open question for the user (RULES.md sect. 28)."""
import re
import time

from hooklib import waiver
from hooklib.cpp_source import apply_edits, build_source, changed_lines, edits_of, read_file
from hooklib.output import SAMPLE_MAX, excerpt
from hooklib.policy import ENFORCE, MODE
from hooklib.py_source import ARGS_MAX_CHARS, call_args, line_of, line_starts, mask_python, split_args
from hooklib.shell import heredoc_openers, shell_tokens, split_top_level

MSG = {
    "A1c": "Plain linear texture scaling in the client. Art scaling is nearest neighbour or a high-sharpness "
           "resample, never plain linear (user rule 2026-10-03, CLAUDE.md code section, ui-kit.md \"How art is "
           "scaled\"): sample with SDL_SCALEMODE_NEAREST / PIXELART, or pre-resample the art with a Lanczos-"
           "class filter and draw it 1:1. The world anti-aliasing setting is the one sanctioned LINEAR; a "
           "deliberate non-art use (a blur pass) takes a `// scale-ok: <why>` comment on or just above the line.",
    "A1b": "Python art resize with a soft filter. Art scaling is nearest neighbour or a high-sharpness "
           "resample, never bilinear/box/hamming (user rule 2026-10-03, CLAUDE.md code section): use "
           "Image.LANCZOS (or NEAREST for pixel art), cv2.INTER_LANCZOS4 / INTER_NEAREST. A deliberate "
           "non-art use takes a `# scale-ok: <why>` comment on or just above the line.",
    "A1d": "Python art resize that names no filter. Pillow's default depends on its version and the image "
           "mode, cv2's is linear - name the filter so the sharpness is a decision (user rule 2026-10-03, "
           "CLAUDE.md code section): Image.LANCZOS, or NEAREST for pixel art. A screenshot preview (.jpg) "
           "is exempt; any other use takes a `# scale-ok: <why>` comment on or just above the line.",
}

SCAN_BUDGET_CHARS = 1_000_000  # argument text a call scan may read in all; past it the rest is skipped (fail open)
TEXT_MAX_CHARS = 1_000_000  # a text past this is skipped, so a hostile file cannot outrun the hook timeout
WAIVER = "scale-ok"
CLIENT_PREFIX = "src/client/"

# ---- C++ (A1c) -------------------------------------------------------------------------------------
LINEAR_USE = re.compile(r"\bSDL_SCALEMODE_LINEAR\b|\bSDL_ScaleMode(?:Linear|Best)\b|\bSDL_HINT_RENDER_SCALE_QUALITY\b"
                        r"|\bSTBIR_FILTER_(?:BOX|TRIANGLE|CUBICBSPLINE)\b")
# The one sanctioned LINEAR: the world anti-aliasing selector, `<..>antialias<..> ? SDL_SCALEMODE_LINEAR :
# SDL_SCALEMODE_PIXELART|NEAREST`, on one line or wrapped over the lines around the LINEAR token.
AA_SELECTOR = re.compile(r"[\w.>:\-]{0,60}(?i:antialias)\w*\s*\?\s*(?P<lin>SDL_SCALEMODE_LINEAR)\s*:\s*"
                         r"SDL_SCALEMODE_(?:PIXELART|NEAREST)\b")
AA_WINDOW = 2  # lines either side of the LINEAR line a wrapped selector may span
AA_LINE_MAX = 400  # characters of each line the selector search reads (a longer line is not a selector)
# a comparison reads a mode (a log label), it does not select one
LINEAR_COMPARE = re.compile(r"[=!]=\s*SDL_SCALEMODE_LINEAR\b|\bSDL_SCALEMODE_LINEAR\s*[=!]=")
DEFINE_LINE = re.compile(r"^\s*#\s*define\b")
CPP_HINT = re.compile(r"SDL_SCALEMODE_LINEAR|SDL_ScaleMode|SDL_HINT_RENDER_SCALE_QUALITY|STBIR_FILTER_")

# ---- Python / OpenCV (A1b, A1d) --------------------------------------------------------------------
PY_CALL = re.compile(r"(?P<cv>\bcv2\.resize)\s*\(|(?P<ops>\bImageOps\.(?:fit|contain|cover|pad))\s*\(|"
                     r"\.(?P<pil>resize|thumbnail)\s*\(")
BAD_FILTERS = frozenset({"BILINEAR", "LINEAR", "LINEAR_EXACT", "BOX", "HAMMING", "INTER_LINEAR",
                         "INTER_LINEAR_EXACT", "INTER_AREA"})
GOOD_FILTERS = frozenset({"NEAREST", "NEAREST_EXACT", "LANCZOS", "ANTIALIAS", "BICUBIC", "INTER_NEAREST",
                          "INTER_NEAREST_EXACT", "INTER_LANCZOS4", "INTER_CUBIC"})
FILTER_TOKEN = re.compile(r"\b(" + "|".join(sorted(BAD_FILTERS | GOOD_FILTERS, key=len, reverse=True)) + r")\b")
# `NAME = Image.X` (a bounded dotted prefix, so one long line cannot make the scan slow)
FILTER_ALIAS = re.compile(r"\b([A-Za-z_]\w*)\s*=(?!=)\s*(?:[A-Za-z_]\w{0,30}\.){0,3}(" + FILTER_TOKEN.pattern[3:-3] + r")\b")
SIZE_LITERAL = re.compile(r"^\d+(?:\.\d*)?$")
RECEIVER = re.compile(r"([A-Za-z_]\w*)\s*$")
RECEIVER_LOOKBACK = 60  # characters before `.resize(` read to name its receiver
NOT_PIL_RECEIVERS = frozenset({"self", "cls"})
SHELL_MAX_CHARS = 300_000  # a shell command past this is skipped: its segmenting is a per-character loop
MANY_HITS_COMMAND_SCRIPTS = 4000  # self-test: inline scripts on one line, each a hit (HB-0353)
MANY_HITS_LIMIT_S = 2.0  # ... which must evaluate inside this (the whole-line excerpt took about 5 s)
PYTHON_COMMAND = re.compile(r"^(?:[\w:./\\-]*[/\\])?(?:python[\d.]*|pythonw|py)(?:\.exe)?$", re.I)
# the integer values of the filter constants: Pillow's Resampling and OpenCV's INTER_*
PIL_INTS = {0: "good", 1: "good", 2: "bad", 3: "good", 4: "bad", 5: "bad"}
CV_INTS = {0: "good", 1: "bad", 2: "good", 3: "bad", 4: "good"}
FILTER_ARG = {"cv": ("interpolation", 5), "ops": ("method", 2), "pil": ("resample", 1)}
PIL_GATE = re.compile(r"\bfrom\s+PIL\b|\bimport\s+PIL\b|\bimport\s+cv2\b|\bImage\.(?:open|fromarray|new)\b|\bImageOps\b")
QUALIFIED = re.compile(r"\b(?:Image|Resampling|cv2|PIL)\.")
PY_HINT = re.compile(r"\.resize\s*\(|\.thumbnail\s*\(|ImageOps\.")
PREVIEW_MARK = re.compile(r"screenshots?\b|\.jpe?g\b|\bquality\s*=|\bcontact\b|\bpreview\b|\breview\b|"
                          r"view[- ]only|annotat|\bImageDraw\b", re.I)
PREVIEW_PATH = re.compile(r"contact|preview|review|annotat|zoom|montage|screenshot|\bview", re.I)
ART_MARK = re.compile(r"\bstage[/\\]|\.hba\b|\bbake|\bassetc\b|\bui_kit\b|UI Assets", re.I)
SHELL_ESCAPED_QUOTE = re.compile(r"\\([\"'])")
SHELL_BACKTICK_QUOTE = re.compile(r"`([\"'])")  # a PowerShell-escaped quote
SHELL_C_QUOTE = re.compile(r"-c\s+([\"'])")  # the quote that opens an inline `python -c` script
# the head of a segment that did not tokenize (a PowerShell escape unbalanced it): a python command word, then its -c
PYTHON_SEGMENT = re.compile(r"\s*(?:[\w:./\\-]*[/\\])?(?:python[\d.]*|pythonw|py)(?:\.exe)?\s(?:[^\"']*?\s)?-c\s", re.I)
EXCLUDED_PY_SEGMENTS = ("/external/", "/working/reference/", "/.backups/", "/node_modules/", "/site-packages/")


class Aliases:
    """The names a text binds to a filter constant (`RS = Image.BILINEAR`), found in one pass the first time a
    call's filter is a bare name and kept for every later call of the same text."""

    def __init__(self, text):
        self.text = text
        self.names = None

    def verdict(self, name):
        """"bad" if any binding of `name` is a soft filter, "good" if all are sharp, else None."""
        if self.names is None:
            self.names = {}
            for m in FILTER_ALIAS.finditer(self.text):
                found = "bad" if m.group(2) in BAD_FILTERS else "good"
                if self.names.get(m.group(1)) != "bad":
                    self.names[m.group(1)] = found
        return self.names.get(name)


def classify(expr, kind, aliases, int_ok=True):
    """"good", "bad" or "unknown" for one filter argument expression. A bare integer is a filter value only
    when `int_ok` (the keyword form, or a call whose size argument is a tuple, so `self.resize(3, 4)` is not
    read as a Pillow resize)."""
    expr = expr.strip()
    tokens = FILTER_TOKEN.findall(expr)
    if tokens:
        return "bad" if any(t in BAD_FILTERS for t in tokens) else "good"
    if re.fullmatch(r"\d+", expr):
        return (CV_INTS if kind == "cv" else PIL_INTS).get(int(expr), "unknown") if int_ok else "unknown"
    if re.fullmatch(r"[A-Za-z_]\w*", expr):
        return aliases.verdict(expr) or "unknown"
    return "unknown"


def plausible_pil_call(text, start, kind, parts, positional):
    """Whether a resize/thumbnail call could be Pillow's (its size argument present and not a bare number, and
    not called on self/cls); cv2 and ImageOps calls are named, so always."""
    if kind != "pil":
        return True
    receiver = RECEIVER.search(text[max(0, start - RECEIVER_LOOKBACK):start])
    if receiver and receiver.group(1) in NOT_PIL_RECEIVERS:
        return False
    size = next((value for key, value in parts if key == "size"), positional[0] if positional else None)
    return size is not None and not SIZE_LITERAL.match(size)


def python_calls(text, raw, changed, gated, lex=None):
    """[(line index, rule id, excerpt), ...] for the resize calls in `text` (comments and strings masked,
    same offsets as `raw`) that sit on a changed line (all lines when `changed` is None). `lex` is the text the
    waiver comments are lexed from (same offsets): the raw text, or an inline script with the shell's outer quotes blanked."""
    starts = line_starts(text)
    raw_lines = raw.split("\n")
    hits = []
    spent = 0
    aliases = Aliases(text)
    waivers = waiver.Waivers(raw if lex is None else lex, "py", WAIVER)
    for m in PY_CALL.finditer(text):
        kind = "cv" if m.group("cv") else "ops" if m.group("ops") else "pil"
        parsed = call_args(text, m.end() - 1)
        if parsed is None:
            spent += ARGS_MAX_CHARS
            if spent > SCAN_BUDGET_CHARS:
                break
            continue
        args, end = parsed
        spent += len(args)
        if spent > SCAN_BUDGET_CHARS:
            break
        first = line_of(starts, m.start())
        last = line_of(starts, end - 1)
        if changed is not None and not any(i in changed for i in range(first, last + 1)):
            continue
        if waivers.covers(first, min(last, len(raw_lines) - 1)):
            continue
        keyword, position = FILTER_ARG[kind]
        parts = split_args(args)
        positional = [value for key, value in parts if key is None]
        if not plausible_pil_call(text, m.start(), kind, parts, positional):
            continue
        expr = None
        int_ok = False
        for key, value in parts:
            if key == keyword:
                expr = value
                int_ok = True  # resample=2 is Pillow's own keyword
        if expr is None and len(positional) > position:
            expr = positional[position]
            size = positional[0 if kind == "pil" else 1] if len(positional) > (0 if kind == "pil" else 1) else ""
            int_ok = size[:1] in ("(", "[")
        if expr is None:
            verdict = "default"
        else:
            verdict = classify(expr, kind, aliases, int_ok)
        if verdict == "bad" and (gated or QUALIFIED.search(expr or "")):
            hits.append((first, "A1b", excerpt(raw_lines[first])))
        elif verdict == "default" and gated:
            hits.append((first, "A1d", excerpt(raw_lines[first])))
    return hits


def is_preview(raw, path=""):
    """A script whose images are previews, not art (screenshots, contact and review sheets): the text or the
    file name says so and the text never names an art destination."""
    return bool(PREVIEW_MARK.search(raw) or PREVIEW_PATH.search(path.rsplit("/", 1)[-1])) and not ART_MARK.search(raw)


def scan_python(raw, changed, strip_strings=True, path="", powershell=False):
    """[(line index, rule id, excerpt), ...] for one Python text. `strip_strings` is False for an inline
    script inside a shell command, where the code itself sits inside the shell's quotes; `powershell` selects that
    shell's quote escapes (backtick, doubled quote) for the waiver lexer."""
    if not PY_HINT.search(raw) or is_preview(raw, path):
        return []
    lex = None
    if strip_strings:
        text = mask_python(raw)
    else:
        text = SHELL_ESCAPED_QUOTE.sub("  ", raw)
        lex = inline_lex_text(raw, powershell)
    gated = bool(PIL_GATE.search(text))
    return python_calls(text, raw, changed, gated, lex)


def outer_quote_close(raw, open_i, powershell):
    """(offset of the quote closing the shell string opened at open_i, offsets of the first quote of each doubled-quote
    pair inside it), or (-1, ...) when it never closes. Bash: backslash escapes inside double quotes. PowerShell: backtick
    escapes, a doubled quote is one quote (inside either kind), and a backslash is tolerated as bash's."""
    q = raw[open_i]
    doubled = []
    i = open_i + 1
    n = len(raw)
    while i < n:
        c = raw[i]
        if q == '"' and (c == "\\" or (powershell and c == "`")):
            i += 2
        elif powershell and c == q and i + 1 < n and raw[i + 1] == q:
            doubled.append(i)
            i += 2
        elif c == q:
            return i, doubled
        else:
            i += 1
    return -1, doubled


def inline_lex_text(raw, powershell):
    """The text the waiver comments of an inline script are lexed from, same offsets as `raw`. The script's own quotes
    must stay quotes (a backslash-escaped, PowerShell backtick-escaped or doubled quote inside the shell string is a
    Python quote, so a marker inside that Python string is not a comment), while the shell quotes that wrap a `-c` script are blanked so the lexer
    does not read the whole script as one string. Only the `-c` of a python command word counts: another command's
    `-c "x"` (`git log -c "x"; python -c "..."`) is left alone."""
    chars = list(raw)
    for m in SHELL_ESCAPED_QUOTE.finditer(raw):
        chars[m.start()] = " "
    if powershell:
        for m in SHELL_BACKTICK_QUOTE.finditer(raw):
            chars[m.start()] = " "
    pos = 0
    for seg in split_top_level(raw):
        start = raw.find(seg, pos) if seg else -1
        if start < 0:
            continue
        pos = start + len(seg)
        toks = shell_tokens(seg, powershell)
        if toks is None:
            python_c = PYTHON_SEGMENT.match(seg) is not None  # unbalanced (a PowerShell escape): read the head
        else:
            python_c = bool(toks) and PYTHON_COMMAND.match(toks[0]) is not None and "-c" in toks[1:]
        m = SHELL_C_QUOTE.search(seg) if python_c else None
        if m is None:
            continue
        open_i = start + m.start(1)
        close, doubled = outer_quote_close(raw, open_i, powershell)
        chars[open_i] = " "
        if close >= 0:
            chars[close] = " "
        for i in doubled:
            chars[i] = " "
    return "".join(chars)


def python_rel(path):
    """The path of a Python file this rule judges, or None."""
    if not path or not isinstance(path, str):
        return None
    p = path.replace("\\", "/")
    low = "/" + p.lower()
    if not low.endswith((".py", ".pyw")) or any(seg in low for seg in EXCLUDED_PY_SEGMENTS):
        return None
    return p


def texts_for(tool, ti, offline):
    """(text after, changed line set or None, whole) for one Write/Edit/MultiEdit of a Python file, or None."""
    path = ti.get("file_path") or ""
    disk = None if offline else read_file(path)
    if tool == "Write":
        text = ti.get("content") or ""
        if len(text) > TEXT_MAX_CHARS or (disk is not None and len(disk) > TEXT_MAX_CHARS):
            return None
        return text, (changed_lines(disk, text) if disk is not None else None), True
    edits = edits_of(tool, ti)
    if not edits:
        return None
    if disk is not None:
        after = apply_edits(disk, edits)
        if after is not None:
            if len(after) > TEXT_MAX_CHARS or len(disk) > TEXT_MAX_CHARS:
                return None
            return after, changed_lines(disk, after), True
    olds = "\n".join(e[0] for e in edits)
    news = "\n".join(e[1] for e in edits)
    if len(news) > TEXT_MAX_CHARS or len(olds) > TEXT_MAX_CHARS:
        return None
    return news, changed_lines(olds, news), False


def linear_lines(src):
    """[(line index, excerpt), ...] for the changed client lines that select plain linear sampling."""
    out = []
    for i, code in enumerate(src.code):
        if not src.is_changed(i) or (src.pre[i] and not DEFINE_LINE.match(code)):
            continue
        if not LINEAR_USE.search(LINEAR_COMPARE.sub(" ", code)) or waiver.for_source(src, WAIVER).covers(i):
            continue
        if aa_selector_line(src.code, i):
            continue
        out.append((i, excerpt(src.raw[i])))
    return out


def aa_selector_line(code, i):
    """Whether the LINEAR on line i is the world anti-aliasing selector's own: inside an `antialias.. ?
    SDL_SCALEMODE_LINEAR : PIXELART|NEAREST` expression that spans line i within AA_WINDOW lines."""
    lo = max(0, i - AA_WINDOW)
    lines = [c[:AA_LINE_MAX] for c in code[lo:i + AA_WINDOW + 1]]
    window = "\n".join(lines)
    start = len("\n".join(lines[:i - lo])) + (1 if i > lo else 0)
    end = start + len(lines[i - lo])
    return any(start <= m.start("lin") < end for m in AA_SELECTOR.finditer(window))


def added_text(tool, ti):
    """The text a Write/Edit/MultiEdit puts into the file: a changed line can only come from here."""
    if tool == "Write":
        return ti.get("content") or ""
    return "\n".join(e[1] for e in edits_of(tool, ti))


def evaluate_tool(event, offline=False):
    tool = event.get("tool_name") or ""
    ti = event.get("tool_input")
    if tool not in ("Write", "Edit", "MultiEdit") or not isinstance(ti, dict):
        return []
    path = ti.get("file_path")
    if not isinstance(path, str):
        return []
    hits = []
    added = added_text(tool, ti)
    if python_rel(path) is not None:
        if not (PY_HINT.search(added) or FILTER_TOKEN.search(added)):
            return []
        texts = texts_for(tool, ti, offline)
        if texts is not None:
            raw, changed, whole = texts
            found = scan_python(raw.replace("\r\n", "\n"), changed, path=python_rel(path))
            for rid in ("A1b", "A1d"):
                lines = [(i, text) for i, r, text in found if r == rid]
                if lines:
                    hits.append((python_rel(path), rid, lines, whole))
        return hits
    low = path.replace("\\", "/").lower()
    if CLIENT_PREFIX not in low or not low.endswith((".h", ".hpp", ".hh", ".inl", ".cpp", ".cc", ".cxx")):
        return []
    if not CPP_HINT.search(added):
        return []
    src = build_source(tool, ti, offline)
    if src is None or not src.rel.lower().startswith(CLIENT_PREFIX):
        return []
    found = linear_lines(src)
    return [(src.rel, "A1c", found, src.whole)] if found else []


def inline_python(cmd):
    """Whether a segment of the shell command IS a Python run whose code sits in the command itself: the command
    word is python (or py) and it takes `-c`, `-` (stdin) or a heredoc. Python that is only quoted - a commit
    message, an echo, a grep pattern - has another command word and is not one."""
    for seg in split_top_level(cmd):
        toks = shell_tokens(seg)
        if not toks or not PYTHON_COMMAND.match(toks[0]):
            continue
        if "-c" in toks[1:] or "-" in toks[1:] or heredoc_openers(seg):
            return True
    return False


def evaluate_shell(event):
    tool = event.get("tool_name") or ""
    ti = event.get("tool_input")
    if tool not in ("Bash", "PowerShell") or not isinstance(ti, dict):
        return []
    cmd = ti.get("command")
    if not isinstance(cmd, str) or not cmd or len(cmd) > SHELL_MAX_CHARS or not PY_HINT.search(cmd):
        return []
    if not inline_python(cmd):
        return []
    return [(rid, text) for _i, rid, text in scan_python(cmd, None, strip_strings=False, powershell=tool == "PowerShell")]


def log_rows(event, tool_hits, shell_hits, ms):
    ts = time.strftime("%Y-%m-%dT%H:%M:%S%z")
    rows = [{
        "ts": ts, "mode": "enforce" if rid in ENFORCE else MODE, "rule": rid,
        "tool": event.get("tool_name"), "file": rel, "whole": whole, "n": len(found),
        "lines": [ln + 1 for ln, _ in found[:SAMPLE_MAX]], "sample": [t for _, t in found[:SAMPLE_MAX]],
        "session": event.get("session_id"), "agent": event.get("agent_id"),
        "ms": ms, "msg": MSG.get(rid, ""),
    } for rel, rid, found, whole in tool_hits]
    for rid in sorted({rid for rid, _text in shell_hits}):
        texts = [text for r, text in shell_hits if r == rid]
        rows.append({
            "ts": ts, "mode": "enforce" if rid in ENFORCE else MODE, "rule": rid,
            "tool": event.get("tool_name"), "file": None, "whole": None, "n": len(texts),
            "lines": [], "sample": texts[:SAMPLE_MAX],
            "session": event.get("session_id"), "agent": event.get("agent_id"),
            "ms": ms, "msg": MSG.get(rid, ""),
        })
    return rows


def decide(event, tool_hits, shell_hits, enforce=None):
    """The PreToolUse deny for the hits whose id is enforced, or None. Never in the real ENFORCE."""
    enforce = ENFORCE if enforce is None else enforce
    reasons = ["%s: %s:%d `%s` - %s" % (rid, rel, found[0][0] + 1, found[0][1], MSG.get(rid, ""))
               for rel, rid, found, _whole in tool_hits if rid in enforce]
    reasons += ["%s: `%s` - %s" % (rid, text, MSG.get(rid, "")) for rid, text in shell_hits if rid in enforce]
    if not reasons:
        return None
    return {"hookSpecificOutput": {"hookEventName": "PreToolUse", "permissionDecision": "deny",
                                   "permissionDecisionReason": " | ".join(reasons)}}


# ---- self-test -------------------------------------------------------------------------------------
CLIENT = "src/client/x.cpp"
CLIENT_H = "src/client/x.h"
SERVER = "src/server/x.cpp"
PY = "src/tools/bake_x.py"
SCRATCH = "working/.claude-working/client/make_x.py"
HEAD = "from PIL import Image\n"


def cpp(*statements):
    """A function body around the given statements, tab-indented."""
    return "void f()\n{\n" + "".join("\t" + s + "\n" for s in statements) + "}\n"


def py(*statements):
    return HEAD + "".join(s + "\n" for s in statements)


# (rule, path, text, must fire)
CASES = [
    # A1c: plain linear sampling in the client
    ("A1c", CLIENT, cpp("SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);"), True),
    ("A1c", CLIENT, cpp("SDL_SetTextureScaleMode(native, smooth ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);"), True),
    ("A1c", CLIENT_H, "inline constexpr SDL_ScaleMode backdrop_mode = SDL_SCALEMODE_LINEAR;\n", True),
    ("A1c", CLIENT, cpp("SDL_Surface* s = SDL_ScaleSurface(src, w, h, SDL_SCALEMODE_LINEAR);"), True),
    ("A1c", CLIENT, cpp("SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, \"1\");"), True),
    ("A1c", CLIENT, cpp("stbir_resize(in, w, h, out, 64, 64, STBIR_FILTER_TRIANGLE);"), True),
    ("A1c", CLIENT, cpp("stbir_resize(in, w, h, out, 64, 64, STBIR_FILTER_BOX);"), True),
    ("A1c", "C:\\repo\\src\\client\\x.cpp", cpp("SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);"), True),
    ("A1c", CLIENT, cpp("// aa", "SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR); // aa-ish, no waiver"), True),
    # A1c must-not-fire: the world AA selector, 1:1 targets, sharp modes, comments, waivers, scope
    ("A1c", CLIENT, cpp("const SDL_ScaleMode world_mode = settings.antialiasing ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_PIXELART;"), False),
    ("A1c", CLIENT, cpp("const SDL_ScaleMode m = settings.antialiasing", "\t? SDL_SCALEMODE_LINEAR", "\t: SDL_SCALEMODE_PIXELART;"), False),
    ("A1c", CLIENT, cpp("SDL_SetTextureScaleMode(m_light_target, SDL_SCALEMODE_NEAREST); // composited 1:1, never scaled"), False),
    ("A1c", CLIENT, cpp("SDL_SetTextureScaleMode(m_shadow_mask_target, SDL_SCALEMODE_NEAREST); // composited 1:1"), False),
    ("A1c", CLIENT, cpp("SDL_SetTextureScaleMode(m_circle_compose, SDL_SCALEMODE_PIXELART);"), False),
    ("A1c", CLIENT, cpp("SDL_SetTextureScaleMode(m_world_target, static_cast<SDL_ScaleMode>(m_world_scale_mode));"), False),
    ("A1c", CLIENT, cpp("// SDL_SCALEMODE_LINEAR would blur this", "log::debug(\"SDL_SCALEMODE_LINEAR is off\");"), False),
    ("A1c", CLIENT, cpp("SDL_SetTextureScaleMode(m_bloom, SDL_SCALEMODE_LINEAR); // scale-ok: blur pass, not art"), False),
    ("A1c", SERVER, cpp("auto mode = SDL_SCALEMODE_LINEAR;"), False),
    ("A1c", "src/shared/x.cpp", cpp("auto mode = SDL_SCALEMODE_LINEAR;"), False),
    ("A1c", "working/reference/src/client/x.cpp", cpp("auto mode = SDL_SCALEMODE_LINEAR;"), False),
    ("A1c", "src/client/notes.md", "SDL_SCALEMODE_LINEAR\n", False),
    # A1b: a named soft filter
    ("A1b", PY, py("im = im.resize((w * 2, h * 2), Image.BILINEAR)"), True),
    ("A1b", PY, py("im = im.resize((w // 2, h // 2), Image.Resampling.BOX)"), True),
    ("A1b", PY, py("im = im.resize((w // 2, h // 2), resample=Image.HAMMING)"), True),
    ("A1b", PY, py("im.thumbnail((256, 256), Image.BILINEAR)"), True),
    ("A1b", PY, py("im = im.resize((w, h), 2)"), True),
    ("A1b", PY, py("im = im.resize((w, h), 4)"), True),
    ("A1b", PY, py("RS = Image.BILINEAR", "im = im.resize((w, h), RS)"), True),
    ("A1b", PY, py("im = im.resize((int(w * s), int(h * s)),", "\tImage.LANCZOS if up else Image.BILINEAR)"), True),
    ("A1b", PY, py("img = ImageOps.fit(img, (64, 64), method=Image.BILINEAR)"), True),
    ("A1b", PY, "import cv2\nout = cv2.resize(img, (w, h), interpolation=cv2.INTER_LINEAR)\n", True),
    ("A1b", PY, "import cv2\nout = cv2.resize(img, (w, h), interpolation=cv2.INTER_AREA)\n", True),
    ("A1b", PY, "import cv2\nout = cv2.resize(img, (w, h), 0, 0, 1)\n", False),  # positional ints past interpolation: not read
    ("A1b", SCRATCH, "x = im.resize((8, 8), Image.BILINEAR)\n", True),  # no import in the snippet, but a qualified filter
    ("A1b", PY, py("im = im.resize(", "\t(w * 2, h * 2),", "\tImage.BILINEAR,", ")"), True),
    # A1b must-not-fire
    ("A1b", PY, py("im = im.resize((w * 2, h * 2), Image.LANCZOS)"), False),
    ("A1b", PY, py("im = im.resize((w * 2, h * 2), Image.Resampling.LANCZOS)"), False),
    ("A1b", PY, py("im = im.resize((w * 2, h * 2), Image.NEAREST)"), False),
    ("A1b", PY, py("im = im.resize((w * 2, h * 2), resample=Image.NEAREST)"), False),
    ("A1b", PY, py("im = im.resize((w // 2, h // 2), Image.BICUBIC)"), False),
    ("A1b", PY, py("im = im.resize((w, h), 1)"), False),
    ("A1b", PY, py("im = im.resize((w, h), 0)"), False),
    ("A1b", PY, py("im.thumbnail((256, 256), Image.LANCZOS)"), False),
    ("A1b", PY, "import cv2\nout = cv2.resize(img, (w, h), interpolation=cv2.INTER_LANCZOS4)\n", False),
    ("A1b", PY, "import cv2\nout = cv2.resize(img, (w, h), interpolation=cv2.INTER_NEAREST)\n", False),
    ("A1b", PY, py("RS = Image.LANCZOS", "im = im.resize((w, h), RS)"), False),
    ("A1b", PY, py("im = im.resize((w, h), filt)"), False),  # a filter this reader cannot resolve
    ("A1b", PY, py("im = im.resize((w, h), Image.BILINEAR)  # scale-ok: debug blur"), False),
    ("A1b", PY, py("# im.resize((w, h), Image.BILINEAR) was the old way", "x = 1"), False),
    ("A1b", PY, py("doc = \"\"\"", "im.resize((w, h), Image.BILINEAR)", "\"\"\""), False),
    ("A1b", PY, py("print('use Image.BILINEAR to resize((1, 1), Image.BILINEAR)')"), False),
    ("A1b", PY, py("im = im.resize((w, h), Image.BILINEAR).save('build/screenshots/p.jpg', quality=80)"), False),  # a preview
    ("A1b", "src/tools/notes.txt", "im.resize((1, 1), Image.BILINEAR)\n", False),  # not Python
    ("A1b", "external/lib/x.py", py("im = im.resize((w, h), Image.BILINEAR)"), False),
    ("A1b", "working/reference/old.py", py("im = im.resize((w, h), Image.BILINEAR)"), False),
    # A1d: no filter named
    ("A1d", PY, py("im = im.resize((w * 2, h * 2))"), True),
    ("A1d", PY, py("im.thumbnail((256, 256))"), True),
    ("A1d", PY, py("im = im.resize((w, h), box=(0, 0, 8, 8))"), True),
    ("A1d", PY, py("im = im.resize(size=(w, h))"), True),
    ("A1d", PY, "import cv2\nout = cv2.resize(img, (w, h))\n", True),
    ("A1d", PY, py("img = ImageOps.fit(img, (64, 64))"), True),
    ("A1d", PY, py("im.save('stage/client/x.png')", "big = Image.open('a.png').resize((64, 64))"), True),  # stage/ names art
    ("A1d", SCRATCH, py("bake = im.resize((64, 64))", "im.save('screenshots/x.png')"), True),  # a bake outranks a screenshot word
    # A1d must-not-fire
    ("A1d", PY, py("im = im.resize((w * 2, h * 2), Image.LANCZOS)"), False),
    ("A1d", PY, py("im = im.resize((w * 2, h * 2), resample=Image.NEAREST)"), False),
    ("A1d", PY, "import numpy as np\narr.resize((3, 3))\nself.resize(w, h)\n", False),  # not PIL: no import gate
    ("A1d", PY, "def resize(self, w, h):\n\tself.w = w\nobj.resize(3)\n", False),
    ("A1d", PY, py("im = im.resize((w, h))  # scale-ok: thumbnail for the log"), False),
    ("A1d", PY, py("im = im.resize((960, 540))", "im.save('build/screenshots/shot.jpg', quality=80)"), False),  # a preview
    ("A1d", SCRATCH, py("Image.open(S + 'a_t1.png').convert('RGB').resize((960, 540)).save(S + 'b.jpg')"), False),
    ("A1d", SCRATCH, py("sheet.paste(im.resize((480, 360)), (0, 0))", "# contact sheet"), False),
    ("A1d", PY, py("kwargs = dict(resize=3)", "x = obj.resized(3)"), False),
    ("A1d", PY, py("MAXW = 960  # scale a sprite down if wider than this (view only)", "im = im.resize((MAXW, h))"), False),
    ("A1d", PY, py("from PIL import ImageDraw", "d = ImageDraw.Draw(sheet)", "im = im.resize((MAXW, h))"), False),
    ("A1d", "working/.claude-working/contact_sheet.py", py("im = im.resize((MAXW, h))"), False),
    ("A1d", "working/.claude-working/annotated_sheet.py", py("im = im.resize((MAXW, h))"), False),
    ("A1d", "src/tools/bake_ui.py", py("im = im.resize((MAXW, h))"), True),
    ("A1b", "working/.claude-working/contact_sheet.py", py("im = im.resize((MAXW, h), Image.BILINEAR)"), False),
    # review fix 2: a bare integer is a Pillow filter only for a tuple size or resample=, never self.resize(3, 4)
    ("A1b", PY, py("self.resize(3, 4)"), False),
    ("A1b", PY, py("obj.resize(2, 4)"), False),
    ("A1b", PY, py("self.resize((3, 4), 2)"), False),
    ("A1b", PY, py("im = im.resize(size, 4)"), False),  # a size this reader cannot tell is a tuple: prefer not firing
    ("A1b", PY, py("im = im.resize((w, h), 4)"), True),
    ("A1b", PY, py("im = im.resize(size=(w, h), resample=2)"), True),
    ("A1b", PY, py("im = im.resize(size, resample=5)"), True),
    ("A1b", PY, py("im = im.resize(size, resample=1)"), False),
    ("A1d", PY, py("self.resize(3, 4)"), False),
    ("A1d", PY, py("obj.resize(3)"), False),
    ("A1d", PY, py("obj.resize()"), False),
    ("A1d", PY, py("self.resize((3, 4))"), False),
    ("A1d", PY, py("im = im.resize(size)"), True),
    # review fix 3: only the antialias selector's own LINEAR is exempt, nothing merely near it or named like it
    ("A1c", CLIENT, cpp("const SDL_ScaleMode world_mode = settings.antialiasing ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_PIXELART;",
                        "SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);"), True),
    ("A1c", CLIENT, cpp("const SDL_ScaleMode world_mode = settings.antialiasing ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_PIXELART;",
                        "const SDL_ScaleMode world_mode_blur = SDL_SCALEMODE_LINEAR;"), True),
    ("A1c", CLIENT, cpp("const SDL_ScaleMode world_mode_blur = SDL_SCALEMODE_LINEAR;"), True),
    ("A1c", CLIENT, cpp("constexpr SDL_ScaleMode world_scale_mode = SDL_SCALEMODE_LINEAR;"), True),
    ("A1c", CLIENT, cpp("bool antialiasing = true;", "SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);"), True),
    ("A1c", CLIENT, cpp("SDL_SetTextureScaleMode(t, smooth ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);"), True),
    ("A1c", CLIENT, cpp("auto m = settings.antialiasing ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_BLUR;"), True),
    ("A1c", CLIENT, cpp("const SDL_ScaleMode m = settings.antialiasing ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST;"), False),
    ("A1c", CLIENT, cpp("const SDL_ScaleMode m = m_settings->antialiasing ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_PIXELART;"), False),
    ("A1c", CLIENT, cpp("const SDL_ScaleMode m = settings.antialiasing", "\t? SDL_SCALEMODE_LINEAR", "\t: SDL_SCALEMODE_PIXELART;"), False),
    ("A1c", CLIENT, cpp("const SDL_ScaleMode m =", "\tsettings.antialiasing ? SDL_SCALEMODE_LINEAR", ": SDL_SCALEMODE_PIXELART;"), False),
    ("A1c", CLIENT, cpp("const std::string_view n = world_mode == SDL_SCALEMODE_LINEAR ? \"linear (AA)\" : \"pixelart\";"), False),
    ("A1c", CLIENT, cpp("if (mode != SDL_SCALEMODE_LINEAR)", "{", "}"), False),
    # a waiver in the comment lines directly above covers the line (the way the client writes it)
    ("A1c", CLIENT, cpp("// scale-ok: gradients only, never art", "SDL_SetTextureScaleMode(t, smooth ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);"), False),
    ("A1c", CLIENT, cpp("// scale-ok: gradients only,", "// never art", "// really", "SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);"), False),
    ("A1c", CLIENT, cpp("// scale-ok: gradients only,", "// never art", "// really", "// truly", "SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);"), True),
    ("A1c", CLIENT, cpp("// scale-ok: gradients only", "int x = 1;", "SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);"), True),
    ("A1b", PY, py("# scale-ok: debug view", "im = im.resize((w, h), Image.BILINEAR)"), False),
    ("A1b", PY, py("# scale-ok: debug view", "x = 1", "im = im.resize((w, h), Image.BILINEAR)"), True),
    ("A1d", PY, py("# scale-ok: debug view", "# second line", "im = im.resize((w, h))"), False),
    # review fix 4: a #define that names the mode is a selection too
    ("A1c", CLIENT_H, "#define backdrop_mode SDL_SCALEMODE_LINEAR\n", True),
    ("A1c", CLIENT_H, "#  define BACKDROP_MODE SDL_SCALEMODE_LINEAR\n", True),
    ("A1c", CLIENT_H, "#define BACKDROP_MODE SDL_SCALEMODE_NEAREST\n", False),
    ("A1c", CLIENT_H, "#define BACKDROP_MODE SDL_SCALEMODE_LINEAR // scale-ok: blur pass\n", False),
    # the shared waiver parser (hooklib/waiver.py, 2026-10-05): a real comment, `scale-ok:` leading, a reason after it
    ("A1c", CLIENT, cpp("SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR); // scale-ok:"), True),
    ("A1c", CLIENT, cpp("SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR); // scale-ok:    "), True),
    ("A1c", CLIENT, cpp("// scale-ok:", "SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);"), True),
    ("A1c", CLIENT, cpp("const char* s = \"// scale-ok: why\"; SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);"), True),
    ("A1c", CLIENT, cpp("// not scale-ok: why", "SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);"), True),
    ("A1c", CLIENT, cpp("/* scale-ok: why */", "SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);"), True),
    ("A1c", CLIENT, cpp("//scale-ok: gradients only", "SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);"), False),
    ("A1c", CLIENT, "void f()\n{\n\tconst char* s = R\"(\n// scale-ok: why\n)\"; SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);\n}\n", True),
    ("A1c", CLIENT, "void f()\n{\n\tconst char* s = R\"(\nplain\n)\"; SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR); // scale-ok: blur\n}\n", False),
    ("A1b", PY, py("im = im.resize((w, h), Image.BILINEAR)  # scale-ok:"), True),
    ("A1b", PY, py("im = im.resize((w, h), Image.BILINEAR)  # scale-ok:   "), True),
    ("A1b", PY, py("# scale-ok:", "im = im.resize((w, h), Image.BILINEAR)"), True),
    ("A1b", PY, py("s = '# scale-ok: why'; im = im.resize((w, h), Image.BILINEAR)"), True),
    ("A1b", PY, py("# not scale-ok: why", "im = im.resize((w, h), Image.BILINEAR)"), True),
    ("A1b", PY, py("s = \"\"\"", "# scale-ok: why", "\"\"\"; im = im.resize((w, h), Image.BILINEAR)"), True),
    ("A1b", PY, py("#scale-ok: debug view", "im = im.resize((w, h), Image.BILINEAR)"), False),
    ("A1d", PY, py("im = im.resize((w, h))  # scale-ok:"), True),
    ("A1d", PY, py("im = im.resize((w, h))  # scale-ok: thumbnail"), False),
    # a line that is only comment tokens is a comment line: `/* x */ // scale-ok: why` waives, a block-comment line keeps the run
    ("A1c", CLIENT, cpp("/* x */ // scale-ok: gradients only", "SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);"), False),
    ("A1c", CLIENT, cpp("/* x */ // scale-ok:", "SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);"), True),
    ("A1c", CLIENT, cpp("// scale-ok: gradients only", "/* never art */", "SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);"), False),
    ("A1c", CLIENT, cpp("// scale-ok: gradients only", "int x = 1; /* x */", "SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);"), True),
]

# (shell command, rule, must fire) - an inline script of a Bash/PowerShell command
SHELL_CASES = [
    ("python -c \"from PIL import Image; Image.open('a.png').resize((8, 8), Image.BILINEAR).save('stage/x.png')\"", "A1b", True),
    ("python -X utf8 - <<'EOF'\nfrom PIL import Image\nim = Image.open('a.png')\nim = im.resize((64, 64))\nim.save('stage/client/b.png')\nEOF", "A1d", True),
    ("python - <<'EOF'\nfrom PIL import Image\nim = Image.open('a.png').resize((9, 9), Image.BOX)\nEOF", "A1b", True),
    ("@'\nfrom PIL import Image\nim = Image.open('a.png').resize((5, 5), Image.BILINEAR)\n'@ | python -", "A1b", True),
    ("cd x && python -c \"from PIL import Image; im = Image.open('a.png'); im.thumbnail((64, 64))\"", "A1d", True),
    ("python3 -c \"from PIL import Image; Image.open('a.png').resize((8, 8), Image.BILINEAR)\"", "A1b", True),
    ("python -c \"from PIL import Image; Image.open('a.png').resize((8, 8), Image.LANCZOS)\"", "A1b", False),
    ("python -c \"from PIL import Image; Image.open('a.png').resize((8, 8), Image.NEAREST)\"", "A1d", False),
    ("python -c \"from PIL import Image; Image.open('build/screenshots/a.png').convert('RGB').resize((960, 540)).save('b.jpg', quality=80)\"", "A1d", False),
    ("python -c \"from PIL import Image; Image.open('a.png').resize((8, 8), Image.BILINEAR)  # scale-ok: debug\"", "A1b", False),
    ("grep -rn \"resize((8, 8), Image.BILINEAR)\" working/", "A1b", False),
    ("python src/tools/scripts/bake.py --size 8", "A1d", False),
    ("cat > src/client/x.cpp <<'EOF'\nvoid f() { v.resize(3); }\nEOF", "A1d", False),
    ("python -c \"import numpy as np; a = np.zeros(4); a.resize((2, 2))\"", "A1d", False),
    # review optional: Python that is only QUOTED by another command is not a run
    ("git commit -m \"note: python -c 'from PIL import Image; Image.open(a).resize((8, 8), Image.BILINEAR)' was slow\"", "A1b", False),
    ("git commit -F - <<'EOF'\nfix: python -c \"from PIL import Image; im.resize((8, 8), Image.BILINEAR)\"\nEOF", "A1b", False),
    ("echo \"python -c 'from PIL import Image; im.resize((8, 8))'\"", "A1d", False),
    ("python src/tools/scripts/bake.py && git commit -m \"python -c 'from PIL import Image; im.resize((8, 8), Image.BOX)'\"", "A1b", False),
    ("python.exe -c \"from PIL import Image; Image.open('a.png').resize((8, 8), Image.BOX)\"", "A1b", True),
    ("py -3 -c \"from PIL import Image; Image.open('a.png').resize((8, 8), Image.BOX)\"", "A1b", True),
    ("echo ok; python - <<'EOF'\nfrom PIL import Image\nImage.open('a.png').resize((8, 8), Image.HAMMING)\nEOF", "A1b", True),
    # the shared waiver parser, inline: a real `#` comment with a reason; a marker inside a string is not a waiver
    ("python -c \"from PIL import Image; Image.open('a.png').resize((8, 8), Image.BILINEAR)  # scale-ok:\"", "A1b", True),
    ("python -c \"from PIL import Image; Image.open('a.png').resize((8, 8), Image.BILINEAR)  # scale-ok:   \"", "A1b", True),
    ("python -c \"from PIL import Image; s = '# scale-ok: why'; Image.open('a.png').resize((8, 8), Image.BILINEAR)\"", "A1b", True),
    ("python - <<'EOF'\nfrom PIL import Image\nImage.open('a.png').resize((8, 8), Image.BILINEAR)  # scale-ok:\nEOF", "A1b", True),
    ("python - <<'EOF'\nfrom PIL import Image\nImage.open('a.png').resize((8, 8), Image.BILINEAR)  # scale-ok: debug\nEOF", "A1b", False),
    # escaped inner quotes are Python quotes: a marker inside such a string is not a comment, a real one after it is
    ("python -c \"from PIL import Image; s = \\\"# scale-ok: why\\\"; Image.open('a.png').resize((8, 8), Image.BILINEAR)\"", "A1b", True),
    ("python -c \"from PIL import Image; s = \\\"x\\\"; Image.open('a.png').resize((8, 8), Image.BILINEAR)  # scale-ok: why\"", "A1b", False),
    ("python -c \"from PIL import Image; s = \\\"x\\\"; Image.open('a.png').resize((8, 8), Image.BILINEAR)  # scale-ok:\"", "A1b", True),
    # only a python command's -c opens the script: another command's -c \"x\" before it does not move the waiver
    ("git log -c \"x\"; python -c \"from PIL import Image; Image.open('a.png').resize((8, 8), Image.BILINEAR)  # scale-ok: why\"", "A1b", False),
    ("git log -c \"x\"; python -c \"from PIL import Image; Image.open('a.png').resize((8, 8), Image.BILINEAR)  # scale-ok:\"", "A1b", True),
    ("git log -c \"x\"; python -c \"from PIL import Image; Image.open('a.png').resize((8, 8), Image.BILINEAR)\"", "A1b", True),
    ("python -c \"pass\"; python -c \"from PIL import Image; Image.open('a.png').resize((8, 8), Image.BILINEAR)  # scale-ok: why\"", "A1b", False),
    ("cd x && python -X utf8 -c \"from PIL import Image; Image.open('a.png').resize((8, 8), Image.BILINEAR)  # scale-ok: why\"", "A1b", False),
    ("grep -c \"a\" f && python -c 'from PIL import Image; Image.open(\"a.png\").resize((8, 8), Image.BILINEAR)  # scale-ok: why'", "A1b", False),
]

# (PowerShell command, rule, must fire): PowerShell escapes a quote inside "..." with a backtick or by doubling it
PS_SHELL_CASES = [
    ("python -c \"from PIL import Image; s = `\"x`\"; Image.open('a.png').resize((8, 8), Image.BILINEAR)  # scale-ok: why\"", "A1b", False),
    ("python -c \"from PIL import Image; s = `\"x`\"; Image.open('a.png').resize((8, 8), Image.BILINEAR)  # scale-ok:\"", "A1b", True),
    ("python -c \"from PIL import Image; s = `\"# scale-ok: why`\"; Image.open('a.png').resize((8, 8), Image.BILINEAR)\"", "A1b", True),
    ("python -c \"from PIL import Image; s = \"\"x\"\"; Image.open('a.png').resize((8, 8), Image.BILINEAR)  # scale-ok: why\"", "A1b", False),
    ("python -c \"from PIL import Image; s = \"\"x\"\"; Image.open('a.png').resize((8, 8), Image.BILINEAR)  # scale-ok:\"", "A1b", True),
    ("python -c \"from PIL import Image; s = \"\"# scale-ok: why\"\"; Image.open('a.png').resize((8, 8), Image.BILINEAR)\"", "A1b", True),
    ("python -c 'from PIL import Image; s = ''x''; Image.open(\"a.png\").resize((8, 8), Image.BILINEAR)  # scale-ok: why'", "A1b", False),
    ("Get-ChildItem; python -c \"from PIL import Image; Image.open('a.png').resize((8, 8), Image.BILINEAR)  # scale-ok: why\"", "A1b", False),
    ("python -c \"from PIL import Image; Image.open('a.png').resize((8, 8), Image.BILINEAR)\"", "A1b", True),
]

# (old text, new text, rule, must fire): an edit is judged on the lines it adds, never on what the file holds
EDIT_CASES = [
    (py("im = im.resize((w, h), Image.BILINEAR)", "x = 1"), py("im = im.resize((w, h), Image.BILINEAR)", "x = 2"), "A1b", False),
    (py("x = 1"), py("x = 1", "im = im.resize((w, h), Image.BILINEAR)"), "A1b", True),
    (py("im = im.resize((w, h), Image.BILINEAR)"), py("im = im.resize((w, h), Image.LANCZOS)"), "A1b", False),
    (py("im = im.resize((w, h), Image.LANCZOS)"), py("im = im.resize((w, h), Image.BILINEAR)"), "A1b", True),
    (py("im = im.resize((w, h))", "x = 1"), py("im = im.resize((w, h))", "x = 2"), "A1d", False),
    (py("x = 1"), py("x = 1", "im = im.resize((w, h))"), "A1d", True),
]
CPP_EDIT_CASES = [
    (cpp("SDL_SetTextureScaleMode(a, SDL_SCALEMODE_LINEAR);", "int x = 1;"),
     cpp("SDL_SetTextureScaleMode(a, SDL_SCALEMODE_LINEAR);", "int x = 2;"), False),
    (cpp("int x = 1;"), cpp("int x = 1;", "SDL_SetTextureScaleMode(a, SDL_SCALEMODE_LINEAR);"), True),
    (cpp("SDL_SetTextureScaleMode(a, SDL_SCALEMODE_LINEAR);"), cpp("SDL_SetTextureScaleMode(a, SDL_SCALEMODE_NEAREST);"), False),
    (cpp("SDL_SetTextureScaleMode(a, SDL_SCALEMODE_NEAREST);"), cpp("SDL_SetTextureScaleMode(a, SDL_SCALEMODE_LINEAR);"), True),
]

HOSTILE_SECONDS = 2.0  # what a near-cap text may take; the hook timeout is 10 s
HOSTILE = (
    ("200k resize calls", "Write", PY, HEAD + "im.resize((w, h), Image.LANCZOS)\n" * 20000),
    ("deep open parens", "Write", PY, HEAD + "x = im.resize(" + "(" * 90000 + "\n"),
    ("unclosed quotes", "Write", PY, HEAD + "'" * 90000 + "\nim.resize((w, h))\n"),
    ("unclosed triple quote", "Write", PY, HEAD + "x = '''" + "a\n" * 90000),
    ("nested resize calls", "Write", PY, HEAD + "im.resize(" * 90000 + ")" * 90000 + "\n"),
    ("long arg lists", "Write", PY, HEAD + ("im.resize(" + "a, " * 3000 + ")\n") * 100),
    ("200k LINEAR lines", "Write", CLIENT, cpp("SDL_SetTextureScaleMode(a, SDL_SCALEMODE_LINEAR);") * 4000),
)


# review fix 1: a bare-name filter argument looks its name up in one alias map per text, never a rescan per call
BARE_SECONDS = 1.0  # what 5,000 bare-name calls (140 KB) may take; the quadratic version took 29 s, load noise 0.43 s
BARE_CALLS = 5000
BARE = (
    ("bare names, one alias", "Write", PY, HEAD + "RS = Image.LANCZOS\n" + "im.resize((w, h), RS)\n" * BARE_CALLS),
    ("bare names, no alias", "Write", PY, HEAD + "im.resize((w, h), filt)\n" * BARE_CALLS),
    ("bare names, soft alias", "Write", PY, HEAD + "RS = Image.BILINEAR\n" + "im.resize((w, h), RS)\n" * BARE_CALLS),
    ("bare names, many aliases", "Write", PY, HEAD + "".join("F%d = Image.BOX\nim.resize((w, h), F%d)\n" % (i, i) for i in range(BARE_CALLS))),
    ("long dotted alias line", "Write", PY, HEAD + "x = " + "a." * 100000 + "\nim.resize((w, h), x)\n"),
    ("long line near LINEAR", "Write", CLIENT, cpp("int a = " + "a" * 300000 + ";", "SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);")),
    ("long antialias line", "Write", CLIENT, cpp("int a = " + "antialias " * 30000 + ";", "x = SDL_SCALEMODE_LINEAR;")),
)
BARE_SHELL = ("python - <<'EOF'\n" + HEAD + "RS = Image.BILINEAR\n" + "im.resize((w, h), RS)\n" * BARE_CALLS + "EOF")


def as_event(path, text):
    return {"tool_name": "Write", "tool_input": {"file_path": path, "content": text}}


def run_self_test():
    """(case count, [failure, ...]): the table, the shell and edit cases, the on-disk diff, the log line, the
    deny path and the hostile inputs."""
    import os
    import tempfile
    failures = []
    count = len(CASES) + len(SHELL_CASES)
    for rid in MSG:
        if not any(c[0] == rid and c[3] for c in CASES) or not any(c[0] == rid and not c[3] for c in CASES):
            failures.append("%s lacks a must-fire or must-not-fire case" % rid)
        if rid != "A1c" and (not any(c[1] == rid and c[2] for c in SHELL_CASES)
                             or not any(c[1] == rid and not c[2] for c in SHELL_CASES)):
            failures.append("%s lacks a shell must-fire or must-not-fire case" % rid)
    for rid, path, text, want in CASES:
        got = any(r == rid for _rel, r, _f, _w in evaluate_tool(as_event(path, text), offline=True))
        if got != want:
            failures.append("%s must %s: %s %r" % (rid, "fire" if want else "not fire", path, text[:90]))
    for cmd, rid, want in SHELL_CASES:
        ev = {"tool_name": "Bash", "tool_input": {"command": cmd}}
        got = any(r == rid for r, _t in evaluate_shell(ev))
        if got != want:
            failures.append("%s shell must %s: %r" % (rid, "fire" if want else "not fire", cmd[:90]))
    count += len(PS_SHELL_CASES)
    for cmd, rid, want in PS_SHELL_CASES:
        ev = {"tool_name": "PowerShell", "tool_input": {"command": cmd}}
        got = any(r == rid for r, _t in evaluate_shell(ev))
        if got != want:
            failures.append("%s PowerShell must %s: %r" % (rid, "fire" if want else "not fire", cmd[:90]))
    # the same command through PowerShell, and a non-shell tool never fires
    count += 2
    cmd = SHELL_CASES[0][0]
    if not any(r == "A1b" for r, _t in evaluate_shell({"tool_name": "PowerShell", "tool_input": {"command": cmd}})):
        failures.append("A1b must fire through PowerShell")
    if evaluate_shell({"tool_name": "Write", "tool_input": {"command": cmd}}):
        failures.append("evaluate_shell judged a non-shell tool")
    # a 200 KB line of ~4,000 inline scripts, each a hit: every hit's excerpt reads a bounded slice, not the whole line
    count += 1
    many = "python -c \"from PIL import Image; im.resize((8,8))\"; " * MANY_HITS_COMMAND_SCRIPTS
    started = time.perf_counter()
    many_hits = evaluate_shell({"tool_name": "Bash", "tool_input": {"command": many}})
    took = time.perf_counter() - started
    if len(many_hits) != MANY_HITS_COMMAND_SCRIPTS or len(many) > SHELL_MAX_CHARS:
        failures.append("the many-hits command no longer yields %d hits within SHELL_MAX_CHARS (%d hits, %d chars)"
                        % (MANY_HITS_COMMAND_SCRIPTS, len(many_hits), len(many)))
    elif took > MANY_HITS_LIMIT_S:
        failures.append("%d A1 hits on a %d-char line took %.2fs (limit %.1fs)"
                        % (len(many_hits), len(many), took, MANY_HITS_LIMIT_S))
    # an edit is judged on the lines it adds
    for old, new, rid, want in EDIT_CASES:
        count += 1
        ev = {"tool_name": "Edit", "tool_input": {"file_path": PY, "old_string": old, "new_string": new}}
        got = any(r == rid for _rel, r, _f, _w in evaluate_tool(ev, offline=True))
        if got != want:
            failures.append("%s edit must %s: %r -> %r" % (rid, "fire" if want else "not fire", old[-40:], new[-60:]))
    for old, new, want in CPP_EDIT_CASES:
        count += 1
        ev = {"tool_name": "Edit", "tool_input": {"file_path": CLIENT, "old_string": old, "new_string": new}}
        got = any(r == "A1c" for _rel, r, _f, _w in evaluate_tool(ev, offline=True))
        if got != want:
            failures.append("A1c edit must %s: %r -> %r" % ("fire" if want else "not fire", old[-40:], new[-60:]))
    # a MultiEdit adding a soft resize fires
    count += 1
    multi = {"tool_name": "MultiEdit", "tool_input": {"file_path": PY, "edits": [
        {"old_string": "x = 1", "new_string": "x = 1\nim = im.resize((1, 1), Image.BILINEAR)"}]}}
    if not any(r == "A1b" for _rel, r, _f, _w in evaluate_tool(multi, offline=True)):
        failures.append("A1b must fire on a MultiEdit")
    # on disk: an edit elsewhere in a file that already holds a soft call never fires, an edit of that call does
    count += 2
    with tempfile.TemporaryDirectory(prefix="a1_selftest_") as tmp:
        py_path = os.path.join(tmp, "bake.py")
        cpp_dir = os.path.join(tmp, "src", "client")
        os.makedirs(cpp_dir)
        cpp_path = os.path.join(cpp_dir, "x.cpp")
        with open(py_path, "w", encoding="ascii", newline="\n") as fh:
            fh.write(py("im = im.resize((w, h), Image.BILINEAR)", "x = 1"))
        with open(cpp_path, "w", encoding="ascii", newline="\n") as fh:
            fh.write(cpp("SDL_SetTextureScaleMode(a, SDL_SCALEMODE_LINEAR);", "int x = 1;"))
        other = {"tool_name": "Edit", "tool_input": {"file_path": py_path, "old_string": "x = 1", "new_string": "x = 2"}}
        touch = {"tool_name": "Edit", "tool_input": {"file_path": py_path, "old_string": "Image.BILINEAR", "new_string": "Image.BOX"}}
        if evaluate_tool(other):
            failures.append("A1b fired on an edit away from the soft call (on-disk diff)")
        if not any(r == "A1b" for _rel, r, _f, _w in evaluate_tool(touch)):
            failures.append("A1b did not fire on an edit of the soft call (on-disk diff)")
        other = {"tool_name": "Edit", "tool_input": {"file_path": cpp_path, "old_string": "int x = 1;", "new_string": "int x = 2;"}}
        if evaluate_tool(other):
            failures.append("A1c fired on an edit away from the LINEAR line (on-disk diff)")
        count += 1
    # malformed events never raise and never fire
    for bad in ({}, {"tool_name": "Write"}, {"tool_name": "Write", "tool_input": None},
                {"tool_name": "Write", "tool_input": {"file_path": None, "content": "im.resize((1, 1), Image.BOX)"}},
                {"tool_name": "Write", "tool_input": {"file_path": 5, "content": 5}},
                {"tool_name": "Edit", "tool_input": {"file_path": PY}}, {"tool_name": "Bash", "tool_input": {"command": 5}},
                {"tool_name": "Bash", "tool_input": None}, {"tool_name": "NotebookEdit", "tool_input": {"notebook_path": PY}}):
        count += 1
        try:
            if evaluate_tool(bad, offline=True) or evaluate_shell(bad):
                failures.append("A1 fired on %r" % (bad,))
        except Exception as exc:
            failures.append("A1 raised on %r: %r" % (bad, exc))
    # hostile input stays fast: a hook past its timeout is an allow
    for name, tool, path, text in HOSTILE:
        count += 1
        started = time.perf_counter()
        evaluate_tool(as_event(path, text), offline=True)
        took = time.perf_counter() - started
        if took > HOSTILE_SECONDS:
            failures.append("A1 took %.1f s on %s (budget %.1f s)" % (took, name, HOSTILE_SECONDS))
    for name, _tool, path, text in BARE:
        count += 1
        started = time.perf_counter()
        evaluate_tool(as_event(path, text), offline=True)
        took = time.perf_counter() - started
        if took > BARE_SECONDS:
            failures.append("A1 took %.2f s on %s (budget %.1f s)" % (took, name, BARE_SECONDS))
    count += 1
    started = time.perf_counter()
    bare_hits = evaluate_shell({"tool_name": "Bash", "tool_input": {"command": BARE_SHELL}})
    if time.perf_counter() - started > BARE_SECONDS:
        failures.append("A1 shell took too long on %d bare-name calls in a heredoc" % BARE_CALLS)
    if len(bare_hits) != BARE_CALLS:
        failures.append("A1 shell found %d of %d soft calls in the bare-name heredoc" % (len(bare_hits), BARE_CALLS))
    count += 1
    started = time.perf_counter()
    evaluate_shell({"tool_name": "Bash", "tool_input": {"command": "python -c \"" + "im.resize(" * 20000 + "\""}})
    if time.perf_counter() - started > HOSTILE_SECONDS:
        failures.append("A1 shell took too long on 20000 unclosed resize calls")
    # past TEXT_MAX_CHARS a text is skipped, under it the same call is found
    count += 2
    big = "# x\n" * (TEXT_MAX_CHARS // 4 + 1)
    if evaluate_tool(as_event(PY, py("im.resize((1, 1), Image.BOX)") + big), offline=True):
        failures.append("A1 judged a Write over TEXT_MAX_CHARS")
    if not evaluate_tool(as_event(PY, py("im.resize((1, 1), Image.BOX)") + big[:len(big) // 2]), offline=True):
        failures.append("A1 skipped a Write under TEXT_MAX_CHARS")
    # the log line names the rule, the file and the mode, for a tool hit and a shell hit
    count += 2
    ev = as_event(PY, py("im = im.resize((1, 1), Image.BOX)", "im.thumbnail((8, 8))"))
    hits = evaluate_tool(ev, offline=True)
    rows = log_rows(ev, hits, [], 1)
    if sorted(r["rule"] for r in rows) != ["A1b", "A1d"] or any(r["mode"] != MODE or r["file"] != PY for r in rows):
        failures.append("A1 log rows are wrong: %r" % rows)
    sev = {"tool_name": "Bash", "tool_input": {"command": SHELL_CASES[0][0]}}
    srows = log_rows(sev, [], evaluate_shell(sev), 1)
    if [r["rule"] for r in srows] != ["A1b"] or srows[0]["file"] is not None or srows[0]["mode"] != MODE:
        failures.append("A1 shell log rows are wrong: %r" % srows)
    for rid, msg in MSG.items():
        try:
            msg.encode("ascii")
        except UnicodeEncodeError:
            failures.append("%s message is not ASCII" % rid)
    # log-only: the real ENFORCE never denies A1, a forced enforce does, once per enforced id
    count += 1
    if ENFORCE & set(MSG):
        failures.append("an A1 id is in ENFORCE; A1 is log-only")
    if decide(ev, hits, []) is not None or decide(ev, hits, [], enforce=frozenset({"W3"})) is not None:
        failures.append("A1 denied while log-only")
    out = (decide(ev, hits, [], enforce=frozenset({"A1b"})) or {}).get("hookSpecificOutput", {})
    reason = out.get("permissionDecisionReason", "")
    if out.get("permissionDecision") != "deny" or "A1b" not in reason or "A1d" in reason:
        failures.append("A1b did not deny alone when enforced")
    else:
        try:
            reason.encode("ascii")
        except UnicodeEncodeError:
            failures.append("A1 deny output is not ASCII")
    sout = (decide(sev, [], evaluate_shell(sev), enforce=frozenset({"A1b"})) or {}).get("hookSpecificOutput", {})
    if "A1b" not in sout.get("permissionDecisionReason", ""):
        failures.append("A1b shell hit did not deny when enforced")
    return count, failures
