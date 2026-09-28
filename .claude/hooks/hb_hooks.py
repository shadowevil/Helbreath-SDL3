"""Coding-standard hooks for the Helbreath remake (user rules of 2026-09-28).

Every hit is appended to build/hooks/hits.jsonl. A hit whose id is in ENFORCE also
denies the call: decide() prints a PreToolUse permissionDecision "deny" (ASCII JSON)
naming the rule, line and fix. Every other id is log-only and prints nothing. ENFORCE
is empty, so today nothing is denied; moving an id into it is the user's call
(.claude/skills/rule-hook-agent/SKILL.md Step 3).

    std_guard.py   PreToolUse  Write|Edit|MultiEdit   (entry point, calls main())
    replay.py      offline: the same rules over recorded session transcripts

    python .claude/hooks/hb_hooks.py --self-test

What a rule sees: the file as it will be after the write, and the set of lines the
write changed (a line diff against the file on disk). A rule reports only changed
lines, so an edit is judged on what it adds, never on what the file already held.
When the file cannot be read (replay, or an Edit whose old_string is not found) the
new text alone is judged, diffed against old_string, and rules that need the whole
file (C5p, C18w, file-scope half of C7c) stay quiet.

Design rules: stdlib only, run as `python -I -S`; fail open (every exception is
swallowed, and an error means allow); fast (one file read, one difflib pass, line
regexes); ASCII only, and the only thing ever printed is an enforced id's deny.
"""
import difflib
import json
import os
import re
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
HITS_PATH = os.path.join(REPO, "build", "hooks", "hits.jsonl")
LOG_MAX_BYTES = 5 * 1024 * 1024
FILE_MAX_BYTES = 2 * 1024 * 1024
SAMPLE_MAX = 3
EXCERPT_MAX = 160
MODE = "log-only"

# Rule ids that deny (see decide()). Empty: enforcing is the user's call, never an agent's.
ENFORCE = frozenset()

HEADER_EXT = (".h", ".hpp", ".hh", ".inl")
SOURCE_EXT = (".cpp", ".cc", ".cxx")
SRC_AREAS = ("client", "server", "shared", "loginserver", "tools")
SKIP_SEGMENTS = ("/external/", "/reference/", "/working/", "/build/", "/.backups/")

MSG = {
    "C1n": "Namespace body not indented. Indentation means scope (user rule 2026-09-28, "
           "formatting-and-naming.md sect. 2): indent everything inside `namespace x {` one tab.",
    "C1d": "Double indent. One tab per scope entered, never two (user rule 2026-09-28, sect. 2): "
           "indent this line exactly one tab past the line that opened its block.",
    "C2": "Comment of 3+ lines. Comments are a line or two (user rule 2026-09-28, code-structure.md "
          "sect. 7): move rationale to the design docs or changelog, or rewrite the code so it reads.",
    "C3": "Constant declared in a .cpp. A class-only constant is a private static constexpr in the "
          "class's header; a shared one sits at the top of its owning header (user rule 2026-09-28, sect. 3).",
    "C4": "Struct or class defined in a .cpp. Types and class state live in the header, in the namespace "
          "and class (user rule 2026-09-28, code-structure.md sect. 4); argue any exception at the site.",
    "C5p": "Header does not open with #pragma once. `#pragma once` comes first, then every include "
           "(user rule 2026-09-28, sect. 4).",
    "C5i": "#include below code. All includes sit in one block at the top, after #pragma once "
           "(user rule 2026-09-28, sect. 4): move it up.",
    "C7h": "`using namespace` in a header. Never in a header (sect. 4): qualify the names.",
    "C7c": "`using namespace` at file or namespace scope in a .cpp. Only inside the one function that "
           "needs it, ideally not at all (user rule 2026-09-28, sect. 4).",
    "C8": "Anonymous namespace. Used VERY sparingly (user rule 2026-09-28, sect. 8): make the helper a "
          "private method and the constant a header constant, or state the reason at the site.",
    "C10r": "switch case on a raw value. Switch on an enum, never a raw number or char "
            "(user rule 2026-09-28, sect. 9).",
    "C10b": "Large switch case body. In a large switch a case calls one named function plus its "
            "break/return (user rule 2026-09-28, sect. 9): extract the body.",
    "C11": "Variable declared without an initializer. Initialize every variable where declared "
           "(= 0, = nullptr, {} or the named default; user rule 2026-09-28, sect. 3).",
    "C12": "Magic number. Name it: a constexpr whose name states why it is that value "
           "(user rule restated 2026-09-28, sect. 3).",
    "C15": "C-style string. Use std::string / std::string_view; a C API gets .c_str() / .data() at the "
           "call, nothing more (user rule 2026-09-28, code-structure.md sect. 8).",
    "C16": "Anonymous C-style struct. Every struct is a named type; no `typedef struct` "
           "(user rule 2026-09-28, sect. 8).",
    "C17": "Raw [] array. Use std::array for a fixed size (layout-identical, fine in wire structs), "
           "else std::vector or a map (user rule 2026-09-28, sect. 8).",
    "C18s": "short / long. Use a <cstdint> fixed width type (std::int16_t, std::int32_t, std::int64_t...) "
            "where a size is meant (user rule 2026-09-28, sect. 8).",
    "C18w": "Win32 integer type outside Win32 code. DWORD / WORD / BYTE and friends only in code that "
            "talks to the Windows API; elsewhere std::uint32_t / std::uint16_t / std::uint8_t (sect. 8).",
}

