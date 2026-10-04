"""The Python side of a Write/Edit or an inline script: comments and string contents masked (positions and
line breaks kept), the call-argument scanner, and the line map. Only the PIL/OpenCV resize rule (A1) uses
it so far; it is a lexer-light helper, never a parser: anything it cannot read it reports as "unknown" and
the rule stays quiet."""
import re
from bisect import bisect_right

ARGS_MAX_CHARS = 4000  # a call whose argument list is longer than this is not read

PY_TOKEN = re.compile(
    r"(?P<tq>(?<![\w])[rbfuRBFU]{0,2}(?P<q>\"\"\"|''')(?:[^\\]|\\.)*?(?:(?P=q)|\Z))"
    r"|(?P<sq>(?<![\w])[rbfuRBFU]{0,2}(?:\"(?:\\.|[^\"\\\n])*\"?|'(?:\\.|[^'\\\n])*'?))"
    r"|(?P<cm>\#[^\n]*)",
    re.S)


def mask_python(text):
    """The text with every comment and every string (quotes included) blanked to spaces; the length and
    every line break are kept, so an offset or a line index in the result is the same in the original."""
    out = []
    pos = 0
    for m in PY_TOKEN.finditer(text):
        out.append(text[pos:m.start()])
        tok = m.group(0)
        out.append(re.sub(r"[^\n]", " ", tok))
        pos = m.end()
    out.append(text[pos:])
    return "".join(out)


def line_starts(text):
    """Offsets at which each line of text starts; with line_of() it maps an offset to a line index."""
    starts = [0]
    for m in re.finditer("\n", text):
        starts.append(m.end())
    return starts


def line_of(starts, offset):
    return bisect_right(starts, offset) - 1


def call_args(text, open_paren):
    """(argument text, offset just past the closing paren) for the call whose '(' sits at open_paren, or
    None when it is not closed within ARGS_MAX_CHARS."""
    depth = 0
    limit = min(len(text), open_paren + ARGS_MAX_CHARS)
    for i in range(open_paren, limit):
        c = text[i]
        if c in "([{":
            depth += 1
        elif c in ")]}":
            depth -= 1
            if depth == 0:
                return text[open_paren + 1:i], i + 1
    return None


def split_args(args):
    """The top-level comma-separated arguments of a call's argument text, as (keyword or None, value)."""
    parts = []
    depth = 0
    quote = ""
    start = 0
    for i, c in enumerate(args):
        if quote:
            if c == quote:
                quote = ""
        elif c in "\"'":
            quote = c
        elif c in "([{":
            depth += 1
        elif c in ")]}":
            depth -= 1
        elif c == "," and depth == 0:
            parts.append(args[start:i])
            start = i + 1
    parts.append(args[start:])
    out = []
    for part in parts:
        part = part.strip()
        if not part:
            continue
        m = re.match(r"([A-Za-z_]\w*)\s*=(?!=)\s*(.*)$", part, re.S)
        out.append((m.group(1), m.group(2).strip()) if m else (None, part))
    return out
