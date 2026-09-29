"""C7h, C7c - using namespace (RULES.md sect. 7)."""
import re

from hooklib.cpp_source import indent_of, rule, run_case_table
from hooklib.fixtures import C, W

MSG = {
    "C7h": "`using namespace` in a header. Never in a header (sect. 4): qualify the names.",
    "C7c": "`using namespace` at file or namespace scope in a .cpp. Only inside the one function that "
           "needs it, ideally not at all (user rule 2026-09-28, sect. 4).",
}


USING_NS = re.compile(r"^\s*using\s+namespace\b")


@rule("C7h")
def r_using_in_header(src):
    if not src.is_header:
        return []
    return [(i, src.raw[i]) for i, c in enumerate(src.code) if USING_NS.search(c) and src.is_changed(i)]


@rule("C7c")
def r_using_file_scope(src):
    if not src.is_source:
        return []
    out = []
    for i, c in enumerate(src.code):
        if not USING_NS.search(c) or not src.is_changed(i):
            continue
        if src.in_function(i):
            continue
        if src.scope_known[i] or indent_of(src.raw[i]) == 0:
            out.append((i, src.raw[i]))
    return out


# (rule, path, text, must fire)
CASES = [
    ("C7h", W, "#pragma once\nnamespace a\n{\n\tusing namespace std::chrono;\n}\n", True),
    ("C7h", W, "#pragma once\nusing clock_type = std::chrono::steady_clock;\n", False),
    ("C7c", C, "#include \"a.h\"\nusing namespace hb::shared;\n", True),
    ("C7c", C, "namespace hb::client\n{\n\tusing namespace std::chrono;\n}\n", True),
    ("C7c", C, "void f()\n{\n\tusing namespace std::chrono_literals;\n\tg(1s);\n}\n", False),
    ("C7c", C, "using std::string;\n", False),
]


def run_self_test():
    return run_case_table(__name__, MSG, CASES)