# ------------------------------------------------------------------ paths

def repo_rel(path):
    """The src/-relative path of a C++ file we police, or None."""
    if not path:
        return None
    p = path.replace("\\", "/")
    low = p.lower()
    if not low.endswith(HEADER_EXT + SOURCE_EXT):
        return None
    for seg in SKIP_SEGMENTS:
        if seg in low:
            return None
    if any(low.startswith("src/" + area + "/") for area in SRC_AREAS):
        return p
    idx = max(low.rfind("/src/" + area + "/") for area in SRC_AREAS)
    return p[idx + 1:] if idx >= 0 else None

# ------------------------------------------------------------------ lexing

TOKEN = re.compile(
    r"(?P<line>//[^\n]*)"
    r"|(?P<block>/\*.*?(?:\*/|\Z))"
    r"|(?P<num>(?<![\w])\d[\w']*(?:\.[\w']*)?)"
    r"|(?P<raw>(?<![\w])(?:u8|[uUL])?R\"(?P<delim>[^()\\\s\"]{0,16})\(.*?(?:\)(?P=delim)\"|\Z))"
    r"|(?P<str>\"(?:\\.|[^\"\\\n])*\"?)"
    r"|(?P<chr>'(?:\\.|[^'\\\n])*'?)",
    re.S)


def strip_code(text):
    """Per line: code with comments removed and string/char contents emptied, and
    whether the line carried a comment. Raw strings and digit separators handled."""
    parts = []
    comment_lines = set()
    line = 0
    pos = 0
    for m in TOKEN.finditer(text):
        gap = text[pos:m.start()]
        parts.append(gap)
        line += gap.count("\n")
        tok = m.group(0)
        kind = m.lastgroup if m.lastgroup != "delim" else "raw"
        breaks = tok.count("\n")
        if kind in ("line", "block"):
            comment_lines.update(range(line, line + breaks + 1))
            parts.append("\n" * breaks)
        elif kind == "num":
            parts.append(tok)
        else:
            q = "'" if kind == "chr" else '"'
            parts.append(q + "\n" * breaks + q)
        line += breaks
        pos = m.end()
    parts.append(text[pos:])
    code = "".join(parts).split("\n")
    return code, [i in comment_lines for i in range(len(code))]


