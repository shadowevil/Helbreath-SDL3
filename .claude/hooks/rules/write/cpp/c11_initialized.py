"""C11 - initialized where declared (RULES.md sect. 11)."""
import re

from hooklib.cpp_source import NOT_TYPES, rule, run_case_table
from hooklib.fixtures import C

MSG = {
    "C11": "Variable declared without an initializer. Initialize every variable where declared "
           "(= 0, = nullptr, {} or the named default; user rule 2026-09-28, sect. 3).",
}


FUND = r"(?:(?:unsigned|signed)\s+)?(?:bool|char|short|int|long|long\s+long|float|double|size_t|std::size_t|" \
       r"std::u?int(?:8|16|32|64)_t|u?int(?:8|16|32|64)_t|std::byte|DWORD|WORD|BYTE)(?:\s+(?:int|long))?"
UNINIT_FUND = re.compile(r"^\s*(?:(?:static|const|volatile|mutable|inline|thread_local)\s+)*" + FUND +
                         r"\s*\**\s+\**\s*\w+(?:\s*\[[^\]]*\])*(?:\s*,\s*\**\s*\w+(?:\s*\[[^\]]*\])*)*\s*;")
UNINIT_PTR = re.compile(r"^\s*(?:const\s+)?([A-Za-z_][\w:]*(?:<[^;()=]*>)?)\s*\*+\s*(?:const\s+)?\w+\s*;")
UNINIT_ARRAY = re.compile(r"^\s*(?:static\s+)?std::array\s*<\s*" + FUND + r"\s*\*?\s*,[^;=]*>\s*\w+\s*;")


@rule("C11")
def r_uninitialized(src):
    out = []
    for i, c in enumerate(src.code):
        if not src.is_changed(i) or src.pre[i] or re.search(r"\bextern\b|\btypedef\b", c):
            continue
        if src.scope and "enum" in src.scope[i]:
            continue
        m = UNINIT_PTR.match(c)
        if UNINIT_FUND.match(c) or UNINIT_ARRAY.match(c) or (m and m.group(1) not in NOT_TYPES):
            out.append((i, src.raw[i]))
    return out


# (rule, path, text, must fire)
CASES = [
    ("C11", C, "void f()\n{\n\tint count;\n}\n", True),
    ("C11", C, "struct s\n{\n\tstd::uint8_t cKey;\n\tentity* m_owner;\n};\n", True),
    ("C11", C, "void f()\n{\n\tint count = 0;\n\tentity* e = nullptr;\n\tstd::string name;\n\treturn *p;\n}\n", False),
    ("C11", C, "void f(int a,\n\tint b);\n", False),
]


def run_self_test():
    return run_case_table(__name__, MSG, CASES)
