"""C3 - constant placement (RULES.md sect. 3)."""
import re

from hooklib.cpp_source import CONST_VAR, rule, run_case_table
from hooklib.fixtures import C

MSG = {
    "C3": "Constant declared in a .cpp. A class-only constant is a private static constexpr in the "
          "class's header; a shared one sits at the top of its owning header (user rule 2026-09-28, sect. 3).",
}


CONSTEXPR_VAR = re.compile(r"^\s*(?:(?:static|inline|const|thread_local)\s+)*constexpr\s+(?:(?:static|inline|const)\s+)*"
                           r"[^=({;]*?\b\w+\s*(?:\[[^\]]*\]\s*)?(?:=|\{|;)")


@rule("C3")
def r_constant_in_cpp(src):
    if not src.is_source:
        return []
    out = []
    for i, c in enumerate(src.code):
        if not src.is_changed(i) or src.pre[i]:
            continue
        if CONSTEXPR_VAR.match(c) and not re.search(r"\bif\s+constexpr\b", c):
            out.append((i, src.raw[i]))
        elif CONST_VAR.match(c) and src.scope_known[i] and not src.in_function(i) and \
                "class" not in src.scope[i]:
            out.append((i, src.raw[i]))
    return out


# (rule, path, text, must fire)
CASES = [
    ("C3", C, "constexpr int max_items = 50;\n", True),
    ("C3", C, "void f()\n{\n\tstatic constexpr std::string_view name = \"x\";\n}\n", True),
    ("C3", C, "void f()\n{\n\tif constexpr (a)\n\t{\n\t}\n}\n", False),
    ("C3", C, "constexpr int twice(int v)\n{\n\treturn v + v;\n}\n", False),
    ("C3", "src/shared/x.h", "constexpr int max_items = 50;\n", False),
    ("C3", C, "static const int limit = 5;\n", True),
    ("C3", C, "void f()\n{\n\tconst int v = g();\n}\n", False),
]


def run_self_test():
    return run_case_table(__name__, MSG, CASES)