def indent_of(line):
    """Leading tab count, or None if the indent holds a space (another rule's business)."""
    k = 0
    while k < len(line) and line[k] == "\t":
        k += 1
    if k < len(line) and line[k] == " ":
        return None
    return k


BRACES = re.compile(r"[{};]")
TEMPLATE_HEAD = re.compile(r"^template\s*<.*>\s*")
CLASS_HEAD = re.compile(r"^(?:(?:static|const|inline|typedef|alignas\s*\([^)]*\))\s+)*(?:class|struct|union)\b")


def block_kind(head):
    h = " ".join(head.split())
    if re.search(r"\bnamespace\b", h) and "using namespace" not in h:
        return "ns"
    if re.search(r'\bextern\s+""\s*$', h):
        return "ns"
    if re.search(r"\benum\b", h):
        return "enum"
    body = TEMPLATE_HEAD.sub("", h)
    if CLASS_HEAD.match(body) and "(" not in body:
        return "class"
    if re.match(r"^switch\b", h):
        return "switch"
    if h.endswith(("=", ",", "(", "[", "{")) or re.search(r"\breturn$", h):
        return "init"
    return "block"


class Source:
    """A C++ text, as the file will be after the write, plus which lines changed."""

    def __init__(self, text, rel, changed=None, whole=True, tool="Write"):
        self.text = text.replace("\r\n", "\n").replace("\r", "\n")
        self.raw = self.text.split("\n")
        self.rel = rel
        self.low = rel.lower()
        self.is_header = self.low.endswith(HEADER_EXT)
        self.is_source = self.low.endswith(SOURCE_EXT)
        self.changed = changed
        self.whole = whole
        self.tool = tool
        self.code, self.has_comment = strip_code(self.text)
        self.pre = [c.lstrip().startswith("#") for c in self.code]
        self._scopes()

    def is_changed(self, i):
        return self.changed is None or i in self.changed

    def _scopes(self):
        """Stack of block kinds at the start of each line; self.lost marks lines whose outer
        scope is unknown (snippet text, or a snippet closing more than it opened)."""
        stack = []
        lost = not self.whole
        head = []
        self.scope = []
        self.scope_known = []
        self.brace_kind = {}
        for ln, line in enumerate(self.code):
            self.scope.append(tuple(stack))
            self.scope_known.append(not lost)
            if self.pre[ln]:
                continue
            pos = 0
            for m in BRACES.finditer(line):
                c = m.group(0)
                if c == "{":
                    head.append(line[pos:m.start()])
                    kind = block_kind("".join(head))
                    stack.append(kind)
                    self.brace_kind.setdefault(ln, kind)
                elif c == "}":
                    if stack:
                        stack.pop()
                    else:
                        lost = True
                head = []
                pos = m.end()
            head.append(line[pos:])
            head.append(" ")

    def in_function(self, ln):
        return "block" in self.scope[ln] or "init" in self.scope[ln]

    def next_nonblank(self, ln, skip_pre=True):
        for j in range(ln + 1, len(self.raw)):
            if not self.raw[j].strip():
                continue
            if skip_pre and self.pre[j]:
                continue
            return j
        return None

# ------------------------------------------------------------------ rules

RULES = []


def rule(rid, needs=None):
    def wrap(fn):
        RULES.append((rid, fn, needs))
        return fn
    return wrap


def excerpt(s):
    s = " ".join(s.split())
    return s[:EXCERPT_MAX]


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


DIVIDER = re.compile(r"^//\s*[=\-*/#~_+]{3,}\s*$")


@rule("C2")
def r_long_comment(src):
    out = []
    run = []

    def flush():
        if len(run) >= 3 and any(src.is_changed(j) for j in run):
            out.append((run[0], src.raw[run[0]]))

    for i, raw in enumerate(src.raw):
        s = raw.strip()
        is_comment = src.has_comment[i] and not src.code[i].strip() and s
        if is_comment and s.startswith("//") and not DIVIDER.match(s):
            run.append(i)
            continue
        if is_comment and not s.startswith("//") and not DIVIDER.match(s) and not s.startswith("/*"):
            run.append(i)  # inside a /* */ block
            continue
        if is_comment and s.startswith("/*") and not s.rstrip().endswith("*/"):
            flush()
            run = [i]
            continue
        flush()
        run = []
    flush()
    return out


