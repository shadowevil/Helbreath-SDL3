"""C5p, C5i - pragma first, includes at the top (RULES.md sect. 5)."""
import re

from hooklib.cpp_source import rule, run_case_table
from hooklib.fixtures import C, W

MSG = {
    "C5p": "Header does not open with #pragma once. `#pragma once` comes first, then every include "
           "(user rule 2026-09-28, sect. 4).",
    "C5i": "#include below code. All includes sit in one block at the top, after #pragma once "
           "(user rule 2026-09-28, sect. 4): move it up.",
}


@rule("C5p", needs="whole")
def r_pragma_first(src):
    if not src.is_header or src.low.endswith(".inl") or src.tool != "Write":
        return []
    for i, c in enumerate(src.code):
        if not c.strip():
            continue
        if re.match(r"^\s*#\s*pragma\s+once\b", c):
            return []
        return [(i, src.raw[i])]
    return []


INCLUDE = re.compile(r"^\s*#\s*include\b")


@rule("C5i")
def r_include_after_code(src):
    out = []
    seen_code = False
    for i, c in enumerate(src.code):
        s = c.strip()
        if not s:
            continue
        if src.pre[i]:
            if seen_code and INCLUDE.match(c) and src.is_changed(i):
                out.append((i, src.raw[i]))
            continue
        seen_code = True
    return out


# (rule, path, text, must fire)
CASES = [
    ("C5p", W, "#include <vector>\n#pragma once\n", True),
    ("C5p", W, "#ifndef X_H\n#define X_H\n#endif\n", True),
    ("C5p", W, "// short note\n#pragma once\n\n#include <vector>\n", False),
    ("C5i", C, "#include \"a.h\"\n\nint x = 0;\n#include \"b.h\"\n", True),
    ("C5i", C, "#include \"a.h\"\n#ifdef _WIN32\n#include <windows.h>\n#endif\n\nint x = 0;\n#if DEF_X\nint y = 0;\n#endif\n", False),
]


def run_self_test():
    return run_case_table(__name__, MSG, CASES)
