"""C18s, C18w - fixed-width integers (RULES.md sect. 18)."""
import re

from hooklib.cpp_source import evaluate_event, rule, run_case_table
from hooklib.fixtures import C

MSG = {
    "C18s": "short / long. Use a <cstdint> fixed width type (std::int16_t, std::int32_t, std::int64_t...) "
            "where a size is meant (user rule 2026-09-28, sect. 8).",
    "C18w": "Win32 integer type outside Win32 code. DWORD / WORD / BYTE and friends only in code that "
            "talks to the Windows API; elsewhere std::uint32_t / std::uint16_t / std::uint8_t (sect. 8).",
}


@rule("C18s")
def r_short_long(src):
    return [(i, src.raw[i]) for i, c in enumerate(src.code)
            if src.is_changed(i) and not src.pre[i] and re.search(r"\b(?:short|long)\b", c)]


WIN32_TYPES = re.compile(r"\b(?:DWORD|WORD|BYTE|BOOL|UINT|LONG|ULONG|USHORT|UCHAR|DWORD_PTR|UINT_PTR|LONG_PTR|QWORD)\b")
WIN32_INCLUDE = re.compile(r"#\s*include\s*<(?:windows|winsock2|ws2tcpip|mmsystem|dbghelp|shlobj|objbase|tlhelp32|psapi|"
                           r"winbase|winuser|timeapi|mswsock|iphlpapi|shellapi|commdlg|wincrypt|winternl|processthreadsapi)\.h>", re.I)


@rule("C18w", needs="whole")
def r_win32_types(src):
    if any(WIN32_INCLUDE.search(c) for c in src.code if c.lstrip().startswith("#")):
        return []
    return [(i, src.raw[i]) for i, c in enumerate(src.code)
            if src.is_changed(i) and not src.pre[i] and WIN32_TYPES.search(c)]


# (rule, path, text, must fire)
CASES = [
    ("C18s", C, "short x = 0;\n", True),
    ("C18s", C, "unsigned long long y = 0;\n", True),
    ("C18s", C, "std::int16_t x = 0;\nlog::info(\"a long time\");\n// short note\n", False),
    ("C18w", C, "DWORD last_time = 0;\n", True),
    ("C18w", C, "#include <windows.h>\n\nDWORD last_time = 0;\n", False),
    ("C18w", C, "std::uint32_t last_time = 0;\n", False),
]


def run_self_test():
    """(case count, [failure, ...]): CASES, then the snippet-edit check - an edit is judged only on
    the lines it adds."""
    n_cases, failures = run_case_table(__name__, MSG, CASES)
    # an edit is judged only on the lines it adds
    ev = {"tool_name": "Edit", "tool_input": {"file_path": "C:/x/Helbreath/src/client/a.cpp",
          "old_string": "short a = 0;\nint b = 0;", "new_string": "short a = 0;\nint b = 1;"}}
    _src, hits = evaluate_event(ev, offline=True)
    if any(r == "C18s" for r, _ in hits):
        failures.append("snippet edit flagged a kept line")
    ev["tool_input"]["new_string"] = "short a = 0;\nlong b = 0;"
    _src, hits = evaluate_event(ev, offline=True)
    if not any(r == "C18s" and f[0][0] == 1 for r, f in hits):
        failures.append("snippet edit missed an added line")
    return n_cases, failures