CONSTEXPR_VAR = re.compile(r"^\s*(?:(?:static|inline|const|thread_local)\s+)*constexpr\s+(?:(?:static|inline|const)\s+)*"
                           r"[^=({;]*?\b\w+\s*(?:\[[^\]]*\]\s*)?(?:=|\{|;)")
CONST_VAR = re.compile(r"^\s*(?:static\s+)?const\s+[\w:<>, ]+?\s+\w+\s*(?:\[[^\]]*\]\s*)?=")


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


@rule("C5p", needs="whole")
def r_pragma_first(src):
    if not src.is_header or src.low.endswith(".inl") or src.tool != "Write":
        return []
    for i, c in enumerate(src.code):
        if not c.strip():
            continue
        if re.match(r"^\s*#\s*pragma\s+once\b", c):
            return []
        return [(i, src.raw[i])]
    return []


INCLUDE = re.compile(r"^\s*#\s*include\b")


@rule("C5i")
def r_include_after_code(src):
    out = []
    seen_code = False
    for i, c in enumerate(src.code):
        s = c.strip()
        if not s:
            continue
        if src.pre[i]:
            if seen_code and INCLUDE.match(c) and src.is_changed(i):
                out.append((i, src.raw[i]))
            continue
        seen_code = True
    return out


USING_NS = re.compile(r"^\s*using\s+namespace\b")


@rule("C7h")
def r_using_in_header(src):
    if not src.is_header:
        return []
    return [(i, src.raw[i]) for i, c in enumerate(src.code) if USING_NS.search(c) and src.is_changed(i)]


@rule("C7c")
def r_using_file_scope(src):
    if not src.is_source:
        return []
    out = []
    for i, c in enumerate(src.code):
        if not USING_NS.search(c) or not src.is_changed(i):
            continue
        if src.in_function(i):
            continue
        if src.scope_known[i] or indent_of(src.raw[i]) == 0:
            out.append((i, src.raw[i]))
    return out


@rule("C8")
def r_anon_namespace(src):
    out = []
    for i, c in enumerate(src.code):
        if re.match(r"^\s*(?:inline\s+)?namespace\s*(?:\{.*)?$", c) and src.is_changed(i):
            out.append((i, src.raw[i]))
    return out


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


FUND = r"(?:(?:unsigned|signed)\s+)?(?:bool|char|short|int|long|long\s+long|float|double|size_t|std::size_t|" \
       r"std::u?int(?:8|16|32|64)_t|u?int(?:8|16|32|64)_t|std::byte|DWORD|WORD|BYTE)(?:\s+(?:int|long))?"
UNINIT_FUND = re.compile(r"^\s*(?:(?:static|const|volatile|mutable|inline|thread_local)\s+)*" + FUND +
                         r"\s*\**\s+\**\s*\w+(?:\s*\[[^\]]*\])*(?:\s*,\s*\**\s*\w+(?:\s*\[[^\]]*\])*)*\s*;")
UNINIT_PTR = re.compile(r"^\s*(?:const\s+)?([A-Za-z_][\w:]*(?:<[^;()=]*>)?)\s*\*+\s*(?:const\s+)?\w+\s*;")
UNINIT_ARRAY = re.compile(r"^\s*(?:static\s+)?std::array\s*<\s*" + FUND + r"\s*\*?\s*,[^;=]*>\s*\w+\s*;")
NOT_TYPES = {"return", "delete", "throw", "case", "else", "goto", "co_return", "co_yield", "co_await", "sizeof",
             "new", "using", "typedef", "friend", "operator", "do", "and", "or", "not"}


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


