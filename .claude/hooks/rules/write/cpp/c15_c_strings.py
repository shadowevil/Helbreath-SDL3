"""C15 - std::string, no C strings (RULES.md sect. 15)."""
import re

from hooklib.cpp_source import rule, run_case_table
from hooklib.fixtures import C

MSG = {
    "C15": "C-style string. Use std::string / std::string_view; a C API gets .c_str() / .data() at the "
           "call, nothing more (user rule 2026-09-28, code-structure.md sect. 8).",
}


C_STR_FUNCS = ("strcpy|strncpy|strcat|strncat|sprintf|snprintf|vsprintf|vsnprintf|strlen|strcmp|strncmp|stricmp|"
               "_stricmp|strcasecmp|_strnicmp|strnicmp|strcpy_s|strncpy_s|strcat_s|sprintf_s|_snprintf|_snprintf_s|"
               "wsprintfA|wsprintf|itoa|_itoa|_itoa_s|atoi|atol|atoll|atof|strtok|strtok_s|strdup|_strdup|"
               "strchr|strrchr|strstr|strtol|strtoul|strtod")
C_STR_CALL = re.compile(r"(?<![\w.>])(?:std::|::)?(?:" + C_STR_FUNCS + r")\s*\(")
CHAR_PTR = re.compile(r"\bchar\s*(?:const\s*)?\*")
CHAR_ARR = re.compile(r"(?<!unsigned )(?<!signed )\bchar\s+\w+\s*\[")
CHAR_PTR_CAST = re.compile(r"\b(?:reinterpret_cast|static_cast|const_cast)\s*<\s*(?:const\s+)?(?:unsigned\s+)?char\s*(?:const\s*)?\*+\s*>")


@rule("C15")
def r_c_string(src):
    out = []
    for i, c in enumerate(src.code):
        if not src.is_changed(i) or src.pre[i]:
            continue
        if re.search(r"\b(?:w?main|WinMain|wWinMain)\s*\(|\bwhat\s*\(\s*\)|operator\s*\"\"", c):
            continue
        cc = CHAR_PTR_CAST.sub("", c)
        cc = re.sub(r"\b(?:unsigned|signed)\s+char\b", "", cc)
        if CHAR_PTR.search(cc) or CHAR_ARR.search(cc) or C_STR_CALL.search(cc):
            out.append((i, src.raw[i]))
    return out


# (rule, path, text, must fire)
CASES = [
    ("C15", C, "void f(const char* name);\n", True),
    ("C15", C, "void f()\n{\n\tchar buf[64] = {};\n}\n", True),
    ("C15", C, "void f()\n{\n\tstd::size_t n = strlen(s);\n\tsprintf(b, \"x\");\n}\n", True),
    ("C15", C, "int main(int argc, char* argv[])\n{\n}\n", False),
    ("C15", C, "void f()\n{\n\tout.write(reinterpret_cast<const char*>(&v), sizeof(v));\n\tunsigned char* p = nullptr;\n}\n", False),
    ("C15", C, "void f(std::string_view name)\n{\n\tSDL_SetWindowTitle(w, std::string(name).c_str());\n\tq.strlen();\n}\n", False),
]


def run_self_test():
    return run_case_table(__name__, MSG, CASES)
