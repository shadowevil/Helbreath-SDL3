"""C17 - no raw arrays (RULES.md sect. 17)."""
import re

from hooklib.cpp_source import NOT_TYPES, rule, run_case_table
from hooklib.fixtures import C

MSG = {
    "C17": "Raw [] array. Use std::array for a fixed size (layout-identical, fine in wire structs), "
           "else std::vector or a map (user rule 2026-09-28, sect. 8).",
}


QUAL = r"(?:(?:static|const|constexpr|inline|mutable|thread_local|volatile|extern|unsigned|signed)\s+)*"
RAW_ARR_DECL = re.compile(r"^\s*" + QUAL + r"([A-Za-z_][\w:]*(?:<[^;()]*>)?)\s*[*&]*\s+[*&]*\s*([A-Za-z_]\w*)\s*\[[^\]]*\]\s*(?:\[[^\]]*\]\s*)*(?:=|;|\{)")
RAW_ARR_PARAM = re.compile(r"[(,]\s*" + QUAL + r"([A-Za-z_][\w:]*(?:<[^;()]*>)?)\s*[*&]*\s+[*&]*\s*([A-Za-z_]\w*)\s*\[[^\]]*\]\s*[,)]")


@rule("C17")
def r_raw_array(src):
    out = []
    for i, c in enumerate(src.code):
        if not src.is_changed(i) or src.pre[i]:
            continue
        if re.search(r"\b(?:w?main|WinMain)\s*\(", c):
            continue
        for rx in (RAW_ARR_DECL, RAW_ARR_PARAM):
            m = rx.search(c)
            if m and m.group(1) not in NOT_TYPES and m.group(2) not in NOT_TYPES:
                out.append((i, src.raw[i]))
                break
    return out


# (rule, path, text, must fire)
CASES = [
    ("C17", C, "int values[4] = {};\n", True),
    ("C17", C, "std::unique_ptr<entity> m_entities[max_entities];\n", True),
    ("C17", C, "void f(int values[], int n);\n", True),
    ("C17", C, "void f()\n{\n\treturn m_items[i];\n\tx[i] = 0;\n\tdelete[] p;\n\tauto [a, b] = g();\n}\n", False),
    ("C17", C, "std::array<int, 4> values = {};\nauto f = [&](int a) { return a; };\n", False),
    ("C17", C, "int main(int argc, char* argv[])\n{\n}\n", False),
]


def run_self_test():
    return run_case_table(__name__, MSG, CASES)
