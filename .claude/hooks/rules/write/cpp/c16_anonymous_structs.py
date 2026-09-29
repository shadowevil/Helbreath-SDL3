"""C16 - no anonymous C-style structs (RULES.md sect. 16)."""
import re

from hooklib.cpp_source import rule, run_case_table
from hooklib.fixtures import C

MSG = {
    "C16": "Anonymous C-style struct. Every struct is a named type; no `typedef struct` "
           "(user rule 2026-09-28, sect. 8).",
}


@rule("C16")
def r_anon_struct(src):
    out = []
    for i, c in enumerate(src.code):
        if not src.is_changed(i):
            continue
        s = c.strip()
        hit = re.search(r"\btypedef\s+(?:struct|union)\b", c) or re.search(r"\b(?:struct|union)\s*\{", c)
        if not hit and re.search(r"(?:^|[^\w])(?:struct|union)$", s):
            k = src.next_nonblank(i)
            hit = k is not None and src.code[k].strip().startswith("{")
        if hit:
            out.append((i, src.raw[i]))
    return out


# (rule, path, text, must fire)
CASES = [
    ("C16", C, "typedef struct\n{\n\tint a = 0;\n} row;\n", True),
    ("C16", C, "struct outer\n{\n\tstruct\n\t{\n\t\tint a = 0;\n\t} inner;\n};\n", True),
    ("C16", C, "struct row\n{\n\tint a = 0;\n};\n", False),
]


def run_self_test():
    return run_case_table(__name__, MSG, CASES)
