"""C4 - types and class state in headers (RULES.md sect. 4)."""
import re

from hooklib.cpp_source import rule, run_case_table
from hooklib.fixtures import C

MSG = {
    "C4": "Struct or class defined in a .cpp. Types and class state live in the header, in the namespace "
          "and class (user rule 2026-09-28, code-structure.md sect. 4); argue any exception at the site.",
}


@rule("C4")
def r_type_in_cpp(src):
    if not src.is_source:
        return []
    out = []
    for i, kind in src.brace_kind.items():
        if kind != "class":
            continue
        # report the line naming the type: this one or the nearest code line above
        j = i
        while j >= 0 and not re.search(r"\b(class|struct|union)\b", src.code[j]):
            j -= 1
            if i - j > 3:
                j = i
                break
        if src.is_changed(j) or src.is_changed(i):
            out.append((j, src.raw[j]))
    return out


# (rule, path, text, must fire)
CASES = [
    ("C4", C, "struct row\n{\n\tint a = 0;\n};\n", True),
    ("C4", C, "namespace\n{\n\tclass helper : public base\n\t{\n\t};\n}\n", True),
    ("C4", C, "struct row;\nvoid f(struct row& r)\n{\n}\n", False),
    ("C4", C, "enum class kind : int\n{\n\ta,\n};\n", False),
    ("C4", "src/shared/x.h", "struct row\n{\n\tint a = 0;\n};\n", False),
]


def run_self_test():
    return run_case_table(__name__, MSG, CASES)
