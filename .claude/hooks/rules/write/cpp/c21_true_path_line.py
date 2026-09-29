"""C21 - the true path on its own line (RULES.md sect. 21)."""
import re

from hooklib.cpp_source import evaluate_event, rule, run_case_table
from hooklib.fixtures import C

MSG = {
    "C21": "Control body on the header's line. The true path goes on its own line so a breakpoint can sit "
           "on it alone (user rule 2026-09-28, formatting-and-naming.md sect. 2): move the body of this "
           "if / else if / else / for / while to the next line. A braced one-liner `if (x) { y; }` counts "
           "too - its body still shares the condition's line. Braces stay optional; placement is free.",
}


CONTROL_KW = re.compile(r"(?<![\w#])(if|for|while|else)\b")
IF_CONSTEXPR = re.compile(r"^\s*constexpr\b")
LEADING_ATTR = re.compile(r"^(?:\[\[[^\]]*\]\]\s*)+")
HEADER_SCAN_MAX = 24  # lines a multi-line condition may span before the scan gives up


def pre_continued(src):
    """src.pre plus the backslash-continued lines of a multi-line directive (macro bodies)."""
    out = list(src.pre)
    for i in range(1, len(out)):
        if out[i - 1] and src.raw[i - 1].rstrip().endswith("\\"):
            out[i] = True
    return out


def close_paren(src, ln, col, pre):
    """(line, column after it) of the ')' matching the '(' at src.code[ln][col], or None."""
    depth = 0
    for j in range(ln, min(len(src.code), ln + HEADER_SCAN_MAX)):
        if j != ln and pre[j]:
            continue
        line = src.code[j]
        for k in range(col if j == ln else 0, len(line)):
            if line[k] == "(":
                depth += 1
            elif line[k] == ")":
                depth -= 1
                if depth == 0:
                    return j, k + 1
    return None


def body_on_line(rest):
    """Whether `rest`, the code after a control header on its line, holds the body."""
    rest = LEADING_ATTR.sub("", rest.strip()).strip()
    if not rest or rest == ";":
        return False  # body below, or an empty statement (a do/while tail, a spin loop)
    if rest.startswith("{"):
        inner = rest[1:].strip()
        return bool(inner) and not inner.startswith("}")  # `{` alone or `{}` is fine
    return True


@rule("C21")
def r_true_path_line(src):
    out = []
    pre = pre_continued(src)
    for i, c in enumerate(src.code):
        if pre[i]:
            continue
        for m in CONTROL_KW.finditer(c):
            kw = m.group(1)
            if kw == "else":
                rest = c[m.end():]
                if re.match(r"\s*if\b", rest) or not body_on_line(rest):
                    continue
                end = i
            else:
                col = m.end()
                if kw == "if":
                    cm = IF_CONSTEXPR.match(c[col:])
                    col += cm.end() if cm else 0
                col += len(c[col:]) - len(c[col:].lstrip())
                if c[col:col + 1] != "(":
                    continue
                found = close_paren(src, i, col, pre)
                if found is None:
                    continue
                end, after = found
                if not body_on_line(src.code[end][after:]):
                    continue
            if any(src.is_changed(j) for j in range(i, end + 1)):
                out.append((end, src.raw[end]))
    return out


# (rule, path, text, must fire)
CASES = [
    # C21 must fire: a body sharing its control header's line
    ("C21", C, "bool f()\n{\n\tif (ptr == nullptr) return false;\n}\n", True),
    ("C21", C, "void f()\n{\n\tif (x) { y(); }\n}\n", True),
    ("C21", C, "void f()\n{\n\tif (a)\n\t\tg();\n\telse return;\n}\n", True),
    ("C21", C, "void f()\n{\n\tif (a) {\n\t\tg();\n\t} else h();\n}\n", True),
    ("C21", C, "void f()\n{\n\tif (a)\n\t\tg();\n\telse if (b) h();\n}\n", True),
    ("C21", C, "void f()\n{\n\tfor (auto& e : v) g(e);\n}\n", True),
    ("C21", C, "void f()\n{\n\twhile (running) tick();\n}\n", True),
    ("C21", C, "void f()\n{\n\tfor (;;) tick();\n}\n", True),
    ("C21", C, "void f()\n{\n\tif (a &&\n\t\tb) return;\n}\n", True),
    ("C21", C, "void f()\n{\n\tif constexpr (k) g();\n}\n", True),
    ("C21", C, "auto f = [&](int x) { if (x) return 1; return 0; };\n", True),
    # C21 must not fire
    ("C21", C, "void f()\n{\n\t// if (x) return; while (y) z();\n\tg();\n}\n", False),
    ("C21", C, "void f()\n{\n\tlog::info(\"if (x) return; else y(); for (;;) z();\");\n}\n", False),
    ("C21", C, "#if DEF_X\n#define GUARD(x) if (!(x)) return false;\n#endif\n", False),
    ("C21", C, "#define GUARD(x) \\\n\tif (!(x)) return false;\n", False),
    ("C21", C, "void f()\n{\n\tfor (;\n\t\t;\n\t\t)\n\t\ttick();\n}\n", False),
    ("C21", C, "void f()\n{\n\tfor (int i = 0;\n\t\ti < n;\n\t\t++i)\n\t{\n\t\tg(i);\n\t}\n}\n", False),
    ("C21", C, "auto f = [&](int x) { return x; };\n", False),
    ("C21", C, "void f()\n{\n\tdo\n\t{\n\t\tg();\n\t} while (x);\n}\n", False),
    ("C21", C, "void f()\n{\n\tif (a)\n\t\tg();\n\telse if (b)\n\t\th();\n\telse\n\t\tk();\n}\n", False),
    ("C21", C, "void f()\n{\n\tif (x) {\n\t\ty();\n\t} else {\n\t\tz();\n\t}\n}\n", False),
    ("C21", C, "void f()\n{\n\twhile (poll());\n\tfor (;;) {}\n}\n", False),
    ("C21", C, "void f()\n{\n\tif (std::any_of(v.begin(), v.end(), [](int e) { return e > 0; }))\n\t\tg();\n}\n",
     False),
    ("C21", C, "void f()\n{\n\tif (x) [[likely]]\n\t\tg();\n\tstd::enable_if_t<b> m_while = e_for(a);\n}\n", False),
]


def run_self_test():
    """(case count, [failure, ...]): CASES, then the snippet-edit check - a kept one-line if is not
    the edit's; an added one is."""
    n_cases, failures = run_case_table(__name__, MSG, CASES)
    ev = {"tool_name": "Edit", "tool_input": {"file_path": "C:/x/Helbreath/src/client/a.cpp",
          "old_string": "short a = 0;\nint b = 0;", "new_string": "short a = 0;\nint b = 1;"}}
    # C21: a kept one-line if is not the edit's; an added one is
    ev["tool_input"].update(old_string="if (a) return;\nint b = 0;", new_string="if (a) return;\nint b = 1;")
    _src, hits = evaluate_event(ev, offline=True)
    if any(r == "C21" for r, _ in hits):
        failures.append("C21: snippet edit flagged a kept line")
    ev["tool_input"]["new_string"] = "if (a) return;\nif (b) return;"
    _src, hits = evaluate_event(ev, offline=True)
    if not any(r == "C21" and [ln for ln, _ in f] == [1] for r, f in hits):
        failures.append("C21: snippet edit missed an added line, or flagged the kept one")
    return n_cases, failures
