"""C8 - anonymous namespaces (RULES.md sect. 8)."""
import re

from hooklib.cpp_source import rule, run_case_table
from hooklib.fixtures import C

MSG = {
    "C8": "Anonymous namespace. Used VERY sparingly (user rule 2026-09-28, sect. 8): make the helper a "
          "private method and the constant a header constant, or state the reason at the site.",
}


@rule("C8")
def r_anon_namespace(src):
    out = []
    for i, c in enumerate(src.code):
        if re.match(r"^\s*(?:inline\s+)?namespace\s*(?:\{.*)?$", c) and src.is_changed(i):
            out.append((i, src.raw[i]))
    return out


# (rule, path, text, must fire)
CASES = [
    ("C8", C, "namespace\n{\n\tint helper() { return 0; }\n}\n", True),
    ("C8", C, "namespace {\n}\n", True),
    ("C8", C, "namespace hb::client\n{\n}\n", False),
]


def run_self_test():
    return run_case_table(__name__, MSG, CASES)