@rule("C16")
def r_anon_struct(src):
    out = []
    for i, c in enumerate(src.code):
        if not src.is_changed(i):
            continue
        s = c.strip()
        hit = re.search(r"\btypedef\s+(?:struct|union)\b", c) or re.search(r"\b(?:struct|union)\s*\{", c)
        if not hit and re.search(r"(?:^|[^\w])(?:struct|union)$", s):
            k = src.next_nonblank(i)
            hit = k is not None and src.code[k].strip().startswith("{")
        if hit:
            out.append((i, src.raw[i]))
    return out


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

# ------------------------------------------------------------------ events

def changed_lines(old_text, new_text):
    old = old_text.replace("\r\n", "\n").split("\n")
    new = new_text.replace("\r\n", "\n").split("\n")
    # an edit is local: diff only the span between the common head and tail
    limit = min(len(old), len(new))
    head = 0
    while head < limit and old[head] == new[head]:
        head += 1
    tail = 0
    while tail < limit - head and old[-1 - tail] == new[-1 - tail]:
        tail += 1
    old_mid = old[head:len(old) - tail]
    new_mid = new[head:len(new) - tail]
    out = set()
    for tag, _a1, _a2, b1, b2 in difflib.SequenceMatcher(None, old_mid, new_mid, autojunk=False).get_opcodes():
        if tag in ("replace", "insert"):
            out.update(range(head + b1, head + b2))
    return out


def read_file(path):
    try:
        if os.path.getsize(path) > FILE_MAX_BYTES:
            return None
        with open(path, "r", encoding="utf-8", errors="replace", newline="") as fh:
            return fh.read().replace("\r\n", "\n")
    except OSError:
        return None


def apply_edits(content, edits):
    for old, new, every in edits:
        if not old or old not in content:
            return None
        content = content.replace(old, new) if every else content.replace(old, new, 1)
    return content


def edits_of(tool, ti):
    if tool == "Edit":
        return [(ti.get("old_string") or "", ti.get("new_string") or "", bool(ti.get("replace_all")))]
    if tool == "MultiEdit":
        return [(e.get("old_string") or "", e.get("new_string") or "", bool(e.get("replace_all")))
                for e in ti.get("edits") or [] if isinstance(e, dict)]
    return []


def build_source(tool, ti, offline=False):
    """The Source to judge for one Write/Edit/MultiEdit call, or None if it is not ours."""
    path = ti.get("file_path") or ""
    rel = repo_rel(path)
    if rel is None:
        return None
    disk = None if offline else read_file(path)
    if tool == "Write":
        text = ti.get("content") or ""
        changed = changed_lines(disk, text) if disk is not None else None
        return Source(text, rel, changed, True, tool)
    edits = edits_of(tool, ti)
    if not edits:
        return None
    if disk is not None:
        after = apply_edits(disk, edits)
        if after is not None:
            return Source(after, rel, changed_lines(disk, after), True, tool)
    # snippet: the new text alone, judged on the lines it does not share with old_string
    olds = "\n".join(e[0] for e in edits)
    news = "\n".join(e[1] for e in edits)
    return Source(news, rel, changed_lines(olds, news), False, tool)


def evaluate(src):
    """[(rule id, [(line index, excerpt), ...]), ...] for every rule that hit."""
    hits = []
    for rid, fn, needs in RULES:
        if needs == "whole" and not src.whole:
            continue
        try:
            found = fn(src)
        except Exception:
            continue
        if found:
            seen = set()
            uniq = []
            for ln, text in found:
                if ln not in seen:
                    seen.add(ln)
                    uniq.append((ln, excerpt(text)))
            hits.append((rid, uniq))
    return hits


def evaluate_event(event, offline=False):
    tool = event.get("tool_name") or ""
    if tool not in ("Write", "Edit", "MultiEdit"):
        return None, []
    src = build_source(tool, event.get("tool_input") or {}, offline)
    if src is None:
        return None, []
    return src, evaluate(src)


