"""C2 - short comments (RULES.md sect. 2)."""
import re

from hooklib.cpp_source import rule, run_case_table
from hooklib.fixtures import C

MSG = {
    "C2": "Comment of 3+ lines. Comments are a line or two (user rule 2026-09-28, code-structure.md "
          "sect. 7): move rationale to the design docs or changelog, or rewrite the code so it reads.",
}


DIVIDER = re.compile(r"^//\s*[=\-*/#~_+]{3,}\s*$")


@rule("C2")
def r_long_comment(src):
    out = []
    run = []

    def flush():
        if len(run) >= 3 and any(src.is_changed(j) for j in run):
            out.append((run[0], src.raw[run[0]]))

    for i, raw in enumerate(src.raw):
        s = raw.strip()
        is_comment = src.has_comment[i] and not src.code[i].strip() and s
        if is_comment and s.startswith("//") and not DIVIDER.match(s):
            run.append(i)
            continue
        if is_comment and not s.startswith("//") and not DIVIDER.match(s) and not s.startswith("/*"):
            run.append(i)  # inside a /* */ block
            continue
        if is_comment and s.startswith("/*") and not s.rstrip().endswith("*/"):
            flush()
            run = [i]
            continue
        flush()
        run = []
    flush()
    return out


# (rule, path, text, must fire)
CASES = [
    ("C2", C, "// one\n// two\n// three\nint x = 0;\n", True),
    ("C2", C, "// one\n// two\nint x = 0;\n", False),
    ("C2", C, "//=====\n// Combat\n//=====\nint x = 0;\n", False),
    ("C2", C, "/* a\n b\n c */\nint x = 0;\n", True),
    ("C2", C, "int x = 0; // a\nint y = 0; // b\nint z = 0; // c\n", False),
]


def run_self_test():
    return run_case_table(__name__, MSG, CASES)
