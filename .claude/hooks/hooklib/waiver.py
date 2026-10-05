"""The one waiver parser (2026-10-05): P1 `popup-ok`, P2 `centre-ok`, A1 `scale-ok`. A waiver is a REAL line-comment
token (`//` in C++, `#` in Python; never text inside a string, a raw string or a block comment) whose leading text, after
the comment leader and optional blanks, is `<marker>:` followed by a non-blank reason. It covers the line it trails, or
a line it sits above: the scan up from the covered line walks the UNBROKEN run of comment-only lines (up to
WAIVER_COMMENT_LINES) and stops at the first line that is not one (a code line or a blank line).

A comment-only line is one whose every non-blank character belongs to a comment token: `// x`, `/* x */`, the inner and
closing lines of a multi-line block comment, and `/* x */ // popup-ok: why`. Block-comment lines carry no marker but do
not break the run. A line inside a string or raw string is code, not a comment.

`Waivers(text, lang, marker)` lexes the text once, lazily (only when a rule has a candidate hit, and only when the marker
text occurs in the file at all), so a file with no waiver costs nothing. `lang` is "cpp" or "py". The lexers are the ones
the rules already use for masking (`cpp_source.TOKEN`, `py_source.PY_TOKEN`), so a raw string spanning lines is one
string token and a `// ...` line inside it is not a comment."""
import re

from hooklib.cpp_source import TOKEN
from hooklib.py_source import PY_TOKEN

WAIVER_COMMENT_LINES = 3  # the unbroken run of comment lines above a line that may carry its waiver (the one definition)

MSG = {}  # no rule ids of its own; the collector's message loop wants the attribute

# lang -> (token regex, names of its comment groups, name of its line-comment group, the line-comment leader)
LEXERS = {"cpp": (TOKEN, ("line", "block"), "line", "//"), "py": (PY_TOKEN, ("cm",), "cm", "#")}


class Waivers:
    def __init__(self, text, lang, marker, max_above=WAIVER_COMMENT_LINES):
        self.text = text
        self.lang = lang
        self.max_above = max_above
        self.marker = marker
        self.reason = re.compile(r"\s*%s:\s*\S" % re.escape(marker))  # applied to the comment text after the leader
        self._table = None

    def table(self):
        """(set of line indexes whose line comment carries the marker with a reason, comment-only flag per line)."""
        if self._table is not None:
            return self._table
        if self.marker not in self.text:
            self._table = (frozenset(), [])  # no marker anywhere: nothing to lex
            return self._table
        regex, comment_groups, line_group, leader = LEXERS[self.lang]
        text = self.text
        marked = set()
        masked = []  # the text with every comment blanked, newlines kept: a comment-only line is blank in it
        line = 0
        pos = 0
        for m in regex.finditer(text):
            masked.append(text[pos:m.start()])
            tok = m.group(0)
            if any(m.group(g) is not None for g in comment_groups):
                masked.append(re.sub(r"[^\n]", " ", tok))
                if m.group(line_group) is not None:
                    line_no = line + text.count("\n", pos, m.start())
                    if self.reason.match(tok, len(leader)) is not None:
                        marked.add(line_no)
            else:
                masked.append(tok)
            line += text.count("\n", pos, m.end())
            pos = m.end()
        masked.append(text[pos:])
        raw_lines = text.split("\n")
        masked_lines = "".join(masked).split("\n")
        only = [bool(raw.strip()) and not code.strip() for raw, code in zip(raw_lines, masked_lines)]
        self._table = (marked, only)
        return self._table

    def covers(self, first, last=None):
        """Whether a waiver covers lines first..last: a marker comment on one of them, or in the unbroken run of
        comment-only lines (up to max_above) directly above `first`."""
        last = first if last is None else last
        marked, only = self.table()
        if not marked:
            return False
        for i in range(first, last + 1):
            if i in marked:
                return True
        j = first - 1
        while j >= 0 and first - j <= self.max_above and j < len(only) and only[j]:
            if j in marked:
                return True
            j -= 1
        return False


def for_source(src, marker):
    """The Waivers of a cpp_source.Source, built once per source and marker (a rule asks once per candidate line)."""
    cache = src.__dict__.setdefault("_waivers", {})
    if marker not in cache:
        cache[marker] = Waivers(src.text, "cpp", marker)
    return cache[marker]


# ---- self-test -------------------------------------------------------------------------------------
M = "ok-x"


def cpp_lines(*lines):
    return "\n".join(lines) + "\n"