def log_hits(event, src, hits, ms):
    os.makedirs(os.path.dirname(HITS_PATH), exist_ok=True)
    try:
        if os.path.getsize(HITS_PATH) > LOG_MAX_BYTES:
            os.replace(HITS_PATH, HITS_PATH + ".1")
    except OSError:
        pass
    ts = time.strftime("%Y-%m-%dT%H:%M:%S%z")
    with open(HITS_PATH, "a", encoding="ascii", newline="\n") as fh:
        for rid, found in hits:
            fh.write(json.dumps({
                "ts": ts, "mode": "enforce" if rid in ENFORCE else MODE, "rule": rid,
                "tool": event.get("tool_name"), "file": src.rel, "whole": src.whole, "n": len(found),
                "lines": [ln + 1 for ln, _ in found[:SAMPLE_MAX]],
                "sample": [t for _, t in found[:SAMPLE_MAX]],
                "session": event.get("session_id"), "agent": event.get("agent_id"),
                "ms": ms, "msg": MSG.get(rid, ""),
            }, ensure_ascii=True) + "\n")


def decide(src, hits, enforce=None):
    """The PreToolUse deny for the hits whose id is enforced, or None. Log-only ids never deny."""
    enforce = ENFORCE if enforce is None else enforce
    denied = [(rid, found) for rid, found in hits if rid in enforce]
    if not denied:
        return None
    reasons = ["%s: %s:%d `%s` - %s" % (rid, src.rel, found[0][0] + 1, found[0][1], MSG.get(rid, ""))
               for rid, found in denied]
    return {"hookSpecificOutput": {"hookEventName": "PreToolUse", "permissionDecision": "deny",
                                   "permissionDecisionReason": " | ".join(reasons)}}


def main():
    """Hook entry: read the event, log hits, and deny only for an id in ENFORCE (empty today).
    Fails open: any error allows the call and prints nothing."""
    try:
        started = time.time()
        event = json.loads(sys.stdin.read() or "{}")
        src, hits = evaluate_event(event)
        if hits:
            try:
                log_hits(event, src, hits, int((time.time() - started) * 1000))
            except Exception:
                pass
            verdict = decide(src, hits)
            if verdict is not None:
                sys.stdout.write(json.dumps(verdict, ensure_ascii=True))
                sys.stdout.flush()
    except Exception:
        pass
    sys.exit(0)

# ------------------------------------------------------------------ self-test

