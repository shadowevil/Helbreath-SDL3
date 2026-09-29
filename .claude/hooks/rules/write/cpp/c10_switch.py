"""C10r, C10b - no large switches, no raw case values (RULES.md sect. 10)."""
import re

from hooklib.cpp_source import rule, run_case_table
from hooklib.fixtures import C

MSG = {
    "C10r": "switch case on a raw value. Switch on an enum, never a raw number or char "
            "(user rule 2026-09-28, sect. 9).",
    "C10b": "Large switch case body. In a large switch a case calls one named function plus its "
            "break/return (user rule 2026-09-28, sect. 9): extract the body.",
}


# a numeric label only: a char label ('\n' in a text escaper) has no enum to switch on
CASE_RAW = re.compile(r"\bcase\s+\(?\s*[-+]?\s*\d")


@rule("C10r")
def r_case_raw(src):
    return [(i, src.raw[i]) for i, c in enumerate(src.code) if CASE_RAW.search(c) and src.is_changed(i)]


CASE_LABEL = re.compile(r"^\s*(?:case\b(?:[^:]|::)*|default\s*):(?!:)")
LARGE_SWITCH_CASES = 4
CASE_BODY_MAX = 2


@rule("C10b")
def r_large_case(src):
    out = []
    for i, kind in src.brace_kind.items():
        if kind != "switch":
            continue
        depth = len(src.scope[i]) + 1
        labels = []
        end = len(src.code)
        for j in range(i + 1, len(src.code)):
            sc = src.scope[j]
            if len(sc) < depth:
                end = j
                break
            if len(sc) == depth and sc[-1] == "switch" and CASE_LABEL.match(src.code[j]):
                labels.append(j)
        if len(labels) < LARGE_SWITCH_CASES:
            continue
        for a, b in zip(labels, labels[1:] + [end]):
            body = []
            for j in range(a, b):
                s = src.code[j].strip()
                if j == a:
                    s = CASE_LABEL.sub("", src.code[j]).strip()
                if not s or s in ("{", "}", "break;", "[[fallthrough]];", "};") or src.pre[j]:
                    continue
                if CASE_LABEL.match(src.code[j]) and j != a:
                    continue
                body.append(j)
            if len(body) > CASE_BODY_MAX and any(src.is_changed(j) for j in range(a, b)):
                out.append((a, src.raw[a]))
    return out


# (rule, path, text, must fire)
CASES = [
    ("C10r", C, "switch (v)\n{\ncase 3:\n\tbreak;\ndefault:\n\tbreak;\n}\n", True),
    ("C10r", C, "switch (c)\n{\ncase '\\n':\n\tbreak;\n}\n", False),
    ("C10r", C, "switch (v)\n{\ncase (-1):\n\tbreak;\n}\n", True),
    ("C10r", C, "switch (k)\n{\ncase kind::walk:\n\tbreak;\ncase hb::limit + 1:\n\tbreak;\n}\n", False),
    ("C10b", C, "void f()\n{\n\tswitch (k)\n\t{\n\tcase a::x:\n\t\tp();\n\t\tq();\n\t\tr();\n\t\tbreak;\n"
                "\tcase a::y:\n\t\tbreak;\n\tcase a::z:\n\t\tbreak;\n\tdefault:\n\t\tbreak;\n\t}\n}\n", True),
    ("C10b", C, "void f()\n{\n\tswitch (k)\n\t{\n\tcase a::x:\n\t\thandle_x();\n\t\tbreak;\n"
                "\tcase a::y:\n\t\treturn handle_y();\n\tcase a::z:\n\t\tbreak;\n\tdefault:\n\t\tbreak;\n\t}\n}\n", False),
    ("C10b", C, "void f()\n{\n\tswitch (k)\n\t{\n\tcase a::x:\n\t\tp();\n\t\tq();\n\t\tr();\n\t\tbreak;\n"
                "\tdefault:\n\t\tbreak;\n\t}\n}\n", False),
]


def run_self_test():
    return run_case_table(__name__, MSG, CASES)