# (language, text, first line, last line or None, covered?) - line numbers are 0-based
CASES = [
    # a reason on the line, or in the run above
    ("cpp", cpp_lines("a(); // ok-x: why"), 0, None, True),
    ("cpp", cpp_lines("// ok-x: why", "a();"), 1, None, True),
    ("cpp", cpp_lines("//ok-x: why", "a();"), 1, None, True),
    ("cpp", cpp_lines("//   ok-x:   why", "a();"), 1, None, True),
    ("cpp", cpp_lines("// ok-x: why", "// more", "a();"), 2, None, True),
    # no reason, a blank reason, the wrong leader or leading text
    ("cpp", cpp_lines("a(); // ok-x:"), 0, None, False),
    ("cpp", cpp_lines("a(); // ok-x:   "), 0, None, False),
    ("cpp", cpp_lines("// not ok-x: why", "a();"), 1, None, False),
    ("cpp", cpp_lines("/// ok-x: why", "a();"), 1, None, False),
    ("cpp", cpp_lines("/* ok-x: why */", "a();"), 1, None, False),
    # strings and raw strings are not comments
    ("cpp", cpp_lines("s = \"// ok-x: why\"; a();"), 0, None, False),
    ("cpp", cpp_lines("s = R\"(", "// ok-x: why", ")\"; a();"), 2, None, False),
    ("cpp", cpp_lines("s = R\"(", "plain", ")\"; a(); // ok-x: why"), 2, None, True),
    # adjacency: a code line, a blank line, or too many lines breaks the run
    ("cpp", cpp_lines("// ok-x: why", "b();", "a();"), 2, None, False),
    ("cpp", cpp_lines("// ok-x: why", "", "a();"), 2, None, False),
    ("cpp", cpp_lines("// ok-x: why", "// 1", "// 2", "// 3", "a();"), 4, None, False),
    ("cpp", cpp_lines("// ok-x: why", "// 1", "// 2", "a();"), 3, None, True),
    # a block comment line is a comment line: it keeps the run going and may share a line with the marker comment
    ("cpp", cpp_lines("// ok-x: why", "/* note */", "a();"), 2, None, True),
    ("cpp", cpp_lines("// ok-x: why", "/* two", "   lines */", "a();"), 3, None, True),
    ("cpp", cpp_lines("/* x */ // ok-x: why", "a();"), 1, None, True),
    ("cpp", cpp_lines("/* x */ // ok-x:", "a();"), 1, None, False),
    ("cpp", cpp_lines("/* x */ b(); // ok-x: why", "a();"), 1, None, False),
    ("cpp", cpp_lines("// ok-x: why", "/* x */ b();", "a();"), 2, None, False),
    ("cpp", cpp_lines("// ok-x: why", "s = \"x\"; // note", "a();"), 2, None, False),
    # a call that spans lines is covered by a marker on any of them
    ("cpp", cpp_lines("a(", "  b, // ok-x: why", "  c);"), 0, 2, True),
    ("cpp", cpp_lines("a(", "  b,", "  c);"), 0, 2, False),
    # Python
    ("py", "x = f()  # ok-x: why\n", 0, None, True),
    ("py", "# ok-x: why\nx = f()\n", 1, None, True),
    ("py", "x = f()  # ok-x:\n", 0, None, False),
    ("py", "# not ok-x: why\nx = f()\n", 1, None, False),
    ("py", "s = '# ok-x: why'; x = f()\n", 0, None, False),
    ("py", "s = '''\n# ok-x: why\n'''; x = f()\n", 2, None, False),
    ("py", "# ok-x: why\ny = 1\nx = f()\n", 2, None, False),
    ("py", "# ok-x: why\n# note\nx = f()\n", 2, None, True),
    ("py", "// ok-x: why\nx = f()\n", 1, None, False),
    # no marker text at all: nothing is lexed
    ("cpp", cpp_lines("a();"), 0, None, False),
]


def run_self_test():
    """(case count, [failure, ...]): the table, the cache, the lazy lexing, a hostile text."""
    import time
    failures = []
    for lang, text, first, last, want in CASES:
        got = Waivers(text, lang, M).covers(first, last)
        if got != want:
            failures.append("waiver must %s: %s %r lines %d-%s" % ("cover" if want else "not cover", lang, text[:60], first, last))
    count = len(CASES)
    # the run limit is the constant, and a smaller limit is honoured
    count += 3
    run = "// ok-x: why\n" + "// n\n" * (WAIVER_COMMENT_LINES - 1) + "a();\n"
    if not Waivers(run, "cpp", M).covers(WAIVER_COMMENT_LINES):
        failures.append("the run at WAIVER_COMMENT_LINES was not honoured")
    if Waivers(run, "cpp", M, max_above=1).covers(WAIVER_COMMENT_LINES):
        failures.append("max_above=1 did not shorten the run")
    if Waivers("// ok-x: why\na();\n", "cpp", M).covers(5):
        failures.append("a line past the end of the text was covered")
    # for_source builds one Waivers per source and marker; a text with no marker is never lexed
    count += 3

    class Holder:
        text = "a();\n// ok-x: why\nb();\n"
    holder = Holder()
    first = for_source(holder, M)
    if for_source(holder, M) is not first or for_source(holder, "other") is first:
        failures.append("for_source did not cache per marker")
    if not first.covers(2):
        failures.append("for_source waiver did not cover the line below")
    bare = Waivers("a();\n" * 50_000, "cpp", M)
    bare.covers(10)
    if bare.table() != (frozenset(), []):
        failures.append("a text with no marker was lexed")
    # hostile: a 200k-line text with one marker is judged fast
    count += 1
    big = "int a = 0;\n" * 200_000 + "// ok-x: why\nb();\n"
    began = time.perf_counter()
    covered = Waivers(big, "cpp", M).covers(200_001)
    if time.perf_counter() - began > 3.0:
        failures.append("a 200k-line text took over 3 s")
    if not covered:
        failures.append("the waiver at the end of a 200k-line text was missed")
    return count, failures