W = "src/shared/util/x.h"
C = "src/client/game/x.cpp"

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
    ("C2", C, "// one\n// two\n// three\nint x = 0;\n", True),
    ("C2", C, "// one\n// two\nint x = 0;\n", False),
    ("C2", C, "//=====\n// Combat\n//=====\nint x = 0;\n", False),
    ("C2", C, "/* a\n b\n c */\nint x = 0;\n", True),
    ("C2", C, "int x = 0; // a\nint y = 0; // b\nint z = 0; // c\n", False),
    ("C3", C, "constexpr int max_items = 50;\n", True),
    ("C3", C, "void f()\n{\n\tstatic constexpr std::string_view name = \"x\";\n}\n", True),
    ("C3", C, "void f()\n{\n\tif constexpr (a)\n\t{\n\t}\n}\n", False),
    ("C3", C, "constexpr int twice(int v)\n{\n\treturn v + v;\n}\n", False),
    ("C3", "src/shared/x.h", "constexpr int max_items = 50;\n", False),
    ("C3", C, "static const int limit = 5;\n", True),
    ("C3", C, "void f()\n{\n\tconst int v = g();\n}\n", False),
    ("C4", C, "struct row\n{\n\tint a = 0;\n};\n", True),
    ("C4", C, "namespace\n{\n\tclass helper : public base\n\t{\n\t};\n}\n", True),
    ("C4", C, "struct row;\nvoid f(struct row& r)\n{\n}\n", False),
    ("C4", C, "enum class kind : int\n{\n\ta,\n};\n", False),
    ("C4", "src/shared/x.h", "struct row\n{\n\tint a = 0;\n};\n", False),
    ("C5p", W, "#include <vector>\n#pragma once\n", True),
    ("C5p", W, "#ifndef X_H\n#define X_H\n#endif\n", True),
    ("C5p", W, "// short note\n#pragma once\n\n#include <vector>\n", False),
    ("C5i", C, "#include \"a.h\"\n\nint x = 0;\n#include \"b.h\"\n", True),
    ("C5i", C, "#include \"a.h\"\n#ifdef _WIN32\n#include <windows.h>\n#endif\n\nint x = 0;\n#if DEF_X\nint y = 0;\n#endif\n", False),
    ("C7h", W, "#pragma once\nnamespace a\n{\n\tusing namespace std::chrono;\n}\n", True),
    ("C7h", W, "#pragma once\nusing clock_type = std::chrono::steady_clock;\n", False),
    ("C7c", C, "#include \"a.h\"\nusing namespace hb::shared;\n", True),
    ("C7c", C, "namespace hb::client\n{\n\tusing namespace std::chrono;\n}\n", True),
    ("C7c", C, "void f()\n{\n\tusing namespace std::chrono_literals;\n\tg(1s);\n}\n", False),
    ("C7c", C, "using std::string;\n", False),
    ("C8", C, "namespace\n{\n\tint helper() { return 0; }\n}\n", True),
    ("C8", C, "namespace {\n}\n", True),
    ("C8", C, "namespace hb::client\n{\n}\n", False),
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
    ("C11", C, "void f()\n{\n\tint count;\n}\n", True),
    ("C11", C, "struct s\n{\n\tstd::uint8_t cKey;\n\tentity* m_owner;\n};\n", True),
    ("C11", C, "void f()\n{\n\tint count = 0;\n\tentity* e = nullptr;\n\tstd::string name;\n\treturn *p;\n}\n", False),
    ("C11", C, "void f(int a,\n\tint b);\n", False),
    ("C12", C, "void f()\n{\n\tif (hp > 250)\n\t\tg();\n}\n", True),
    ("C12", C, "void f()\n{\n\tx = y * 0.75f;\n}\n", True),
    ("C12", C, "void f()\n{\n\tx = y / 2 + 1;\n\tconstexpr int z = 40;\n}\n", False),
    ("C12", C, "enum class e : int\n{\n\ta = 5,\n};\nlog::info(\"x 42\");\n", False),
    ("C12", C, "struct s\n{\n\tdouble flicker_seconds = 0.09;\n\tint pct{100};\n};\nvoid f(std::uint8_t alpha = 255);\n", False),
    ("C12", C, "\tspell_cast_request = 0x00BA,\n", False),
    ("C12", C, "void f()\n{\n\tms = seconds * 1000.0;\n}\n", True),
    ("C15", C, "void f(const char* name);\n", True),
    ("C15", C, "void f()\n{\n\tchar buf[64] = {};\n}\n", True),
    ("C15", C, "void f()\n{\n\tstd::size_t n = strlen(s);\n\tsprintf(b, \"x\");\n}\n", True),
    ("C15", C, "int main(int argc, char* argv[])\n{\n}\n", False),
    ("C15", C, "void f()\n{\n\tout.write(reinterpret_cast<const char*>(&v), sizeof(v));\n\tunsigned char* p = nullptr;\n}\n", False),
    ("C15", C, "void f(std::string_view name)\n{\n\tSDL_SetWindowTitle(w, std::string(name).c_str());\n\tq.strlen();\n}\n", False),
    ("C16", C, "typedef struct\n{\n\tint a = 0;\n} row;\n", True),
    ("C16", C, "struct outer\n{\n\tstruct\n\t{\n\t\tint a = 0;\n\t} inner;\n};\n", True),
    ("C16", C, "struct row\n{\n\tint a = 0;\n};\n", False),
    ("C17", C, "int values[4] = {};\n", True),
    ("C17", C, "std::unique_ptr<entity> m_entities[max_entities];\n", True),
    ("C17", C, "void f(int values[], int n);\n", True),
    ("C17", C, "void f()\n{\n\treturn m_items[i];\n\tx[i] = 0;\n\tdelete[] p;\n\tauto [a, b] = g();\n}\n", False),
    ("C17", C, "std::array<int, 4> values = {};\nauto f = [&](int a) { return a; };\n", False),
    ("C17", C, "int main(int argc, char* argv[])\n{\n}\n", False),
    ("C18s", C, "short x = 0;\n", True),
    ("C18s", C, "unsigned long long y = 0;\n", True),
    ("C18s", C, "std::int16_t x = 0;\nlog::info(\"a long time\");\n// short note\n", False),
    ("C18w", C, "DWORD last_time = 0;\n", True),
    ("C18w", C, "#include <windows.h>\n\nDWORD last_time = 0;\n", False),
    ("C18w", C, "std::uint32_t last_time = 0;\n", False),
]


