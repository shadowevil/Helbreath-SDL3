"""C12 - no magic numbers or values (RULES.md sect. 12)."""
import re

from hooklib.cpp_source import CONST_VAR, rule, run_case_table
from hooklib.fixtures import C

MSG = {
    "C12": "Magic number. Name it: a constexpr whose name states why it is that value "
           "(user rule restated 2026-09-28, sect. 3).",
}


NUM = re.compile(r"(?<![\w.])(0[xX][0-9a-fA-F']+|(?:\d[\d']*)?\.?\d[\d']*(?:[eE][+-]?\d+)?)[uUlLfF]*(?![\w.])")
LIT = r"[-+]?(?:0[xX][0-9a-fA-F']+|\d[\d']*(?:\.\d*)?(?:[eE][+-]?\d+)?|\.\d+)[uUlLfF]*"
# `double flicker_seconds = 0.09;` / a default argument: the name carries the reason
NAMED_INIT = re.compile(r"^\s*(?:(?:static|const|inline|mutable)\s+)*[\w:<>]+\s*[*&]?\s+\w+\s*(?:=\s*|\{\s*)" + LIT +
                        r"\s*\}?\s*[;,)]")
ENUMERATOR = re.compile(r"^\s*\w+\s*=\s*" + LIT + r"\s*,?\s*$")
DEFAULT_ARG = re.compile(r"(?<=[(,])\s*(?:const\s+)?[\w:<>]+\s*[*&]?\s+\w+\s*=\s*" + LIT + r"(?=\s*[,)])")
MAGIC_OK = {0.0, 1.0, 2.0, 0.5}


@rule("C12")
def r_magic_number(src):
    out = []
    for i, c in enumerate(src.code):
        if not src.is_changed(i) or src.pre[i]:
            continue
        if "enum" in src.scope[i] or re.search(r"\b(constexpr|static_assert|case)\b", c):
            continue
        if CONST_VAR.match(c) or NAMED_INIT.match(c) or ENUMERATOR.match(c) or re.search(r"\balignas\b|#", c):
            continue
        for m in NUM.finditer(DEFAULT_ARG.sub("", c)):
            tok = m.group(1).replace("'", "")
            try:
                val = float(int(tok, 16)) if tok[:2].lower() == "0x" else float(tok)
            except ValueError:
                continue
            if val in MAGIC_OK:
                continue
            out.append((i, src.raw[i]))
            break
    return out


# (rule, path, text, must fire)
CASES = [
    ("C12", C, "void f()\n{\n\tif (hp > 250)\n\t\tg();\n}\n", True),
    ("C12", C, "void f()\n{\n\tx = y * 0.75f;\n}\n", True),
    ("C12", C, "void f()\n{\n\tx = y / 2 + 1;\n\tconstexpr int z = 40;\n}\n", False),
    ("C12", C, "enum class e : int\n{\n\ta = 5,\n};\nlog::info(\"x 42\");\n", False),
    ("C12", C, "struct s\n{\n\tdouble flicker_seconds = 0.09;\n\tint pct{100};\n};\nvoid f(std::uint8_t alpha = 255);\n", False),
    ("C12", C, "\tspell_cast_request = 0x00BA,\n", False),
    ("C12", C, "void f()\n{\n\tms = seconds * 1000.0;\n}\n", True),
]


def run_self_test():
    return run_case_table(__name__, MSG, CASES)
