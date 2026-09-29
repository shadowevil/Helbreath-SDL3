"""C1n, C1d - indentation means scope (RULES.md sect. 1)."""
import re

from hooklib.cpp_source import indent_of, rule, run_case_table
from hooklib.fixtures import C, W

MSG = {
    "C1n": "Namespace body not indented. Indentation means scope (user rule 2026-09-28, "
           "formatting-and-naming.md sect. 2): indent everything inside `namespace x {` one tab.",
    "C1d": "Double indent. One tab per scope entered, never two (user rule 2026-09-28, sect. 2): "
           "indent this line exactly one tab past the line that opened its block.",
}


NS_LINE = re.compile(r"^\s*(?:inline\s+)?namespace\b(?!.*=)[^;]*$")


@rule("C1n")
def r_namespace_indent(src):
    out = []
    for i, c in enumerate(src.code):
        if not NS_LINE.match(c) or c.strip().startswith("using"):
            continue
        base = indent_of(src.raw[i])
        if base is None:
            continue
        if "{" in c:
            brace = i
            if c.rstrip()[-1:] != "{":
                continue
        else:
            brace = src.next_nonblank(i)
            if brace is None or src.code[brace].strip() != "{":
                continue
        k = src.next_nonblank(brace)
        if k is None or src.raw[k].strip().startswith("}"):
            continue
        ind = indent_of(src.raw[k])
        if ind is not None and ind <= base and src.is_changed(k):
            out.append((k, src.raw[k]))
    return out


@rule("C1d")
def r_double_indent(src):
    out = []
    for i, c in enumerate(src.code):
        cs = c.rstrip()
        if not cs.endswith("{") or src.pre[i] or cs.endswith("\\"):
            continue
        base = indent_of(src.raw[i])
        if base is None:
            continue
        k = src.next_nonblank(i)
        if k is None:
            continue
        ind = indent_of(src.raw[k])
        if ind is not None and ind > base + 1 and src.is_changed(k):
            out.append((k, src.raw[k]))
    return out


# (rule, path, text, must fire)
CASES = [
    ("C1n", W, "#pragma once\n\nnamespace hb::shared\n{\nint x = 0;\n}\n", True),
    ("C1n", W, "#pragma once\n\nnamespace hb::shared\n{\n\tint x = 0;\n}\n", False),
    ("C1n", C, "namespace\n{\n\tconstexpr int a = 0;\n}\n", False),
    ("C1n", C, "namespace hb::client {\nvoid f();\n}\n", True),
    ("C1n", C, "namespace fs = std::filesystem;\nint g();\n", False),
    ("C1d", C, "void f()\n{\n\t\tint x = 0;\n}\n", True),
    ("C1d", C, "void f()\n{\n\tif (a)\n\t{\n\t\tg();\n\t}\n}\n", False),
    ("C1d", C, "void f()\n{\n\tcall(a,\n\t\t\tb, [&]() {\n\t\treturn 0;\n\t});\n}\n", False),
]


def run_self_test():
    return run_case_table(__name__, MSG, CASES)