def self_test():
    ids = {rid for rid, _fn, _n in RULES}
    failures = []
    for rid, path, text, want in CASES:
        if rid not in ids:
            failures.append("%s: no such rule" % rid)
            continue
        got = any(r == rid for r, _ in evaluate(Source(text, path, None, True, "Write")))
        if got != want:
            failures.append("%s must %s: %r" % (rid, "fire" if want else "not fire", text[:70]))
    for rid in ids:
        if rid not in MSG:
            failures.append("%s has no message" % rid)
        if not any(c[0] == rid and c[3] for c in CASES) or not any(c[0] == rid and not c[3] for c in CASES):
            failures.append("%s lacks a must-fire or must-not-fire case" % rid)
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
    # paths: vendored, scratch and non-C++ files are not ours
    for p in ("C:/r/Helbreath/external/hba/include/a.h", "C:/r/Helbreath/working/.claude-working/x.cpp",
              "C:/r/Helbreath/src/tools/scripts/a.py", "C:/r/Helbreath/reference/original/src/client/a.cpp"):
        if repo_rel(p) is not None:
            failures.append("path should be skipped: " + p)
    if repo_rel("C:\\r\\Helbreath\\src\\client\\game\\a.cpp") != "src/client/game/a.cpp":
        failures.append("repo_rel failed on a Windows path")
    # every message and log line is ASCII
    for rid, msg in MSG.items():
        try:
            msg.encode("ascii")
        except UnicodeEncodeError:
            failures.append("%s message is not ASCII" % rid)
    # the deny path: an enforced id denies with an ASCII PreToolUse decision, a log-only id does not
    src = Source("short a = 0;\nint b[4] = {};\n", C, None, True, "Write")
    hits = evaluate(src)
    verdict = decide(src, hits, enforce=frozenset({"C18s"}))
    out = (verdict or {}).get("hookSpecificOutput", {})
    if out.get("permissionDecision") != "deny" or "C18s" not in out.get("permissionDecisionReason", "") \
            or "C17" in out.get("permissionDecisionReason", ""):
        failures.append("an ENFORCE id did not deny alone")
    else:
        try:
            json.dumps(verdict, ensure_ascii=True).encode("ascii")
        except UnicodeEncodeError:
            failures.append("deny output is not ASCII")
    if decide(src, hits, enforce=frozenset({"C2"})) is not None or decide(src, hits) is not None:
        failures.append("a log-only id denied")
    if ENFORCE:
        failures.append("ENFORCE is not empty; enforcing is the user's call")
    print("self-test: %d cases, %d rules, %d failure(s)" % (len(CASES), len(ids), len(failures)))
    for f in failures:
        print("  FAIL " + f.encode("ascii", "backslashreplace").decode("ascii"))
    return 0 if not failures else 1


if __name__ == "__main__":
    if "--self-test" in sys.argv:
        sys.exit(self_test())
    main()
