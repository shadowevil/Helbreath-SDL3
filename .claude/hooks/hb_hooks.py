"""Coding-standard hooks for the Helbreath remake (user rules of 2026-09-28).

Every hit is appended to build/hooks/hits.jsonl. A hit whose id is in ENFORCE also
denies the call: decide() prints a PreToolUse permissionDecision "deny" (ASCII JSON)
naming the rule, line and fix. Every other id is log-only and prints nothing. ENFORCE
is {"W2", "W3"} (the user's call, 2026-09-28) - a real W2 or W3 violation denies right
now; moving a further id into it is the user's call, made the same way
(~/.claude/skills/rule-hook-agent/SKILL.md Step 3).

    std_guard.py    PreToolUse  Write|Edit|MultiEdit|NotebookEdit  (entry point, calls main())
    shell_guard.py  PreToolUse  Bash|PowerShell                   (entry point, calls main_shell())
    agent_guard.py  PreToolUse  Agent|Task                         (entry point, calls main_agent())
    replay.py       offline: the same rules over recorded session transcripts

    python .claude/hooks/hb_hooks.py --self-test

What a rule sees: the file as it will be after the write, and the set of lines the
write changed (a line diff against the file on disk). A rule reports only changed
lines, so an edit is judged on what it adds, never on what the file already held.
When the file cannot be read (replay, or an Edit whose old_string is not found) the
new text alone is judged, diffed against old_string, and rules that need the whole
file (C5p, C18w, file-scope half of C7c) stay quiet.

W1, W2 and W3 are a different shape: they judge one Bash/PowerShell command string (or,
for W3, a Write/Edit/MultiEdit/NotebookEdit file path) rather than a C++ file diff, so
they have their own evaluate/log/decide functions (evaluate_shell_event, log_shell_hits,
decide_shell, main_shell for the shell side; evaluate_write_path_event, log_write_path_
hits, decide_write_path for W3's tool side, combined with the C++ rules' own verdict by
combine_deny() inside main()) instead of going through Source/RULES.
W5 (agents do not spawn agents) judges a call to the Agent tool: evaluate_agent_spawn_event,
log_agent_spawn_hits, decide_agent_spawn, main_agent, in one delimited section (W5 begin/end).
Entry point agent_guard.py, PreToolUse Agent|Task. Always log-only until the user enforces it.
W1 (dev_server_action, is_worktree_cwd, evaluate_dev_server_event) is always log-only.
W2 (split_top_level, shell_tokens, delete_verb_targets, find_delete_hits) and W3
(w3_root, w3_allowed_roots, w3_resolve, w3_violation, find_write_targets,
evaluate_write_paths_shell) are written enforce-ready - decide_shell/decide_write_path
already deny an id once it is in ENFORCE - but this file never adds one there; that
move is the PM's. W3-unresolved (an unresolvable $var/substitution write target) is
the one exception: it is EXCLUDED from denial unconditionally in decide_shell,
regardless of ENFORCE's contents, since W3 must never block on a target it could not
actually check.

Design rules: stdlib only, run as `python -I -S`; fail open (every exception is
swallowed, and an error means allow); fast (one file read, one difflib pass, line
regexes); ASCII only, and the only thing ever printed is an enforced id's deny.
"""
import ctypes
import difflib
import io
import json
import os
import re
import shlex
import subprocess
import sys
import time
from functools import lru_cache
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
HITS_PATH = os.path.join(REPO, "build", "hooks", "hits.jsonl")
LOG_MAX_BYTES = 5 * 1024 * 1024
FILE_MAX_BYTES = 2 * 1024 * 1024
SAMPLE_MAX = 3
EXCERPT_MAX = 160
MODE = "log-only"

# Rule ids that deny (see decide()). Enforcing is the user's call: W2 and W3 by the user, 2026-09-28.
ENFORCE = frozenset({"W2", "W3"})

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
    "C21": "Control body on the header's line. The true path goes on its own line so a breakpoint can sit "
           "on it alone (user rule 2026-09-28, formatting-and-naming.md sect. 2): move the body of this "
           "if / else if / else / for / while to the next line. A braced one-liner `if (x) { y; }` counts "
           "too - its body still shares the condition's line. Braces stay optional; placement is free.",
    "W1": "Sub-agent controlling the dev servers. The PM is the only one who starts, stops or restarts "
          "them (user rule 2026-09-28, team_workflow.md: \"They should request a restart - unless it's "
          "because they are in their own worktree to which fair\"): send main a request instead of "
          "running dev_servers.ps1, stopping/starting worldserver or loginserver, or launching "
          "bin/server/*.exe yourself. An agent working in its own git worktree may run its own servers.",
    "W2": "Delete with a non-static-resolvable target (user rule 2026-09-28, environment.md sect. 1: "
          "\"fully qualified paths not static-unresolvable targets\"). Rewrite the target as a literal "
          "absolute path (C:\\... , \\\\server\\... , or /c/...) naming every directory - never a "
          "relative path, $variable, ${...}, $env:, %VAR%, ~, $(...) or backtick substitution, a delete "
          "fed by a pipe, or a delete with no path at all. A wildcard (* ? [...]) is fine only in the "
          "final file-name segment of an otherwise literal path, and never together with a recursive "
          "flag (-r, -rf, -Recurse, /s) or on rmdir/rd, which always resolve to directories.",
    "W3": "Write outside the project root (user rule 2026-09-28, environment.md sect. 1: \"any write "
          "outside of the [project directory] is rejected\", \"Or in our case, the working directory "
          "claude has referenced\"). Rewrite the target as a path under the project root, e.g. "
          "working/.claude-working/<role>/... - or under C:\\Users\\<you>\\.claude\\ (memory, "
          "config), the one exempt location outside the root.",
    "W5": "Sub-agent spawning an agent. Agents do not spawn agents; only the PM dispatches "
          "(CLAUDE.md \"the team\"; incident 2026-09-28, a filer sub-agent spawned 8 agents): do not "
          "call the Agent tool from inside an agent. Report what you need dispatched, and why, to the "
          "PM in your final report instead.",
    "W3-unresolved": "Write target not statically resolvable ($variable, a substitution) - W3 cannot "
          "prove it is inside or outside the project root, so it is logged, never rejected here "
          "(user rule 2026-09-28, environment.md sect. 1). Prefer a literal path when you can.",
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


def combine_deny(*verdicts):
    """One PreToolUse deny combining every non-None verdict's reason, or None if none denied. A
    PreToolUse hook returns a single decision, so std_guard's C++-standards deny and W3's
    write-outside-root deny (independent checks on the same Write/Edit/MultiEdit/NotebookEdit call)
    are merged here rather than one silently overwriting the other."""
    reasons = [v["hookSpecificOutput"]["permissionDecisionReason"] for v in verdicts if v]
    if not reasons:
        return None
    return {"hookSpecificOutput": {"hookEventName": "PreToolUse", "permissionDecision": "deny",
                                   "permissionDecisionReason": " | ".join(reasons)}}


def main():
    """Hook entry: read the event, log hits, and deny only for an id in ENFORCE ({"W2", "W3"}
    today). Runs the C++ coding-standard rules (Write/Edit/MultiEdit under src/) and W3 (every
    write stays inside the project root; Write/Edit/MultiEdit/NotebookEdit, any path) side by side
    and combines their verdicts. Fails open: any error allows the call and prints nothing."""
    try:
        started = time.time()
        event = json.loads(sys.stdin.read() or "{}")
        src, hits = evaluate_event(event)
        w3_hits = evaluate_write_path_event(event)
        ms = int((time.time() - started) * 1000)
        if hits:
            try:
                log_hits(event, src, hits, ms)
            except Exception:
                pass
        if w3_hits:
            try:
                log_write_path_hits(event, w3_hits, ms)
            except Exception:
                pass
        verdict = combine_deny(decide(src, hits) if hits else None,
                                decide_write_path(event, w3_hits) if w3_hits else None)
        if verdict is not None:
            sys.stdout.write(json.dumps(verdict, ensure_ascii=True))
            sys.stdout.flush()
    except Exception:
        pass
    sys.exit(0)

# ------------------------------------------------------------------ W1: dev servers are the PM's

# a run of dev_servers.ps1: the script path plus something that actually executes it, not a
# read (grep/cat/Select-String/sed/awk/head/tail/wc/Get-FileHash/Get-Item/...) that merely
# mentions the filename (audit finding, 2026-09-28)
DEV_SERVERS_SCRIPT = re.compile(r"dev_servers\.ps1", re.I)
READ_VERB = re.compile(r"\b(?:grep|rg|ag|select-string|sls|findstr|cat|type|head|tail|less|more|"
                        r"get-content|gc|sed|awk|wc|get-filehash|get-item|md5sum|ls|dir)\b", re.I)
EXEC_MARKER = re.compile(r"\b(?:powershell(?:\.exe)?|pwsh(?:\.exe)?|start-process|invoke-expression|iex)\b"
                          r"|(?:^|[;&|]\s*)\.[\\/]"
                          r"|&\s*['\"]", re.I)
STOP_PROC = re.compile(r"\bstop-process\b[^\n]{0,80}?\b(worldserver|loginserver)\b", re.I)
TASKKILL = re.compile(r"\btaskkill\b[^\n]{0,80}?\b(worldserver|loginserver)(?:\.exe)?\b", re.I)
EXE_NAMES = ("worldserver.exe", "loginserver.exe")


def exe_launch(toks):
    """The exe name if this segment's tokens actually LAUNCH worldserver.exe/loginserver.exe -
    the exe is the segment's own command, or Start-Process's target (positional or -FilePath) -
    not merely read, hashed, copied or grepped (audit finding, 2026-09-28: `Get-Item`, `ls`,
    `md5sum`, `Get-FileHash`, `cp`, `sed` over the path are not launches)."""
    if not toks:
        return None
    head_l = toks[0].lower()
    if head_l.endswith(EXE_NAMES):
        return toks[0]
    if head_l != "start-process":
        return None
    i = 1
    while i < len(toks):
        t = toks[i]
        tl = t.lower()
        if tl == "-filepath" and i + 1 < len(toks):
            if toks[i + 1].lower().endswith(EXE_NAMES):
                return toks[i + 1]
            i += 2
            continue
        if not t.startswith("-") and tl.endswith(EXE_NAMES):
            return t
        i += 1
    return None


def dev_server_action(cmd):
    """What dev-server control this command string performs ('dev_servers.ps1', 'stop worldserver',
    'taskkill loginserver', 'start worldserver', ...), or None. Judges the command text only - it
    never runs anything itself."""
    if DEV_SERVERS_SCRIPT.search(cmd) and not (READ_VERB.search(cmd) and not EXEC_MARKER.search(cmd)):
        return "dev_servers.ps1"
    m = STOP_PROC.search(cmd)
    if m:
        return "stop " + m.group(1).lower()
    m = TASKKILL.search(cmd)
    if m:
        return "taskkill " + m.group(1).lower()
    for seg in split_top_level(cmd):
        # powershell=False: comma-splitting is irrelevant to exe-launch detection (only the
        # segment's own head token / Start-Process's target matter, never a comma-array argument)
        exe = exe_launch(shell_tokens(seg, powershell=False) or [])
        if exe:
            return "start " + exe.lower()
    return None


def is_worktree_cwd(cwd):
    """Whether cwd sits in a linked git worktree rather than the main checkout: --git-common-dir
    (shared, points at the main repo's .git) differs from --git-dir (this checkout's own, under
    .git/worktrees/<name> for a linked one). False (assume main checkout) on any doubt - a sub-agent
    that is not provably in its own worktree stays subject to W1."""
    if not cwd or not os.path.isdir(cwd):
        return False
    try:
        def git(arg):
            out = subprocess.run(["git", "rev-parse", arg], cwd=cwd, capture_output=True,
                                  text=True, timeout=3, check=False)
            return out.stdout.strip() if out.returncode == 0 else ""
        common = git("--git-common-dir")
        gitdir = git("--git-dir")
        if not common or not gitdir:
            return False
        return os.path.normcase(os.path.abspath(os.path.join(cwd, common))) != \
            os.path.normcase(os.path.abspath(os.path.join(cwd, gitdir)))
    except Exception:
        return False


def evaluate_dev_server_event(event, worktree_check=is_worktree_cwd):
    """(action, agent_id) when a sub-agent, outside its own worktree, is controlling the dev
    servers - else None. The PM (no agent_id on the event) may always control them."""
    if (event.get("tool_name") or "") not in ("Bash", "PowerShell"):
        return None
    agent_id = event.get("agent_id")
    if not agent_id:
        return None
    cmd = (event.get("tool_input") or {}).get("command") or ""
    if not cmd:
        return None
    action = dev_server_action(cmd)
    if action is None:
        return None
    if worktree_check(event.get("cwd") or ""):
        return None
    return action, agent_id


# ------------------------------------------------------------------ W2: delete by fully qualified path

# "wildcards are allowed, but only for files. Directories and paths up to the file need to be fully
# qualified" (user, 2026-09-28, environment.md sect. 1). A wildcard is fine ONLY in the final,
# file-name segment of an otherwise literal absolute path - never in a directory segment, and never
# together with a recursive flag or on rmdir/rd (either could sweep whole directories).
ENV_ASSIGN = re.compile(r"^\s*(?:[A-Za-z_]\w*=\S*\s+)+")
DELETE_VERBS = {"rm", "rmdir", "remove-item", "ri", "del", "erase", "rd"}
RMDIR_VERBS = {"rmdir", "rd"}
# PowerShell flags that take a following value which is not itself a delete target
VALUE_FLAGS = {"-erroraction", "-filter", "-include", "-exclude", "-credential", "-stream"}
CMD_FLAG = re.compile(r"^/[A-Za-z](?::\S*)?$")  # a cmd.exe-style /s /q /f switch, not a posix path
# a PowerShell `-Flag:value` colon-attached form (`-LiteralPath:'C:\x'`) - shlex/expand_ps_commas
# glue the flag NAME and its FIRST array element into one token, so this has to be split back apart
# before the usual "starts with -" flag test ever sees it, or the whole thing (flag AND value) gets
# misread as an opaque flag and the value is silently lost (security fix, 2026-09-28 review).
COLON_FLAG_VALUE = re.compile(r"^(-[a-z]+):(.+)$", re.I)
PS_BOOL_LITERAL = re.compile(r"^\$(true|false)$", re.I)  # `-Force:$true` - a switch, never a target
TILDE_HOME = re.compile(r"^~[A-Za-z0-9_.\-]*([\\/].*)?$")  # a LEADING ~ only, not e.g. SHADOW~1
VAR_OR_SUBST = re.compile(r"\$\{|\$env:|\$\(|`|\$[A-Za-z_]", re.I)
PERCENT_VAR = re.compile(r"%[A-Za-z_]\w*%")
WILDCARD = re.compile(r"[*?\[\]]")
WIN_ABS = re.compile(r"^[A-Za-z]:[\\/]")
# recursive flags: a single-dash cluster built only from r/f/v/i and containing r (-r, -rf, -fr, -Rf...);
# a PowerShell -Recurse or an accepted abbreviation (-Rec, -Recu, ...); --recursive; cmd.exe /s
BASH_RECURSIVE = re.compile(r"^-[rfvi]*r[rfvi]*$", re.I)
PS_RECURSIVE = re.compile(r"^-rec(u(r(s(e)?)?)?)?$", re.I)
LONG_RECURSIVE = re.compile(r"^--recursive$", re.I)
CMD_RECURSIVE = re.compile(r"^/s$", re.I)
REDIRECT_TOKEN = re.compile(r"^\d*(>>?|<)")  # 2>nul, 2>&1, >>out.log, <in.txt, ... - never a target
HEREDOC_START = re.compile(r"<<-?\s*(['\"]?)(\w+)\1")


def split_top_level(cmd):
    """cmd split into segments at an unquoted ; && || | & { } or a bare newline (a doubled ;/&/|
    counts as one boundary). `{`/`}` are split too (audit finding, 2026-09-28) so a delete nested in
    a PowerShell `if (...) { ... }`/`foreach (...) { ... }`/scriptblock, or a bash `{ ...; }` group
    or function body, is not hidden - this is a flat cut, not real brace-depth parsing, so it can
    over-split (e.g. a literal `{`/`}` inside an unquoted argument), which only ever means an
    argument gets checked as its own segment, never that a real write/delete goes unseen. A segment
    that opens a heredoc (`<<EOF`, `<<-'EOF'`, ...) suspends splitting - the body up to and including
    its terminator line is swallowed whole, not scanned as commands, so text inside one (Python, a
    file's contents, ...) is never mistaken for a typed delete or write."""
    segments = []
    buf = []
    i = 0
    n = len(cmd)
    quote = None
    heredoc_end = None
    while i < n:
        if heredoc_end is not None:
            eol = cmd.find("\n", i)
            line = cmd[i:eol if eol >= 0 else n]
            if line.strip() == heredoc_end:
                heredoc_end = None
            i = (eol + 1) if eol >= 0 else n
            continue
        c = cmd[i]
        if quote:
            buf.append(c)
            if c == quote:
                quote = None
            elif c == "\\" and quote == '"' and i + 1 < n:
                buf.append(cmd[i + 1])
                i += 1
            i += 1
            continue
        if c in ("'", '"'):
            quote = c
            buf.append(c)
            i += 1
            continue
        if c in (";", "&", "|", "\n", "{", "}"):
            j = i + 1
            if c != "\n" and j < n and cmd[j] == c:
                j += 1
            seg = "".join(buf)
            segments.append(seg)
            m = HEREDOC_START.search(seg)
            if m:
                heredoc_end = m.group(2)
            buf = []
            i = j
            continue
        buf.append(c)
        i += 1
    segments.append("".join(buf))
    return [s for s in segments if s.strip()]


def expand_ps_commas(s):
    """s with every UNQUOTED comma - and an @( ... ) array-literal wrapper around them, if present -
    replaced by a space, so a PowerShell comma-separated argument list ('a','b' / "a", "b" / a,b /
    @('a','b')) tokenizes into one element per token. Without this, shlex glues the next element's
    leading comma onto it (live false positive, 2026-09-28: `Remove-Item -LiteralPath
    'C:\\a\\x.png','C:\\a\\y.png'` read its second path as `,'C:\\a\\y.png'`, comma still attached,
    and flagged it as a relative path). A comma INSIDE a quoted argument is left alone - only
    quote-tracking (the same state machine as mask_quotes/split_top_level) decides "unquoted"."""
    out = []
    quote = None
    at_depth = 0
    i = 0
    n = len(s)
    while i < n:
        c = s[i]
        if quote:
            out.append(c)
            if c == quote:
                quote = None
            i += 1
            continue
        if c in ("'", '"'):
            quote = c
            out.append(c)
            i += 1
            continue
        if c == "@" and i + 1 < n and s[i + 1] == "(":
            at_depth += 1
            out.append("  ")
            i += 2
            continue
        if c == ")" and at_depth > 0:
            at_depth -= 1
            out.append(" ")
            i += 1
            continue
        if c == ",":
            out.append(" ")
            i += 1
            continue
        out.append(c)
        i += 1
    return "".join(out)


def shell_tokens(segment, powershell=False):
    """segment's words with quotes stripped, redirections (2>nul, >>out.log, ...) dropped, or None
    if it does not tokenize (unbalanced quotes - fails open: the segment is skipped rather than
    guessed at). `powershell` gates expand_ps_commas: a Bash filename may legitimately contain a
    literal comma (`rm x,y` is ONE target named "x,y"), so comma-splitting only runs for a segment
    that is actually PowerShell - callers pass this from the event's own tool_name (bug found in
    review, 2026-09-28: `rm C:\\...\\x,y` was misread as two targets and `y` flagged as relative)."""
    s = ENV_ASSIGN.sub("", segment, count=1).strip()
    s = re.sub(r"^&\s*", "", s)  # a leading PowerShell call operator
    if powershell:
        s = expand_ps_commas(s)
    try:
        toks = shlex.split(s, posix=False)  # posix=False: never eats backslashes in C:\... paths
    except ValueError:
        return None
    out = []
    for t in toks:
        if REDIRECT_TOKEN.match(t):
            continue
        if len(t) >= 2 and t[0] == t[-1] and t[0] in ("'", '"'):
            t = t[1:-1]
        out.append(t)
    return out


def bad_delete_target(verb, is_recursive, path):
    """Why `path` is not a safe, fully-qualified delete target for this `verb`, or None if it is fine."""
    if not path:
        return "an empty target"
    if VAR_OR_SUBST.search(path):
        return "a variable or command substitution"
    if PERCENT_VAR.search(path):
        return "a %VAR% reference"
    if TILDE_HOME.match(path):
        return "a ~ home-dir reference"
    if WILDCARD.search(path):
        if verb in RMDIR_VERBS:
            return "a wildcard on rmdir/rd (always resolves to directories)"
        if is_recursive:
            return "a wildcard combined with a recursive flag (could sweep directories)"
        sep = max(path.rfind("\\"), path.rfind("/"))
        dir_part = path[:sep + 1] if sep >= 0 else path
        if WILDCARD.search(dir_part):
            return "a wildcard in a directory segment"
        # else: confined to the final file-name segment, non-recursive, not rmdir/rd - allowed
    if WIN_ABS.match(path) or path.startswith("\\\\") or path.startswith("//") or path.startswith("/"):
        return None
    return "a relative path"


def delete_verb_targets(seg, powershell=False):
    """(verb, targets, is_recursive) for an rm/rmdir/Remove-Item/del/erase/rd segment - targets is
    the RAW list (possibly empty for a pipe-fed/no-arg delete), unfiltered by W2's rules, so W3 can
    see every delete target regardless of whether it is a W2 violation. None if this segment is not
    a delete verb at all (git rm is exempt - see find_delete_hits, which also handles `find -delete`/
    `find -exec rm`, neither of which has one static path for this to return). `powershell` passes
    straight through to shell_tokens - see its docstring; it also gates the colon-form fix below
    (bash has no `-flag:value` syntax).

    Security fix, 2026-09-28 review: `-LiteralPath:'C:\\a','C:\\b'` (colon, not space, before the
    first value) used to be swallowed whole as an opaque flag token - `t.startswith("-")` matched
    the ENTIRE `-LiteralPath:C:\\a` string, so it went straight into `flags` and its value never
    reached `targets` at all, regardless of array position. Fixed by splitting a colon-attached
    flag+value apart FIRST: a value-consuming flag (VALUE_FLAGS) or a boolean literal
    (`-Force:$true`) is still discarded, but any other colon value is a real target, and - matching
    the space form - every comma-split element that follows it, up to the next flag, is one too."""
    toks = shell_tokens(seg, powershell)
    if not toks or toks[0].lower() not in DELETE_VERBS:
        return None
    head_l = toks[0].lower()
    flags = []
    targets = []
    i = 1
    while i < len(toks):
        t = toks[i]
        tl = t.lower()
        if tl == "--":
            i += 1
            continue
        m = COLON_FLAG_VALUE.match(t) if powershell else None
        if m:
            base_flag = m.group(1)
            value = m.group(2)
            if len(value) >= 2 and value[0] == value[-1] and value[0] in ("'", '"'):
                value = value[1:-1]
            flags.append(base_flag)
            if base_flag.lower() in VALUE_FLAGS or PS_BOOL_LITERAL.match(value):
                i += 1
                continue
            targets.append(value)
            j = i + 1
            while j < len(toks) and not toks[j].startswith("-") and not CMD_FLAG.match(toks[j]):
                targets.append(toks[j])
                j += 1
            i = j
            continue
        if t.startswith("-") or CMD_FLAG.match(t):
            flags.append(t)
            i += 2 if tl in VALUE_FLAGS else 1
            continue
        targets.append(t)
        i += 1
    is_recursive = any(BASH_RECURSIVE.match(f) or PS_RECURSIVE.match(f) or LONG_RECURSIVE.match(f)
                        or CMD_RECURSIVE.match(f) for f in flags)
    return toks[0], targets, is_recursive


def find_delete_hits(cmd, powershell=False):
    """[(segment, verb, target, reason), ...] for every unsafe (W2) delete in this command string.
    target is None for a `find -delete` / `find -exec rm`, or a delete with no explicit path
    (pipe-fed, or none given at all). `powershell` (from the event's own tool_name) gates whether a
    comma in a target is a PowerShell array separator or a literal Bash filename character."""
    out = []
    for seg in split_top_level(cmd):
        toks = shell_tokens(seg, powershell)
        if not toks:
            continue
        head_l = toks[0].lower()
        if head_l == "git":
            continue  # git rm is git's own history, not an arbitrary filesystem delete by path
        if head_l == "find":
            if any(t.lower() == "-delete" for t in toks):
                out.append((seg.strip(), "find", None, "a find -delete (target is not a static path)"))
            for i in range(len(toks) - 1):
                if toks[i].lower() == "-exec" and toks[i + 1].lower() == "rm":
                    out.append((seg.strip(), "find", None, "a find -exec rm (target is not a static path)"))
            continue
        d = delete_verb_targets(seg, powershell)
        if d is None:
            continue
        verb, targets, is_recursive = d
        if not targets:
            out.append((seg.strip(), verb, None, "no explicit path (possibly pipe-fed)"))
            continue
        for t in targets:
            why = bad_delete_target(head_l, is_recursive, t)
            if why:
                out.append((seg.strip(), verb, t, why))
    return out


def evaluate_shell_event(event, worktree_check=is_worktree_cwd):
    """[(rule_id, detail), ...] for a Bash/PowerShell PreToolUse event: W1 (detail is the action
    string) and W2 (detail is (segment, verb, target, reason)). split_top_level splits on a bare
    newline too and swallows heredoc bodies whole, so a delete on its own line, or one glommed onto
    a following command by an editor's line breaks, is still seen on its own; a heredoc body's text
    is never scanned as commands. Not covered: a delete verb that is not the first word of its own
    segment even so - `bash -c "... ; rm ..."`'s inner `rm` is one more token of the outer `bash`
    segment, not a segment of its own - or a delete inside `python -c "..."` (os.remove,
    shutil.rmtree), since neither is a shell command this parser can see; see RULES.md."""
    hits = []
    hit = evaluate_dev_server_event(event, worktree_check=worktree_check)
    if hit is not None:
        action, _agent_id = hit
        hits.append(("W1", action))
    if (event.get("tool_name") or "") in ("Bash", "PowerShell"):
        cmd = (event.get("tool_input") or {}).get("command") or ""
        if cmd:
            powershell = (event.get("tool_name") or "") == "PowerShell"
            for seg, verb, target, reason in find_delete_hits(cmd, powershell):
                hits.append(("W2", (seg, verb, target, reason)))
    hits.extend(evaluate_write_paths_shell(event))
    return hits


def log_shell_hits(event, hits, ms):
    os.makedirs(os.path.dirname(HITS_PATH), exist_ok=True)
    try:
        if os.path.getsize(HITS_PATH) > LOG_MAX_BYTES:
            os.replace(HITS_PATH, HITS_PATH + ".1")
    except OSError:
        pass
    ts = time.strftime("%Y-%m-%dT%H:%M:%S%z")
    with open(HITS_PATH, "a", encoding="ascii", newline="\n") as fh:
        for rid, detail in hits:
            if rid == "W1":
                sample = [detail]
            elif rid == "W2":
                seg, verb, target, reason = detail
                sample = [excerpt("%s -> %s: %s" % (verb, target or "(no path)", reason))]
            elif rid == "W3":
                seg, verb, raw, bad = detail
                sample = [excerpt("%s -> %s (resolves outside root: %s)" % (verb, raw, bad))]
            else:  # W3-unresolved
                seg, verb, raw = detail
                sample = [excerpt("%s -> %s (unresolvable, not judged)" % (verb, raw))]
            fh.write(json.dumps({
                "ts": ts, "mode": "enforce" if rid in ENFORCE else MODE, "rule": rid,
                "tool": event.get("tool_name"), "file": None, "whole": None, "n": 1,
                "lines": [], "sample": sample,
                "session": event.get("session_id"), "agent": event.get("agent_id"),
                "ms": ms, "msg": MSG.get(rid, ""),
            }, ensure_ascii=True) + "\n")


def decide_shell(event, hits, enforce=None):
    """The PreToolUse deny for the hits whose id is enforced, or None. W1 never denies (never in
    ENFORCE); W2 and W3 are BOTH in the real ENFORCE ({"W2", "W3"}, the user's call, 2026-09-28), so
    a genuine hit of either denies right now, live. W3-unresolved NEVER denies, even if ENFORCE
    somehow contained that exact string - it is excluded unconditionally, not just by ENFORCE's
    current contents."""
    enforce = ENFORCE if enforce is None else enforce
    denied = [(rid, detail) for rid, detail in hits if rid in enforce and rid != "W3-unresolved"]
    if not denied:
        return None
    reasons = []
    for rid, detail in denied:
        if rid == "W1":
            reasons.append("W1: %s - %s" % (detail, MSG.get(rid, "")))
        elif rid == "W2":
            seg, _verb, target, reason = detail
            where = target or "(no explicit path)"
            reasons.append("W2: `%s` -> %s: %s - %s" % (excerpt(seg), where, reason, MSG.get(rid, "")))
        else:  # W3
            seg, _verb, raw, bad = detail
            reasons.append("W3: `%s` -> %s (resolves to %s, outside the allowed roots) - %s"
                            % (excerpt(seg), raw, bad, MSG.get(rid, "")))
    return {"hookSpecificOutput": {"hookEventName": "PreToolUse", "permissionDecision": "deny",
                                   "permissionDecisionReason": " | ".join(reasons)}}


# ------------------------------------------------------------------ W3: writes stay inside the root

# "any write outside of the C:\...\Helbreath is rejected" ... "Or in our case, the working directory
# claude has referenced" (user, 2026-09-28, environment.md sect. 1 / CLAUDE.md). Generalized so it is
# a straight copy, not a rewrite, if this ever becomes a global hook (see RULES.md sect. 25): the
# root is read from the environment/hook input, never hard-coded to Helbreath, and the allow-list
# (user, same day: "Memory folders should be allowed by default", "C:\Users\ShadowEvil\.claude this
# entire folder should be allowed") is derived from Path.home(), not spelled out either.
MSYS_DRIVE = re.compile(r"^/([A-Za-z])(/.*)?$")
SHORT83_SEG = re.compile(r"^[^\\/]{1,8}~\d[^\\/]*$")
# A plausible ABSOLUTE Windows path shape: drive-letter (C:\...) or UNC (\\server\share...) - ported
# verbatim from the global hook's hooklib/paths.py, same 2026-09-28 hotfix. Used only to sanity-check
# os.path.realpath()'s OWN output inside resolve_real_prefix below, never a raw un-resolved target.
PLAUSIBLE_ABS_WINDOWS_PATH = re.compile(r"^(?:[A-Za-z]:\\|\\\\)")
# "copy"/"move"/"ren" added here for cmd.exe's own builtins (positional-only, no -Destination
# concept) - a segment actually typed in PowerShell never reaches this set at all, since
# verb_write_targets checks PS_WRITE_CMDLETS (which has its OWN, flag-aware "copy"/"move"/"ren"
# aliases below) FIRST whenever `powershell` is True (2026-09-28 audit fix).
WRITE_VERBS_ALL_POS = {"mkdir", "touch"}
WRITE_VERBS_LAST_POS = {"cp", "mv", "install", "ln", "copy", "move", "ren"}
# pos_greedy: whether every positional from pos_index to the end belongs to the destination
# (True), or only the single token at pos_index (False). Set-Content/Add-Content's positional
# after the path is -Value (content, not a second destination) and Out-File's is an encoding name
# - collecting "idx to end" for those three treats content that looks like a path as an extra
# write target (2026-09-28 review: `Set-Content notes.txt 'C:\...\other-repo\notes.txt'` gave a
# false-positive hit, 1 staged vs 0 live). Accepted narrower coverage: a positional comma-array AT
# the destination slot itself is read as only its first element for these three - named
# -Path/-FilePath still gets full array coverage via the "named" branch.
PS_WRITE_CMDLETS = {
    "new-item": {"dest_flags": ("-path",), "pos_index": 0, "pos_greedy": True},
    "set-content": {"dest_flags": ("-path", "-filepath"), "pos_index": 0, "pos_greedy": False},
    "add-content": {"dest_flags": ("-path", "-filepath"), "pos_index": 0, "pos_greedy": False},
    "out-file": {"dest_flags": ("-filepath", "-path"), "pos_index": 0, "pos_greedy": False},
    "copy-item": {"dest_flags": ("-destination",), "pos_index": 1, "pos_greedy": True},
    "move-item": {"dest_flags": ("-destination",), "pos_index": 1, "pos_greedy": True},
    "rename-item": {"dest_flags": ("-newname",), "pos_index": 1, "pos_greedy": True},
    "expand-archive": {"dest_flags": ("-destinationpath",), "pos_index": 1, "pos_greedy": True},
    # 2026-09-28 PowerShell write-surface audit (reviewer finding: Tee-Object, the CMDLET name, not
    # its "tee" alias, was missing entirely - `... | Tee-Object -FilePath 'C:\outside\evil.txt'`
    # gave 0 W3 hits, ENFORCED live, and could forge W4's witness store the same way). Added while
    # auditing the rest of the surface - see PS_ALIASES below for the alias names routed to these
    # same specs; New-Item -ItemType Directory, Set-Content -Stream, and cmd.exe `type/echo > f`
    # were already covered (a flag / an existing redirect) and needed no change.
    "tee-object": {"dest_flags": ("-filepath", "-literalpath"), "pos_index": 0, "pos_greedy": True},
    "export-csv": {"dest_flags": ("-path", "-literalpath"), "pos_index": 0, "pos_greedy": True},
    "export-clixml": {"dest_flags": ("-path", "-literalpath"), "pos_index": 0, "pos_greedy": True},
    "compress-archive": {"dest_flags": ("-destinationpath",), "pos_index": 1, "pos_greedy": True},
    "start-transcript": {"dest_flags": ("-path",), "pos_index": 0, "pos_greedy": True},
}
# Real PowerShell aliases/functions for several of the cmdlets above - each shares its canonical
# cmdlet's EXACT spec (same dict object, not a copy). "tee" maps to Tee-Object (single -FilePath,
# no array) here - NOT the same shape as a genuine Bash/cmd `tee`, which can duplicate output to
# several files; that stays the separate, simpler branch in verb_write_targets, reached only when
# `powershell` is False. [IO.File]::WriteAllText(...) and any other [Type]::Method(...) .NET call,
# and `cmd /c copy ...` as a WRAPPING sub-command, are deliberately left out - unbounded surface for
# a static parser, and a nested shell invocation this hook does not unwrap, respectively.
PS_ALIASES = {
    "ni": "new-item", "mkdir": "new-item", "md": "new-item",
    "sc": "set-content",
    "ac": "add-content",
    "cpi": "copy-item", "copy": "copy-item",
    "mi": "move-item", "move": "move-item",
    "ren": "rename-item", "rni": "rename-item",
    "tee": "tee-object",
}
for _alias, _canonical in PS_ALIASES.items():
    PS_WRITE_CMDLETS[_alias] = PS_WRITE_CMDLETS[_canonical]
del _alias, _canonical
REDIRECT_RE = re.compile(r"(\d*)(>>|>)\s*('[^']*'|\"[^\"]*\"|\S+)")
NULL_TARGETS = {"/dev/null", "nul", "$null"}


def w3_root(event):
    """The project root: CLAUDE_PROJECT_DIR from the hook environment, else the hook input's own
    `cwd`. Never hard-coded - this is what makes W3 a copy-paste, not a rewrite, for another project
    or a global hook.

    Short-name-expanded AND real-path-resolved (2026-09-28 fixes, both ported from the global hook's
    hooklib/paths.py, and both previously missing here even though w3_resolve() already applied them
    to the TARGET side of the same comparison): a root reported in 8.3 form (CLAUDE_PROJECT_DIR or
    `cwd` from a shell that resolves it that way) never prefix-matched its own correctly-expanded
    targets, so every write looked like it fell outside the root; and an NTFS junction (`mklink /J`,
    no admin needed) makes a path that LOOKS like it is under this root actually land somewhere
    else, or vice versa - resolve_real_prefix closes that the same way it does on the global side."""
    root = os.environ.get("CLAUDE_PROJECT_DIR") or event.get("cwd") or ""
    return resolve_real_prefix(expand_short_names(os.path.normpath(root))) if root else None


@lru_cache(maxsize=128)
def resolve_real_prefix(path):
    """`path` with any NTFS junction or symlink reparse point along its EXISTING prefix resolved to
    its real target, via os.path.realpath - ported verbatim from the global hook's
    hooklib/paths.py.resolve_real_prefix (2026-09-28 junction/symlink review). Probed there:
    Windows' realpath (Python 3.8+) resolves a real junction correctly, leaves a not-yet-created
    tail appended unresolved, is a safe no-op on an ordinary path or one with no real ancestor at
    all, and costs ~0.03-0.06ms per call even on a nonexistent path. Fails open (returns `path`
    unchanged) on any error.

    Result-shape guard (2026-09-28 hotfix, ported from the same global fix): realpath does not raise
    on a garbage "target" mis-extracted by the shell parser (a nested-quote nightmare inside a
    `python -c` heredoc, misread as a redirect - see find_redirects/mask_quotes); it can hand back a
    nonsense string that no longer looks like an absolute Windows path at all, which then fails
    every prefix check and gets treated as "outside" instead of the harmless non-path text it
    actually was. realpath's output is trusted only when still drive-letter or UNC shaped; anything
    else falls back to the pre-realpath value.

    Memoized (2026-09-28 latency hotfix, lru_cache(maxsize=128), same reasoning as the global hook):
    w3_root() and w3_resolve() each call this independently over the same handful of distinct
    strings per event; safe because every hook invocation is a fresh, short-lived process."""
    if not path:
        return path
    try:
        resolved = os.path.realpath(path)
    except Exception:
        return path
    if PLAUSIBLE_ABS_WINDOWS_PATH.match(resolved):
        return resolved
    return path


def msys_to_windows(p):
    """An MSYS/Git-Bash path (`/c/Users/...`) as `C:\\Users\\...`; any other path just gets its
    slashes normalized to backslashes."""
    if not p:
        return p
    p = p.strip()
    m = MSYS_DRIVE.match(p)
    if m:
        rest = (m.group(2) or "").lstrip("/")
        return m.group(1).upper() + ":\\" + rest.replace("/", "\\")
    return p.replace("/", "\\")


def expand_short_names(path):
    """path with any existing-ancestor Windows 8.3 short-name segment (SHADOW~1, ...) expanded to
    its long form via the OS. Only queries the filesystem when a segment looks 8.3-shaped, and only
    down to the first ancestor that does not exist - nothing not yet on disk can have a short-name
    alias, so a freshly-typed new file/dir tail is left exactly as written. Fails open per segment:
    any OS error just keeps that segment as typed."""
    if not re.match(r"^[A-Za-z]:\\", path):
        return path
    parts = [p for p in path[3:].split("\\") if p]
    if not any(SHORT83_SEG.match(p) for p in parts):
        return path
    drive = path[:3]
    resolved = drive
    out = []
    existing = True
    for part in parts:
        candidate = resolved + part
        if existing and os.path.exists(candidate):
            try:
                buf = ctypes.create_unicode_buffer(4096)
                n = ctypes.windll.kernel32.GetLongPathNameW(candidate, buf, 4096)
                if n and n < 4096:
                    candidate = buf.value
                    part = candidate.rsplit("\\", 1)[-1]
            except Exception:
                pass
            resolved = candidate + "\\"
        else:
            existing = False
            resolved = candidate + "\\"
        out.append(part)
    return drive + "\\".join(out)


def w3_allowed_roots(event):
    """[project root, home()/.claude] - the two directories a write may land under. Either may be
    None/unavailable; callers only need at least one to check against.

    home()/.claude is also short-name-expanded and real-path-resolved (2026-09-28 fixes) - the same
    8.3 and junction/symlink gaps apply to it as to the project root above."""
    roots = []
    root = w3_root(event)
    if root:
        roots.append(os.path.normpath(msys_to_windows(root)))
    try:
        home_claude = resolve_real_prefix(expand_short_names(str(Path.home() / ".claude")))
        roots.append(os.path.normpath(home_claude))
    except Exception:
        pass
    return roots


def w3_is_inside(root, target):
    root_n = os.path.normcase(root.rstrip("\\")) + "\\"
    target_n = os.path.normcase(target.rstrip("\\")) + "\\"
    return target_n.startswith(root_n)


def w3_resolve(raw_target, event):
    """raw_target resolved to an absolute, short-name-expanded Windows path: MSYS-mapped, joined
    against the hook input's cwd if relative (also MSYS-mapped), `..` collapsed lexically by
    os.path.normpath (never touching the filesystem), short names expanded, then any junction/
    symlink reparse point along its EXISTING prefix resolved to its real target (resolve_real_prefix,
    2026-09-28 fix)."""
    target = msys_to_windows(raw_target.strip().strip('"').strip("'"))
    if not re.match(r"^[A-Za-z]:\\", target) and not target.startswith("\\\\"):
        base = msys_to_windows(event.get("cwd") or "")
        target = os.path.normpath(os.path.join(base, target)) if base else os.path.normpath(target)
    else:
        target = os.path.normpath(target)
    return resolve_real_prefix(expand_short_names(target))


def w3_violation(raw_target, event):
    """The resolved path if `raw_target` (as typed) falls outside every allowed root, else None.
    Reads the filesystem (stat calls only, via expand_short_names/resolve_real_prefix - never a
    write) to resolve short names and any junction/symlink reparse point; never touches the
    network."""
    if not raw_target:
        return None
    roots = w3_allowed_roots(event)
    if not roots:
        return None
    target = w3_resolve(raw_target, event)
    if any(w3_is_inside(r, target) or os.path.normcase(target) == os.path.normcase(r) for r in roots):
        return None
    return target


def w3_tool_targets(tool, ti):
    if tool == "NotebookEdit":
        p = ti.get("notebook_path")
        return [p] if p else []
    if tool in ("Write", "Edit", "MultiEdit"):
        p = ti.get("file_path")
        return [p] if p else []
    return []


def evaluate_write_path_event(event):
    """[(raw_target, resolved_bad_path), ...] - W3 over a Write/Edit/MultiEdit/NotebookEdit event."""
    tool = event.get("tool_name") or ""
    out = []
    for t in w3_tool_targets(tool, event.get("tool_input") or {}):
        bad = w3_violation(t, event)
        if bad is not None:
            out.append((t, bad))
    return out


def log_write_path_hits(event, hits, ms):
    os.makedirs(os.path.dirname(HITS_PATH), exist_ok=True)
    try:
        if os.path.getsize(HITS_PATH) > LOG_MAX_BYTES:
            os.replace(HITS_PATH, HITS_PATH + ".1")
    except OSError:
        pass
    ts = time.strftime("%Y-%m-%dT%H:%M:%S%z")
    with open(HITS_PATH, "a", encoding="ascii", newline="\n") as fh:
        for raw, bad in hits:
            fh.write(json.dumps({
                "ts": ts, "mode": "enforce" if "W3" in ENFORCE else MODE, "rule": "W3",
                "tool": event.get("tool_name"), "file": None, "whole": None, "n": 1,
                "lines": [], "sample": [excerpt("%s -> %s" % (raw, bad))],
                "session": event.get("session_id"), "agent": event.get("agent_id"),
                "ms": ms, "msg": MSG.get("W3", ""),
            }, ensure_ascii=True) + "\n")


def decide_write_path(event, hits, enforce=None):
    enforce = ENFORCE if enforce is None else enforce
    if "W3" not in enforce or not hits:
        return None
    reasons = ["W3: `%s` -> %s - %s" % (excerpt(raw), bad, MSG.get("W3", "")) for raw, bad in hits]
    return {"hookSpecificOutput": {"hookEventName": "PreToolUse", "permissionDecision": "deny",
                                   "permissionDecisionReason": " | ".join(reasons)}}


# PowerShell switch parameters (take no value) seen on the cmdlets in PS_WRITE_CMDLETS. Any OTHER
# "-Flag" is assumed to consume the next token as ITS value (the common case for a PS parameter,
# e.g. `-ItemType Directory`) so that value is never mistaken for a positional destination.
PS_SWITCH_FLAGS = {"-force", "-recurse", "-whatif", "-confirm", "-verbose", "-passthru",
                    "-noclobber", "-append", "-nonewline", "-directory", "-file"}

# 2026-09-28 PowerShell write-surface audit (reviewer-requested, after the Tee-Object gap):
# ALREADY COVERED, no change: `New-Item -ItemType Directory` (a flag on New-Item, already listed);
#   `Set-Content -Stream <name>` (an ADS of an already-checked path, not a second path); cmd.exe
#   `type f > out` / `echo x > out` (a real redirect regardless of verb, find_redirects catches it).
# ADDED: Tee-Object (priority fix) + Export-Csv, Export-Clixml, Compress-Archive -DestinationPath,
#   Start-Transcript -Path, plus PS_ALIASES (ni/mkdir/md, sc, ac, cpi/copy, mi/move, ren/rni, tee) -
#   these used to fall through to the cruder "last positional is the destination" branches, or (for
#   `cp`/`mv` used as a PS alias with a NAMED -Destination) never reached the flag-aware parsing at
#   all.
# LEFT OUT: `[IO.File]::WriteAllText(...)` and any other [Type]::Method(...) .NET call - unbounded
#   surface for a static parser, effectively arbitrary code execution, same stance as an
#   unresolvable $variable target; `cmd /c copy ...` as a WRAPPING sub-command - not unwrapped and
#   re-parsed (a general nested-shell limitation, not specific to copy/move/ren).


def ps_write_targets(toks):
    """[dest_token, ...] for a PowerShell write cmdlet invocation - possibly several: a dest flag's
    value is PowerShell array-typed (`-Path 'a','b'`), so once shell_tokens has comma-split it into
    consecutive tokens, EVERY one up to the next flag belongs to it, not just the first (security
    fix, 2026-09-28 review: returning only the first silently dropped later array elements from
    W3's own root check - `New-Item -Path '<in-root>\\a','C:\\x\\b'` gave 0 hits). Named
    -Path/-Destination/... wins; else the cmdlet's own positional destination slot (see
    PS_WRITE_CMDLETS).

    Second security fix, 2026-09-28 re-review: the COLON form (`-Path:'a','b'`, no space before the
    first value) only ever added that one `m.group(2)` value and never ran the "collect every
    following non-flag token" loop the space form uses - so `New-Item -Path:'<in-root>\\a',
    'C:\\x\\evil.txt'` still gave 0 hits even after the first fix above. Fixed by running the SAME
    collect-loop after a colon match too, seeded with its captured (quote-stripped) value first.

    Third security fix, 2026-09-28 re-review (hotfix2 review): `-Path:@(...)`, an @()-wrapped array
    attached directly to the colon, evades both fixes above. expand_ps_commas turns "@(" into spaces
    before tokenizing, so the token that reaches here is a BARE `-Path:` with nothing after the
    colon - matching neither the colon-value regex nor a plain "-path", so it fell into the
    "unrecognized flag, discard its value" branch, silently eating the first array element.  Fixed
    by also recognizing a bare trailing-colon token and mapping it to the same flag name; once
    `base_flag` reads "-path" either way, the existing dest_flags branch and its collect-loop
    (already fixed above) handle it identically to every other form."""
    spec = PS_WRITE_CMDLETS.get(toks[0].lower())
    if spec is None:
        return []
    named = []
    positionals = []
    i = 1
    while i < len(toks):
        t = toks[i]
        tl = t.lower()
        m = re.match(r"^(-[a-z]+):(.+)$", t, re.I)
        bare_colon = re.match(r"^(-[a-z]+):$", t, re.I)
        base_flag = (m.group(1).lower() if m else
                     (bare_colon.group(1).lower() if bare_colon else
                      (tl if tl.startswith("-") else None)))
        if base_flag:
            if base_flag in spec["dest_flags"]:
                if m:
                    value = m.group(2)
                    if len(value) >= 2 and value[0] == value[-1] and value[0] in ("'", '"'):
                        value = value[1:-1]
                    named.append(value)
                j = i + 1
                while j < len(toks) and not toks[j].startswith("-"):
                    named.append(toks[j])
                    j += 1
                i = j - 1
            elif not m and base_flag not in PS_SWITCH_FLAGS and i + 1 < len(toks) \
                    and not toks[i + 1].startswith("-"):
                i += 1  # an unrecognized flag's own value - skip it too, not a positional
            i += 1
            continue
        positionals.append(t)
        i += 1
    if named:
        return named
    idx = spec["pos_index"]
    # Fourth security fix (hotfix2's final review, 2026-09-28, pre-existing - identical in the live
    # hook this was copied from): a POSITIONAL comma-array (no flag at all), e.g.
    # `New-Item 'C:\a','C:\x\evil'` or `Copy-Item x 'C:\a','C:\x\evil'`, checked only
    # positionals[idx] - the single element AT the destination's slot - never the rest of the array
    # sitting right after it in the SAME positionals list (every comma-split element that is not
    # itself a flag's value already lands in `positionals`, in order). Fixed by returning every
    # positional from `idx` to the end - but ONLY for cmdlets where nothing else ever follows the
    # destination positionally (see pos_greedy below).
    #
    # Fifth security fix, correcting the fourth (2026-09-28 re-review, false positive): Set-Content
    # and Add-Content DO place something after their destination positional - -Value, arbitrary
    # content, not a second destination - and Out-File's is an encoding name. The fourth fix's
    # blanket "idx to end" wrongly treated that content as an extra destination, e.g.
    # `Set-Content notes.txt 'C:\...\other-repo\notes.txt'` fired a hit with nothing live. Fixed
    # with the pos_greedy flag on PS_WRITE_CMDLETS: greedy (idx-to-end) only where nothing follows
    # the destination positionally; the other three read just the single token at idx.
    if idx >= len(positionals):
        return []
    if spec.get("pos_greedy", True):
        return positionals[idx:]
    return [positionals[idx]]


def mask_quotes(s):
    """s with every quoted character (including the quote marks) replaced by 'x', same length -
    so a regex can be run against it to find only UNQUOTED matches, then re-sliced out of the
    original s by span (masking never changes any character's position)."""
    out = list(s)
    quote = None
    for i, c in enumerate(s):
        if quote:
            if c == quote:
                quote = None
            else:
                out[i] = "x"
            continue
        if c in ("'", '"'):
            quote = c
            out[i] = "x"
    return "".join(out)


def find_redirects(seg):
    """[(op, target), ...] for every real, UNQUOTED file redirect in `seg` - `2>&1` fd dups, null
    targets (/dev/null, NUL, $null), and a `>` that only appears inside a quoted string (an argument
    to `echo`, say) are all excluded."""
    out = []
    masked = mask_quotes(seg)
    for m in REDIRECT_RE.finditer(masked):
        op = (m.group(1) or "") + m.group(2)
        raw = seg[m.start(3):m.end(3)]  # the REAL text at this span, not the masked placeholder
        if re.match(r"^&\d+$", raw):
            continue
        quoted = len(raw) >= 2 and raw[0] == raw[-1] and raw[0] in ("'", '"')
        t = raw[1:-1] if quoted else raw.rstrip(")]};,")  # an unquoted target's trailing shell
        # punctuation - `2>/dev/null)` closing a subshell - is never part of the actual filename
        if t.lower() in NULL_TARGETS:
            continue
        out.append((op, t))
    return out


def verb_write_targets(seg, powershell=False):
    """[(verb, target), ...] for mkdir/touch/cp/mv/install/ln/tee (incl. aliases - PS_ALIASES), git
    worktree add, git clone with an explicit destination, and the PowerShell write cmdlets - every
    OTHER statically-visible write destination besides a redirect or a delete (find_delete_hits
    already covers those). `powershell` passes straight through to shell_tokens (see its docstring)
    AND, since 2026-09-28, gates which branch several overloaded verb names resolve to:
    `copy`/`move`/`ren`/`tee` are real PowerShell aliases (Copy-Item/Move-Item/Rename-Item/
    Tee-Object, each flag-aware - e.g. -Destination) as well as separate cmd.exe builtins or a
    genuine Bash/coreutils tool (positional-only, and for `tee`, able to write several files at
    once) - so PS_WRITE_CMDLETS is checked FIRST whenever `powershell` is True, before any of these
    names could instead match the cruder positional-only branches below. Security note, 2026-09-28
    review: a PowerShell comma-array write target (e.g. `New-Item -Path 'a','b'`) MUST be split here
    too, or its second element bypasses W3's root check entirely - this was live for one review
    cycle."""
    toks = shell_tokens(seg, powershell)
    if not toks:
        return []
    head_l = toks[0].lower()
    if powershell and head_l in PS_WRITE_CMDLETS:
        return [(toks[0], t) for t in ps_write_targets(toks)]
    positionals = [t for t in toks[1:] if not t.startswith("-") and not CMD_FLAG.match(t)]
    out = []
    if head_l in WRITE_VERBS_ALL_POS:
        out.extend((toks[0], p) for p in positionals)
    elif head_l in WRITE_VERBS_LAST_POS:
        if positionals:
            out.append((toks[0], positionals[-1]))
    elif head_l == "tee":
        out.extend((toks[0], p) for p in positionals)
    elif head_l == "git":
        if len(toks) >= 3 and toks[1].lower() == "worktree" and toks[2].lower() == "add":
            args = [t for t in toks[3:] if not t.startswith("-")]
            if args:
                out.append(("git worktree add", args[0]))
        elif len(toks) >= 2 and toks[1].lower() == "clone":
            args = [t for t in toks[2:] if not t.startswith("-")]
            if len(args) >= 2:
                out.append(("git clone", args[1]))
    elif head_l in PS_WRITE_CMDLETS:
        for t in ps_write_targets(toks):
            out.append((toks[0], t))
    return out


def find_write_targets(cmd, powershell=False):
    """[(segment, verb, raw_target), ...] for every statically-visible write destination in `cmd`:
    redirects, tee, cp/mv/install/ln/mkdir/touch, the PowerShell write cmdlets, `git worktree add`,
    `git clone` with an explicit destination, and every delete target - ALL of them, via
    delete_verb_targets, not just find_delete_hits' W2 VIOLATIONS, since a delete W2 considers fully
    qualified can still resolve outside the project root (a delete is a write too - W2 covers HOW it
    must be written; W3 covers WHERE). Not covered: files a program writes on its own (MSBuild temp
    files, pip, git internals) and a write inside `python -c "..."` - see RULES.md. `powershell`
    (from the event's own tool_name) is passed to BOTH delete_verb_targets and verb_write_targets -
    a live W3 bypass, 2026-09-28 review: a comma-array's later elements (`Remove-Item -LiteralPath
    'in-root\\a','C:\\Windows\\System32\\evil.dll'`, `New-Item -Path 'in-root\\a','C:\\x\\b'`) went
    unchecked when only find_delete_hits (W2) had powershell threaded through, since W3 walks the
    SAME command through its own, separate calls to these two functions."""
    out = []
    for seg in split_top_level(cmd):
        d = delete_verb_targets(seg, powershell)
        if d is not None:
            verb, targets, _is_recursive = d
            for t in targets:
                out.append((seg.strip(), verb, t))
        for op, tgt in find_redirects(seg):
            out.append((seg.strip(), op, tgt))
        for verb, tgt in verb_write_targets(seg, powershell):
            out.append((seg.strip(), verb, tgt))
    return out


def evaluate_write_paths_shell(event):
    """[(rule_id, detail), ...]: 'W3' (detail is (segment, verb, raw_target, resolved_bad_path)) for
    a statically-resolvable target outside every allowed root, 'W3-unresolved' (detail is (segment,
    verb, raw_target), always log-only, NEVER a candidate for ENFORCE regardless of its contents) for
    a target this parser cannot resolve ($var, a substitution) - W2 already handles an unresolvable
    delete target, and blocking every $var redirect would be worse than missing some."""
    hits = []
    tool = event.get("tool_name") or ""
    if tool not in ("Bash", "PowerShell"):
        return hits
    cmd = (event.get("tool_input") or {}).get("command") or ""
    if not cmd:
        return hits
    powershell = tool == "PowerShell"
    for seg, verb, raw in find_write_targets(cmd, powershell):
        if VAR_OR_SUBST.search(raw):
            hits.append(("W3-unresolved", (seg, verb, raw)))
            continue
        bad = w3_violation(raw, event)
        if bad is not None:
            hits.append(("W3", (seg, verb, raw, bad)))
    return hits


def main_shell():
    """Hook entry for PreToolUse Bash|PowerShell: W1 (dev servers), W2 (delete paths) and W3 (write
    paths). W1 is always log-only; W2 and W3 deny when their ids are in ENFORCE.
    Fails open: any error allows the call and prints nothing."""
    try:
        started = time.time()
        event = json.loads(sys.stdin.read() or "{}")
        hits = evaluate_shell_event(event)
        if hits:
            try:
                log_shell_hits(event, hits, int((time.time() - started) * 1000))
            except Exception:
                pass
            verdict = decide_shell(event, hits)
            if verdict is not None:
                sys.stdout.write(json.dumps(verdict, ensure_ascii=True))
                sys.stdout.flush()
    except Exception:
        pass
    sys.exit(0)

# ------------------------------------------------------------------ W5 begin: agents do not spawn agents
# Lift target: rules/dispatch/w5_agent_spawns_agent.py (its MSG entry, W5_CASES and w5_self_test move with it).

AGENT_TOOLS = ("Agent", "Task")  # `Task` is the older name of the Agent tool


def evaluate_agent_spawn_event(event):
    """(target subagent_type, agent_id, description) when a call to the Agent tool is made from
    INSIDE a sub-agent, else None. Keyed on `agent_id` alone: it is present only in a sub-agent's
    hook input. `agent_type` is not a signal - a main session started with `--agent` carries it too.
    The PM (no agent_id) may always dispatch."""
    if (event.get("tool_name") or "") not in AGENT_TOOLS:
        return None
    agent_id = event.get("agent_id")
    if not agent_id:
        return None
    ti = event.get("tool_input")
    ti = ti if isinstance(ti, dict) else {}
    target = str(ti.get("subagent_type") or "(default)")
    return target, agent_id, str(ti.get("description") or "")


def log_agent_spawn_hits(event, hit, ms):
    os.makedirs(os.path.dirname(HITS_PATH), exist_ok=True)
    try:
        if os.path.getsize(HITS_PATH) > LOG_MAX_BYTES:
            os.replace(HITS_PATH, HITS_PATH + ".1")
    except OSError:
        pass
    target, agent_id, description = hit
    with open(HITS_PATH, "a", encoding="ascii", newline="\n") as fh:
        fh.write(json.dumps({
            "ts": time.strftime("%Y-%m-%dT%H:%M:%S%z"), "mode": "enforce" if "W5" in ENFORCE else MODE,
            "rule": "W5", "tool": event.get("tool_name"), "file": None, "whole": None, "n": 1,
            "lines": [], "sample": [excerpt("spawn %s: %s" % (target, description))],
            "session": event.get("session_id"), "agent": agent_id, "agent_type": event.get("agent_type"),
            "ms": ms, "msg": MSG.get("W5", ""),
        }, ensure_ascii=True) + "\n")


def decide_agent_spawn(event, hit, enforce=None):
    """The PreToolUse deny for a W5 hit once "W5" is in ENFORCE, else None. Never in the real
    ENFORCE today: enforcing is the user's call."""
    enforce = ENFORCE if enforce is None else enforce
    if hit is None or "W5" not in enforce:
        return None
    target, _agent_id, description = hit
    reason = "W5: sub-agent tried to spawn %s (%s) - %s" % (target, excerpt(description), MSG.get("W5", ""))
    return {"hookSpecificOutput": {"hookEventName": "PreToolUse", "permissionDecision": "deny",
                                   "permissionDecisionReason": reason}}


def main_agent():
    """Hook entry for PreToolUse Agent|Task: W5. Log-only. Fails open: any error allows the call."""
    try:
        started = time.time()
        event = json.loads(sys.stdin.read() or "{}")
        hit = evaluate_agent_spawn_event(event)
        if hit is not None:
            try:
                log_agent_spawn_hits(event, hit, int((time.time() - started) * 1000))
            except Exception:
                pass
            verdict = decide_agent_spawn(event, hit)
            if verdict is not None:
                sys.stdout.write(json.dumps(verdict, ensure_ascii=True))
                sys.stdout.flush()
    except Exception:
        pass
    sys.exit(0)


# (tool_name, agent_id, agent_type, must fire)
W5_CASES = [
    ("Agent", "a1b2c3", "server", True),              # a sub-agent dispatching: the incident
    ("Agent", "a1b2c3", None, True),                  # agent_type absent: agent_id alone decides
    ("Task", "a1b2c3", "Explore", True),              # older tool name
    ("Agent", "x", "general-purpose", True),
    ("Agent", None, None, False),                     # the PM dispatching
    ("Agent", "", None, False),                       # empty agent_id is not a sub-agent
    ("Task", None, None, False),
    ("Agent", None, "client", False),                 # main session started with --agent: agent_type only
    ("Task", "", "client", False),
    ("Bash", "a1b2c3", "server", False),              # not the Agent tool
    ("PowerShell", "a1b2c3", None, False),
    ("Write", "a1b2c3", "sql", False),
    ("SendMessage", "a1b2c3", "server", False),       # messaging an existing agent is not spawning one
    ("Skill", "a1b2c3", None, False),
    ("", "a1b2c3", None, False),
    ("agent", "a1b2c3", None, False),                 # the tool name is exact
]
W5_EXTRA_CASES = 4 + 2 + 3  # malformed events, log-only/enforce checks, main_agent payloads


def w5_self_test():
    """(case count, [failure, ...]) for W5."""
    import tempfile
    failures = []
    if "W5" not in MSG:
        failures.append("W5 has no message")
    for tool, agent_id, agent_type, want in W5_CASES:
        ev = {"tool_name": tool, "tool_input": {"subagent_type": "server", "description": "x", "prompt": "p"}}
        if agent_id is not None:
            ev["agent_id"] = agent_id
        if agent_type is not None:
            ev["agent_type"] = agent_type
        got = evaluate_agent_spawn_event(ev) is not None
        if got != want:
            failures.append("W5 must %s: tool=%r agent_id=%r agent_type=%r"
                            % ("fire" if want else "not fire", tool, agent_id, agent_type))
    if not any(c[3] for c in W5_CASES) or not any(not c[3] for c in W5_CASES):
        failures.append("W5 lacks a must-fire or must-not-fire case")
    # a malformed event never raises and never fires without an agent_id
    for bad in ({}, {"tool_name": "Agent"}, {"tool_name": "Agent", "agent_id": "a", "tool_input": None},
                {"tool_name": "Agent", "agent_id": "a", "tool_input": "junk"}):
        try:
            hit = evaluate_agent_spawn_event(bad)
        except Exception as exc:
            failures.append("W5 raised on %r: %r" % (bad, exc))
            continue
        if bad.get("agent_id") and (hit is None or hit[0] != "(default)"):
            failures.append("W5 must fire with a default target on %r" % (bad,))
        if not bad.get("agent_id") and hit is not None:
            failures.append("W5 fired without an agent_id on %r" % (bad,))
    ev = {"tool_name": "Agent", "agent_id": "a1", "session_id": "s1",
          "tool_input": {"subagent_type": "Explore", "description": "sweep\nthe tree"}}
    hit = evaluate_agent_spawn_event(ev)
    if hit is None or hit[0] != "Explore":
        failures.append("W5 did not report the target subagent_type")
    # log-only: the real ENFORCE never denies W5 (only the user enforces), a forced enforce does
    if "W5" in ENFORCE:
        failures.append("W5 is in ENFORCE; enforcing is the user's call")
    if decide_agent_spawn(ev, hit) is not None or decide_agent_spawn(ev, hit, enforce=frozenset()) is not None:
        failures.append("W5 denied while log-only")
    out = (decide_agent_spawn(ev, hit, enforce=frozenset({"W5"})) or {}).get("hookSpecificOutput", {})
    if out.get("permissionDecision") != "deny" or "W5" not in out.get("permissionDecisionReason", "") \
            or "PM" not in out.get("permissionDecisionReason", ""):
        failures.append("W5 did not deny when enforced")
    else:
        try:
            json.dumps(out, ensure_ascii=True).encode("ascii")
        except UnicodeEncodeError:
            failures.append("W5 deny output is not ASCII")
    if decide_agent_spawn(ev, None, enforce=frozenset({"W5"})) is not None:
        failures.append("W5 denied with no hit")
    # main_agent end to end, in process: the log line goes to a temp path, the PM logs nothing,
    # log-only prints nothing, and a broken payload is silent and allows
    global HITS_PATH
    real_hits, real_stdin, real_stdout = HITS_PATH, sys.stdin, sys.stdout
    with tempfile.TemporaryDirectory(prefix="w5_selftest_") as tmp:
        HITS_PATH = os.path.join(tmp, "hooks", "hits.jsonl")
        try:
            for payload, want_lines in ((json.dumps(ev), 1),
                                        (json.dumps({"tool_name": "Agent", "tool_input": {}}), 0),
                                        ("not json", 0)):
                sys.stdin = io.StringIO(payload)
                sys.stdout = captured = io.StringIO()
                try:
                    main_agent()
                except SystemExit as exc:
                    if exc.code not in (0, None):
                        failures.append("W5 main_agent exited %r" % (exc.code,))
                sys.stdout = real_stdout
                if captured.getvalue():
                    failures.append("W5 main_agent printed while log-only: %r" % captured.getvalue()[:60])
                try:
                    with open(HITS_PATH, encoding="ascii") as fh:
                        n = len(fh.read().splitlines())
                    os.remove(HITS_PATH)
                except OSError:
                    n = 0
                if n != want_lines:
                    failures.append("W5 main_agent logged %d line(s), want %d, for %r" % (n, want_lines, payload[:40]))
        finally:
            HITS_PATH, sys.stdin, sys.stdout = real_hits, real_stdin, real_stdout
    return len(W5_CASES) + W5_EXTRA_CASES, failures


# ------------------------------------------------------------------ W5 end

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

# W1 cases: (tool, agent_id, cwd is a worktree, command, must fire)
DEV_SERVER_CASES = [
    ("Bash", "a1", False, "powershell -File src/tools/scripts/dev_servers.ps1", True),
    ("PowerShell", "a1", False, "Stop-Process -Name worldserver -Force", True),
    ("Bash", "a1", False, "taskkill /F /IM loginserver.exe", True),
    ("PowerShell", "a1", False, "Start-Process bin\\server\\worldserver.exe", True),
    ("Bash", "a1", False, "& 'bin/server/loginserver.exe'", True),
    ("Bash", None, False, "powershell -File src/tools/scripts/dev_servers.ps1", False),  # the PM may
    ("PowerShell", "a1", True, "Stop-Process -Name worldserver -Force", False),  # its own worktree
    ("Bash", "a1", False, "pwsh src/tools/scripts/world_boot_verify.ps1", False),
    ("Bash", "a1", False, "pwsh src/tools/scripts/world_self_test_verify.ps1", False),
    ("Bash", "a1", False, "pwsh src/tools/scripts/handoff_verify.ps1", False),
    ("Bash", "a1", False, "cat bin/server/supervisor.log", False),
    ("Bash", "a1", False, "cat bin/server/supervisor.pid", False),
    ("PowerShell", "a1", False, "Get-Process worldserver", False),
    ("Bash", "a1", False, 'grep -rn "worldserver" src/tools/scripts/dev_servers.ps1', False),
    ("Write", "a1", False, "Stop-Process -Name worldserver", False),  # not a shell tool at all
    ("Bash", "a1", False, "", False),  # no command
    # audit fix, 2026-09-28: reading/hashing/copying the exe is not launching it
    ("Bash", "a1", False, "Get-Item bin/server/worldserver.exe", False),
    ("Bash", "a1", False, "ls bin/server/worldserver.exe", False),
    ("Bash", "a1", False, "md5sum bin/server/worldserver.exe", False),
    ("PowerShell", "a1", False, "Get-FileHash bin/server/worldserver.exe", False),
    ("Bash", "a1", False, "cp bin/server/worldserver.exe D:\\backup\\", False),
    ("Bash", "a1", False, "sed -n '1p' bin/server/worldserver.exe", False),
    ("PowerShell", "a1", False, "Start-Process -FilePath bin\\server\\worldserver.exe", True),
]

FQP = "/c/Users/ShadowEvil/source/Helbreath-SDL/Helbreath"
FQW = "C:\\Users\\ShadowEvil\\source\\Helbreath-SDL\\Helbreath"

# W2 cases: (command, must fire)
DELETE_CASES = [
    ("rm -rf build", True),                                             # relative
    ("rm -rf $HOME/tmp", True),                                         # bare $VAR
    ("rm -rf ${TMPDIR}/x", True),                                       # ${...}
    ("Remove-Item $env:TEMP\\foo", True),                               # $env:
    ("del %TEMP%\\foo.txt", True),                                      # %VAR%
    ("rm -rf ~/cache", True),                                           # ~
    ("rm -rf $(pwd)/build", True),                                      # $(...)
    ("rm -rf `pwd`/build", True),                                       # backtick
    ("Remove-Item 'C:\\Users\\Shadow*\\data\\x.db'", True),             # wildcard in a directory segment
    ("rm -f " + FQP + "/probe*/x", True),                               # wildcard in a directory segment
    ("Get-ChildItem C:\\temp | Remove-Item", True),                     # pipe-fed, no explicit path
    ("find /tmp -name '*.bak' -delete", True),                          # find -delete
    ("find /tmp -name '*.bak' -exec rm {} \\;", True),                  # find -exec rm
    ("rm -rf " + FQP + "/build ./stray", True),                         # multi-target, one relative
    ("Remove-Item .\\build -Recurse -Force", True),                     # relative (PowerShell)
    ("rmdir build/tmp", True),                                          # relative (bash rmdir)
    ("del build\\output.log", True),                                    # relative (PowerShell alias)
    ("rm -rf " + FQP + "/probe/*.db", True),                            # wildcard + recursive
    ("Remove-Item -Recurse '" + FQW + "\\probe\\*.log'", True),         # wildcard + -Recurse
    ("del /s " + FQW + "\\probe\\*.log", True),                         # wildcard + /s
    ("rd /s " + FQW + "\\probe\\*", True),                              # wildcard on rd (recursive too)
    ("rd " + FQW + "\\build\\*", True),                                 # wildcard on rd, not even recursive
    ("git rm -f " + FQP + "/foo.txt", False),                           # git rm is exempt
    ("git rm --cached foo.txt", False),                                 # git rm is exempt
    ('echo "rm -rf /tmp"', False),                                      # rm only inside a quoted string
    ('grep -n "rm -rf" src/foo.cpp', False),                            # rm only inside a quoted string
    ("sed -n '/rm -rf/p' file.txt", False),                             # rm only inside a quoted string
    ("Remove-ItemProperty -Path HKCU:\\Software\\Foo -Name Bar", False),  # a different cmdlet
    ("Remove-Variable -Name tempVar", False),                           # a different cmdlet
    ("custom-rmdir-wrapper.sh /tmp/x", False),                          # rmdir is part of a longer word
    ("rm -rf " + FQP + "/build/tmp", False),                            # fully qualified (posix)
    ("Remove-Item -Recurse -Force " + FQW + "\\build\\tmp", False),     # fully qualified, recursive but no wildcard
    ("powershell -File src/tools/scripts/backup.ps1 purge -Set all", False),  # no delete verb typed
    ("pwsh src/tools/scripts/world_boot_verify.ps1", False),            # no delete verb typed
    ("Remove-Item '\\\\server\\share\\build' -Recurse", False),         # fully qualified UNC path
    ("rm -f " + FQP + "/working/.claude-working/probe/*.db", False),    # wildcard confined to the file name
    ("Remove-Item '" + FQW + "\\working\\.claude-working\\probe\\*.log'", False),  # wildcard, file name only
    ("", False),                                                        # no command
    # newline-separated commands: a following line must not be swept in as a fake target
    ('rm -rf "' + FQP + '/working/.claude-working/server/selftest"\nls "' + FQP + '/working"', False),
    ("rm -rf build\nls .", True),                                       # still catches the relative rm
    ('cd "' + FQW + '" && rmdir /s /q "working\\.claude-working\\client" 2>nul; '
     'rm -rf "working/.claude-working/client" 2>/dev/null', True),      # relative targets on both halves
    # redirections are not delete targets
    ("rm -rf " + FQP + "/build/tmp 2>/dev/null", False),
    ("rmdir /s /q " + FQW + "\\build\\tmp 2>nul", False),
    # a heredoc body is data, never scanned as commands
    ("cat <<'EOF'\nrm -rf /tmp\nEOF", False),
    ("python - <<'EOF'\nimport os\nos.remove('x')\nEOF\nrm -rf build", True),  # but the trailing rm still fires
    # audit fix, 2026-09-28: a LEADING ~ is a home reference; SHADOW~1 (an 8.3 short name) is not
    ('rm -f "/c/Users/SHADOW~1/AppData/Local/Temp/x.txt"', False),
    ("rm -rf ~", True),
    ("rm -rf ~root/data", True),
    # audit fix, 2026-09-28: a delete nested in a PowerShell block or scriptblock must still be seen
    ("if ($true) { Remove-Item build\\x -Recurse -Force }", True),
    ("foreach ($f in $files) { Remove-Item $f }", True),
    ("Move-Item a b; if ((Get-ChildItem .backups -Force | Measure-Object).Count -eq 0) "
     "{ Remove-Item .backups }", True),
    ("if ($true) { Write-Host 'no delete here' }", False),  # a block with no delete stays quiet
    # bug found in review, 2026-09-28: comma-splitting must NOT run for Bash - a Bash filename may
    # legitimately contain a literal comma, and splitting on it turned one absolute target into two,
    # flagging the (fake) second half as relative. Tested with powershell=False (the default) below.
    ("rm " + FQP + "/x,y", False),                          # one literal target, comma in the name
    ("rm a,b", True),                                       # one RELATIVE literal target "a,b"
]

# PowerShell comma-separated array of delete targets - each element checked on its own, not glued
# to its neighbour's leading/trailing comma (live false positive, 2026-09-28). Tested with
# powershell=True: comma-splitting is a PowerShell-only behaviour (see DELETE_CASES above).
PS_COMMA_CASES = [
    ("Remove-Item -LiteralPath '" + FQW + "\\a\\x.png','" + FQW + "\\a\\y.png'", False),  # 'a','b'
    ("Remove-Item -LiteralPath '" + FQW + "\\a\\x.png',y.png", True),                     # 'a',b (b relative)
    ('Remove-Item -LiteralPath "' + FQW + '\\a\\x.png", "' + FQW + '\\a\\y.png"', False),  # "a", "b"
    ('Remove-Item -LiteralPath "' + FQW + '\\a\\x.png", "y.png"', True),                  # "a", "b" (b relative)
    ("Remove-Item -LiteralPath " + FQW + "\\a\\x.png," + FQW + "\\a\\y.png", False),       # a,b unquoted
    ("Remove-Item -LiteralPath " + FQW + "\\a\\x.png,y.png", True),                        # a,b unquoted (b relative)
    ("Remove-Item -LiteralPath @('" + FQW + "\\a\\x.png','" + FQW + "\\a\\y.png')", False),  # @('a','b')
    ("Remove-Item -LiteralPath @('" + FQW + "\\a\\x.png','y.png')", True),                 # @('a','b') (b relative)
    # colon form (`-LiteralPath:'a','b'`, no space before the first value) - second security fix,
    # 2026-09-28 re-review: the colon-attached flag+value used to be swallowed whole as one opaque
    # "-flag" token, discarding that element from `targets` entirely regardless of array position.
    # One relative element per case, at each array position, plus an all-absolute control and a
    # `-Force:$true` sanity check (a colon-attached boolean switch value is never a target).
    ("Remove-Item -LiteralPath:'y.png','" + FQW + "\\a','" + FQW + "\\b'", True),   # relative FIRST
    ("Remove-Item -LiteralPath:'" + FQW + "\\a','y.png','" + FQW + "\\b'", True),   # relative MIDDLE
    ("Remove-Item -LiteralPath:'" + FQW + "\\a','" + FQW + "\\b','y.png'", True),   # relative LAST
    ("Remove-Item -LiteralPath:'" + FQW + "\\a','" + FQW + "\\b','" + FQW + "\\c'", False),  # all absolute
    ("Remove-Item -Force:$true -LiteralPath '" + FQW + "\\a'", False),  # -Force:$true not a target
]

W3_ROOT = FQW  # C:\Users\ShadowEvil\source\Helbreath-SDL\Helbreath

# W3 tool cases: (tool, tool_input, must fire)
W3_TOOL_CASES = [
    ("Write", {"file_path": W3_ROOT + "\\working\\.claude-working\\pm\\x.md"}, False),
    ("Edit", {"file_path": W3_ROOT + "\\CLAUDE.md"}, False),
    ("Write", {"file_path": "C:\\snap-f1\\x.md"}, True),
    ("Write", {"file_path": "C:\\Users\\SHADOW~1\\AppData\\Local\\Temp\\x.md"}, True),
    ("NotebookEdit", {"notebook_path": "C:\\Users\\ShadowEvil\\.claude\\projects\\foo\\memory\\x.ipynb"}, False),
    ("NotebookEdit", {"notebook_path": "C:\\Users\\ShadowEvil\\.claude\\hooks\\x.ipynb"}, False),  # whole .claude/
    ("MultiEdit", {"file_path": W3_ROOT + "\\src\\shared\\x.h"}, False),
    ("Write", {"file_path": "src\\client\\x.cpp"}, False),  # relative, resolves under cwd==root
]

# W3 shell cases: (command, must fire)
W3_SHELL_CASES = [
    ("mkdir " + W3_ROOT + "\\working\\newdir", False),          # under working/, absolute
    ("mkdir working\\newdir", False),                            # under working/, relative to cwd==root
    ("mkdir /c/SHADOW~1", True),
    ("echo x > C:\\x.txt", True),
    ("echo x > /dev/null", False),
    ("echo x 2>$null", False),
    ("echo x 2>&1", False),
    ("(echo x) 2>/dev/null)", False),  # audit finding, 2026-09-28: a subshell's trailing ) is not part of the target
    ('echo "> C:\\x" > ' + W3_ROOT + '\\working\\.claude-working\\pm\\safe.txt', False),
    ("cp " + W3_ROOT + "\\working\\a C:\\tmp\\b", True),
    ("cp C:\\tmp\\a " + W3_ROOT + "\\working\\.claude-working\\pm\\b", False),  # INTO the root
    ("New-Item -ItemType Directory C:\\foo", True),
    ("Copy-Item x -Destination D:\\y", True),
    ("Out-File -FilePath ..\\..\\x.txt", True),                  # climbs above the root
    ("git worktree add .claude/worktrees/x", False),
    ("git worktree add ../outside", True),
    ("rm -rf /c/snap-f1", True),                                 # a fully-qualified (W2-clean) delete, outside root
    ("rm -rf " + W3_ROOT.replace("C:\\", "/c/").replace("\\", "/") + "/working/.claude-working/pm/x", False),
    ("cat C:\\x", False),
    ("Get-Content C:\\x", False),
    ("powershell -File src/tools/scripts/backup.ps1 purge -Set all", False),
    ("& \"C:\\Program Files\\Microsoft Visual Studio\\18\\Community\\MSBuild\\Current\\Bin\\MSBuild.exe\" "
     "helbreath.slnx /p:Configuration=Debug", False),
    ("Write-Host \"writing to $env:TEMP\\x.txt now\" > " + W3_ROOT + "\\working\\.claude-working\\pm\\log.txt",
     False),  # the redirect target is fine; the $env: text is just an echoed string, not a redirect
]

# PowerShell comma-array destinations, tested with tool_name=PowerShell. A MODULE-LEVEL counted
# list, not an inline tuple in self_test() - review finding, 2026-09-28: an inline case is invisible
# to this function's own printed self-test count. Covers both security fixes: the SPACE form
# regression pair, and the COLON form (`-Path:'a','b'`, no space before the first value) with the
# out-of-root element in first/middle/last array position, plus the must-NOT-fire controls (every
# element in-root; a `-Force:$true` boolean switch must never be mistaken for a target).
W3_PS_COMMA_CASES = [
    # space form (first fix, 2026-09-28 review)
    ("Remove-Item -LiteralPath '" + W3_ROOT + "\\working\\a.png','C:\\Windows\\System32\\evil.dll'", True),
    ("New-Item -Path '" + W3_ROOT + "\\working\\a','C:\\x\\b'", True),
    # colon form (second fix, 2026-09-28 re-review) - Remove-Item (shared delete_verb_targets)
    ("Remove-Item -LiteralPath:'C:\\x\\evil.txt','" + W3_ROOT + "\\a','" + W3_ROOT + "\\b'", True),  # evil FIRST
    ("Remove-Item -LiteralPath:'" + W3_ROOT + "\\a','C:\\x\\evil.txt','" + W3_ROOT + "\\b'", True),  # evil MIDDLE
    ("Remove-Item -LiteralPath:'" + W3_ROOT + "\\a','" + W3_ROOT + "\\b','C:\\x\\evil.txt'", True),  # evil LAST
    ("Remove-Item -LiteralPath:'" + W3_ROOT + "\\a','" + W3_ROOT + "\\b','" + W3_ROOT + "\\c'", False),  # all in-root
    ("Remove-Item -Force:$true -LiteralPath 'C:\\x\\evil.txt'", True),  # -Force:$true must not eat the real target
    # colon form - New-Item (ps_write_targets)
    ("New-Item -Path:'C:\\x\\evil.txt','" + W3_ROOT + "\\a','" + W3_ROOT + "\\b'", True),  # evil FIRST
    ("New-Item -Path:'" + W3_ROOT + "\\a','C:\\x\\evil.txt','" + W3_ROOT + "\\b'", True),  # evil MIDDLE
    ("New-Item -Path:'" + W3_ROOT + "\\a','" + W3_ROOT + "\\b','C:\\x\\evil.txt'", True),  # evil LAST
    ("New-Item -Path:'" + W3_ROOT + "\\a','" + W3_ROOT + "\\b','" + W3_ROOT + "\\c'", False),  # all in-root
    ("New-Item -Path 'C:\\x\\evil.txt' -Force:$true", True),  # trailing -Force:$true, still caught
    # @()-wrapped colon form (third fix, 2026-09-28 hotfix2 review): "@(" is stripped to spaces by
    # expand_ps_commas BEFORE tokenizing, so `-Path:@(...)` reaches this function as a bare `-Path:`
    # token with nothing after the colon.
    ("New-Item -Path:@('C:\\x\\evil.txt','" + W3_ROOT + "\\a')", True),                # evil FIRST, @(...)
    ("New-Item -Path:@('" + W3_ROOT + "\\a','C:\\x\\evil.txt')", True),                # evil LAST, @(...)
    ("New-Item -Path:@('" + W3_ROOT + "\\a','" + W3_ROOT + "\\b')", False),            # all in-root, @(...)
    ("Copy-Item x -Destination:@('C:\\x\\evil.txt','" + W3_ROOT + "\\a')", True),       # -Destination:@(...)
    ("Set-Content -FilePath:@('C:\\x\\evil.txt','" + W3_ROOT + "\\a')", True),          # -FilePath:@(...)
    ("New-Item -Path: 'C:\\x\\evil.txt','" + W3_ROOT + "\\a'", True),                  # colon, THEN a space
]

# Fourth fix's cases (hotfix2's final review, pre-existing bug, identical in the live hook): a
# POSITIONAL comma-array (no flag at all) checked only positionals[idx], the FIRST element, never
# the rest of the array. Generated for every pos_greedy=True PS_WRITE_CMDLETS entry - evil element
# first/middle/last in a 3-element array, plus an all-in-root control - appended onto
# W3_PS_COMMA_CASES.
_EVIL = "C:\\x\\evil.txt"
for _cmdlet in sorted(PS_WRITE_CMDLETS):
    if not PS_WRITE_CMDLETS[_cmdlet].get("pos_greedy", True):
        continue  # Set-Content/Add-Content/Out-File: see the pos_greedy=False cases below instead
    _prefix = "x " if PS_WRITE_CMDLETS[_cmdlet]["pos_index"] == 1 else ""
    for _evil_pos in (0, 1, 2):
        _elems = [W3_ROOT + "\\a", W3_ROOT + "\\b", W3_ROOT + "\\c"]
        _elems[_evil_pos] = _EVIL
        _arr = ",".join("'" + _e + "'" for _e in _elems)
        W3_PS_COMMA_CASES.append((_cmdlet + " " + _prefix + _arr, True))
    _elems_ok = [W3_ROOT + "\\a", W3_ROOT + "\\b", W3_ROOT + "\\c"]
    _arr_ok = ",".join("'" + _e + "'" for _e in _elems_ok)
    W3_PS_COMMA_CASES.append((_cmdlet + " " + _prefix + _arr_ok, False))  # all in-root, must not fire

# Fifth fix's cases (2026-09-28 re-review, false positive in the fourth fix): Set-Content,
# Add-Content and Out-File place something other than a destination right after their positional
# path - -Value content, or an encoding name - so a token there must NEVER be read as an extra
# write target even when it looks like an out-of-root path. Exact reported repro plus the
# coordinator's required permanent must-not-fire shapes.
W3_PS_COMMA_CASES.append(
    ("Set-Content notes.txt 'C:\\Users\\ShadowEvil\\other-repo\\notes.txt'", False)
)
W3_PS_COMMA_CASES.append(
    ("Set-Content " + W3_ROOT + "\\a.txt 'C:\\x\\outside-looking.txt'", False)
)
W3_PS_COMMA_CASES.append(
    ("Add-Content " + W3_ROOT + "\\a.txt 'C:\\x\\outside-looking.txt'", False)
)
W3_PS_COMMA_CASES.append(
    ("Out-File " + W3_ROOT + "\\a.txt utf8", False)
)
# sanity: the destination slot itself is still read for these three, single value (not an array)
W3_PS_COMMA_CASES.append(("Set-Content 'C:\\x\\evil.txt'", True))
W3_PS_COMMA_CASES.append(("Set-Content '" + W3_ROOT + "\\a.txt'", False))

# 2026-09-28 PowerShell write-surface audit: NAMED-flag and POSITIONAL must-fire cases, plus an
# in-root must-not-fire control, for every cmdlet/alias added this pass (the reviewer's own repro
# shape, e.g. `Tee-Object -FilePath 'C:\outside\evil.txt'`, ENFORCED live).
W3_PS_AUDIT_CASES = []
for _cmdlet in ("tee-object", "export-csv", "export-clixml", "compress-archive",
                 "start-transcript", "ni", "mkdir", "md", "sc", "ac", "cpi", "copy", "mi", "move",
                 "ren", "rni", "tee"):
    _spec = PS_WRITE_CMDLETS[_cmdlet]
    _flag = _spec["dest_flags"][0]
    _prefix = "x " if _spec["pos_index"] == 1 else ""
    W3_PS_AUDIT_CASES.append((_cmdlet + " " + _prefix + _flag + " 'C:\\x\\evil.txt'", True))
    W3_PS_AUDIT_CASES.append((_cmdlet + " " + _prefix + "'C:\\x\\evil.txt'", True))
    W3_PS_AUDIT_CASES.append((_cmdlet + " " + _prefix + "'" + W3_ROOT + "\\a.txt'", False))
del _cmdlet, _spec, _flag, _prefix
W3_PS_AUDIT_CASES.append(("Tee-Object -FilePath 'C:\\outside\\evil.txt'", True))
W3_PS_AUDIT_CASES.append(
    ("Tee-Object -FilePath '" + W3_ROOT + "\\.claude\\hooks\\review_stamps_witness.jsonl'", False)
)
# cmd.exe-style copy/move/ren (positional only, NOT PowerShell)
W3_CMD_EXE_CASES = [
    ("copy a.txt C:\\x\\evil.txt", True), ("copy a.txt " + W3_ROOT + "\\a.txt", False),
    ("move a.txt C:\\x\\evil.txt", True), ("move a.txt " + W3_ROOT + "\\a.txt", False),
    ("ren a.txt C:\\x\\evil.txt", True), ("ren a.txt " + W3_ROOT + "\\a.txt", False),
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
    # C21: a kept one-line if is not the edit's; an added one is
    ev["tool_input"].update(old_string="if (a) return;\nint b = 0;", new_string="if (a) return;\nint b = 1;")
    _src, hits = evaluate_event(ev, offline=True)
    if any(r == "C21" for r, _ in hits):
        failures.append("C21: snippet edit flagged a kept line")
    ev["tool_input"]["new_string"] = "if (a) return;\nif (b) return;"
    _src, hits = evaluate_event(ev, offline=True)
    if not any(r == "C21" and [ln for ln, _ in f] == [1] for r, f in hits):
        failures.append("C21: snippet edit missed an added line, or flagged the kept one")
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
    if decide(src, hits, enforce=frozenset({"C2"})) is not None or \
            decide(src, hits, enforce=frozenset()) is not None:
        failures.append("a log-only id denied")
    # only the ids the USER chose to enforce (W2 and W3, 2026-09-28); an agent never widens this
    if not ENFORCE <= frozenset({"W2", "W3"}):
        failures.append("ENFORCE holds an id the user did not choose to enforce")
    # W1: a sub-agent (agent_id set) outside its own worktree, controlling the dev servers
    if "W1" not in MSG:
        failures.append("W1 has no message")
    for tool, agent_id, in_worktree, cmd, want in DEV_SERVER_CASES:
        ev2 = {"tool_name": tool, "agent_id": agent_id, "cwd": "C:/repo", "tool_input": {"command": cmd}}
        got = evaluate_dev_server_event(ev2, worktree_check=lambda c, w=in_worktree: w) is not None
        if got != want:
            failures.append("W1 must %s: tool=%s agent=%r wt=%s cmd=%r"
                             % ("fire" if want else "not fire", tool, agent_id, in_worktree, cmd[:70]))
    if not any(c[4] for c in DEV_SERVER_CASES) or not any(not c[4] for c in DEV_SERVER_CASES):
        failures.append("W1 lacks a must-fire or must-not-fire case")
    # W2: delete by fully qualified path only
    if "W2" not in MSG:
        failures.append("W2 has no message")
    for cmd, want in DELETE_CASES:
        got = bool(find_delete_hits(cmd))  # powershell=False (default) - Bash-or-unknown cases
        if got != want:
            failures.append("W2 must %s: %r" % ("fire" if want else "not fire", cmd[:90]))
    if not any(c[1] for c in DELETE_CASES) or not any(not c[1] for c in DELETE_CASES):
        failures.append("W2 lacks a must-fire or must-not-fire case")
    for cmd, want in PS_COMMA_CASES:
        got = bool(find_delete_hits(cmd, powershell=True))
        if got != want:
            failures.append("W2 (powershell=True) must %s: %r" % ("fire" if want else "not fire", cmd[:90]))
    if not any(c[1] for c in PS_COMMA_CASES) or not any(not c[1] for c in PS_COMMA_CASES):
        failures.append("W2 PS_COMMA_CASES lacks a must-fire or must-not-fire case")
    # evaluate_shell_event itself gates powershell off event["tool_name"], not a caller-supplied flag
    ev_bash_comma = {"tool_name": "Bash", "tool_input": {"command": "rm " + FQP + "/x,y"}}
    if any(r == "W2" for r, _ in evaluate_shell_event(ev_bash_comma)):
        failures.append("W2: evaluate_shell_event comma-split a literal Bash filename (tool_name=Bash)")
    ev_ps_comma = {"tool_name": "PowerShell",
                   "tool_input": {"command": "Remove-Item -LiteralPath '" + FQW + "\\a\\x.png',y.png"}}
    if not any(r == "W2" for r, _ in evaluate_shell_event(ev_ps_comma)):
        failures.append("W2: evaluate_shell_event did not comma-split a PowerShell array (tool_name=PowerShell)")
    # W2's structure: decide_shell denies once its id is PASSED in enforce (an explicit override
    # here), and does not when it is not - the mechanism is generic, independent of the real
    # ENFORCE set's current contents.
    ev3 = {"tool_name": "Bash", "session_id": "s1", "tool_input": {"command": "rm -rf build"}}
    hits3 = evaluate_shell_event(ev3)
    verdict3 = decide_shell(ev3, hits3, enforce=frozenset({"W2"}))
    out3 = (verdict3 or {}).get("hookSpecificOutput", {})
    if out3.get("permissionDecision") != "deny" or "W2" not in out3.get("permissionDecisionReason", ""):
        failures.append("W2 did not deny when enforced")
    else:
        try:
            json.dumps(verdict3, ensure_ascii=True).encode("ascii")
        except UnicodeEncodeError:
            failures.append("W2 deny output is not ASCII")
    if decide_shell(ev3, hits3, enforce=frozenset()) is not None:
        failures.append("W2 denied while log-only (not in ENFORCE)")
    # W2 END TO END: the REAL ENFORCE (no override passed) is {"W2", "W3"} today, so a genuine W2
    # violation must actually deny right now, live - not just when the test forces it in
    verdict3_live = decide_shell(ev3, hits3)
    out3_live = (verdict3_live or {}).get("hookSpecificOutput", {})
    if out3_live.get("permissionDecision") != "deny" or "W2" not in out3_live.get("permissionDecisionReason", ""):
        failures.append("W2 did not deny end-to-end under the REAL ENFORCE (expected {W2, W3})")
    # W3: writes/deletes stay inside the project root (cwd stands in for CLAUDE_PROJECT_DIR here)
    if "W3" not in MSG or "W3-unresolved" not in MSG:
        failures.append("W3 missing a message")
    for tool, ti, want in W3_TOOL_CASES:
        ev4 = {"tool_name": tool, "cwd": W3_ROOT, "tool_input": ti}
        got = bool(evaluate_write_path_event(ev4))
        if got != want:
            failures.append("W3 (tool) must %s: %s %r" % ("fire" if want else "not fire", tool, ti))
    if not any(c[2] for c in W3_TOOL_CASES) or not any(not c[2] for c in W3_TOOL_CASES):
        failures.append("W3 (tool) lacks a must-fire or must-not-fire case")
    for cmd, want in W3_SHELL_CASES:
        ev5 = {"tool_name": "Bash", "cwd": W3_ROOT, "tool_input": {"command": cmd}}
        got = any(r == "W3" for r, _ in evaluate_write_paths_shell(ev5))
        if got != want:
            failures.append("W3 (shell) must %s: %r" % ("fire" if want else "not fire", cmd[:90]))
    if not any(c[1] for c in W3_SHELL_CASES) or not any(not c[1] for c in W3_SHELL_CASES):
        failures.append("W3 (shell) lacks a must-fire or must-not-fire case")
    # security fix, 2026-09-28 review (+ colon-form re-review, same date): a PowerShell comma-array's
    # OTHER elements must not bypass W3's root check, in either the space form or the colon form.
    # Cases live in the counted W3_PS_COMMA_CASES list above. tool_name=PowerShell is what actually
    # gates the split.
    for cmd, want in W3_PS_COMMA_CASES:
        ev_bypass = {"tool_name": "PowerShell", "cwd": W3_ROOT, "tool_input": {"command": cmd}}
        hits_bypass = evaluate_write_paths_shell(ev_bypass)
        got = any(r == "W3" for r, _ in hits_bypass)
        if got != want:
            failures.append("W3 (PS array bypass) must %s: %r" % ("fire" if want else "not fire", cmd[:90]))
        # END TO END: the REAL ENFORCE (no override passed) is {"W2", "W3"} live, so this
        # genuine bypass case must actually deny right now, not just register a hit
        if want:
            verdict_bypass_live = decide_shell(ev_bypass, hits_bypass)
            out_bypass_live = (verdict_bypass_live or {}).get("hookSpecificOutput", {})
            if out_bypass_live.get("permissionDecision") != "deny" \
                    or "W3" not in out_bypass_live.get("permissionDecisionReason", ""):
                failures.append(
                    "W3 (PS array bypass) did not deny end-to-end under the REAL ENFORCE: %r" % cmd[:90])
    if not any(c[1] for c in W3_PS_COMMA_CASES) or not any(not c[1] for c in W3_PS_COMMA_CASES):
        failures.append("W3_PS_COMMA_CASES lacks a must-fire or must-not-fire case")

    # 2026-09-28 PowerShell write-surface audit: Tee-Object (the priority fix, ENFORCED live) and
    # every other cmdlet/alias added this pass - named-flag and positional forms.
    for cmd, want in W3_PS_AUDIT_CASES:
        ev_audit = {"tool_name": "PowerShell", "cwd": W3_ROOT, "tool_input": {"command": cmd}}
        got = any(r == "W3" for r, _ in evaluate_write_paths_shell(ev_audit))
        if got != want:
            failures.append("W3 (PS audit) must %s: %r" % ("fire" if want else "not fire", cmd[:90]))
    if not any(c[1] for c in W3_PS_AUDIT_CASES) or not any(not c[1] for c in W3_PS_AUDIT_CASES):
        failures.append("W3_PS_AUDIT_CASES lacks a must-fire or must-not-fire case")

    # same audit's cmd.exe-side cases (tool_name=Bash - proves the dispatch fix routes plain
    # copy/move/ren to WRITE_VERBS_LAST_POS, not PS_WRITE_CMDLETS, when NOT actually PowerShell)
    for cmd, want in W3_CMD_EXE_CASES:
        ev_cmdexe = {"tool_name": "Bash", "cwd": W3_ROOT, "tool_input": {"command": cmd}}
        got = any(r == "W3" for r, _ in evaluate_write_paths_shell(ev_cmdexe))
        if got != want:
            failures.append("W3 (cmd.exe) must %s: %r" % ("fire" if want else "not fire", cmd[:90]))
    if not any(c[1] for c in W3_CMD_EXE_CASES) or not any(not c[1] for c in W3_CMD_EXE_CASES):
        failures.append("W3_CMD_EXE_CASES lacks a must-fire or must-not-fire case")

    # 2026-09-28 junction/symlink review (ported from the global hook's own self-test): an NTFS
    # junction (mklink /J, no admin needed) inside the root that points OUTSIDE it must still be
    # caught as escaping - resolve_real_prefix, applied to both w3_root and w3_resolve, is what
    # closes this. Counted as +1 case below (not list-driven - one fixture, one assertion).
    import tempfile as _tempfile
    with _tempfile.TemporaryDirectory(prefix="w3_junction_root_") as _jroot, \
            _tempfile.TemporaryDirectory(prefix="w3_junction_outside_") as _joutside:
        _junction_dir = os.path.join(_jroot, "looks_in_root")
        _mk = subprocess.run(["cmd", "/c", "mklink", "/J", _junction_dir, _joutside],
                              capture_output=True, text=True)
        if _mk.returncode == 0:
            _ev_j = {"tool_name": "Write", "cwd": _jroot,
                     "tool_input": {"file_path": os.path.join(_junction_dir, "escaped.txt")}}
            if not evaluate_write_path_event(_ev_j):
                failures.append(
                    "W3: a write through an in-root junction that escapes outside must fire (junction not resolved?)")

    # garbage-realpath-shape fix (2026-09-28 hotfix, ported from the global hook's own self-test): a
    # mis-extracted shell "target" (a nested-quote nightmare inside a `python -c` heredoc, misread as
    # a redirect by find_redirects - real transcript, helbreath_war session 01eefde5...) does not
    # make os.path.realpath raise; it can hand back a nonsense string sharing no prefix with any real
    # root, turning a harmless extraction into a false W3 hit. resolve_real_prefix must trust
    # realpath's own output only when it is still drive-letter or UNC shaped, else fall back to the
    # pre-realpath value. Counted as +2 below (not list-driven - two fixtures, two assertions).
    _real_realpath = os.path.realpath
    resolve_real_prefix.cache_clear()
    try:
        os.path.realpath = lambda p: "enUS\": \"{} -> {}\"}'"  # the exact garbage shape observed
        _fallback_target = os.path.join(W3_ROOT, "still_in_root.txt")
        _got = resolve_real_prefix(_fallback_target)
        if _got != _fallback_target:
            failures.append(
                "W3: resolve_real_prefix must fall back to the pre-realpath value when realpath's "
                "own output is not a plausible absolute Windows path (got %r)" % (_got,))
    finally:
        os.path.realpath = _real_realpath
        resolve_real_prefix.cache_clear()
    # must-not-fire: with realpath behaving normally, a genuinely in-root write must still not fire
    _ev_normal = {"tool_name": "Write", "cwd": W3_ROOT,
                  "tool_input": {"file_path": os.path.join(W3_ROOT, "ordinary.txt")}}
    if evaluate_write_path_event(_ev_normal):
        failures.append("W3: an ordinary in-root write must not fire (realpath-shape guard false positive?)")

    # a $variable target is logged as W3-unresolved, never as a W3 violation, never enforceable
    ev6 = {"tool_name": "Bash", "cwd": W3_ROOT, "tool_input": {"command": "echo x > $DEST/out.txt"}}
    hits6 = evaluate_write_paths_shell(ev6)
    if not any(r == "W3-unresolved" for r, _ in hits6) or any(r == "W3" for r, _ in hits6):
        failures.append("W3: a $variable target was not logged as W3-unresolved")
    if decide_shell(ev6, hits6, enforce=frozenset({"W3-unresolved", "W3"})) is not None:
        failures.append("W3-unresolved denied even though it must never be enforceable")
    # W3 (shell)'s structure: same generic pass/no-pass mechanism as W2 above
    ev7 = {"tool_name": "Bash", "cwd": W3_ROOT, "tool_input": {"command": "echo x > C:\\x.txt"}}
    hits7 = evaluate_write_paths_shell(ev7)
    verdict7 = decide_shell(ev7, hits7, enforce=frozenset({"W3"}))
    out7 = (verdict7 or {}).get("hookSpecificOutput", {})
    if out7.get("permissionDecision") != "deny" or "W3" not in out7.get("permissionDecisionReason", ""):
        failures.append("W3 (shell) did not deny when enforced")
    if decide_shell(ev7, hits7, enforce=frozenset()) is not None:
        failures.append("W3 (shell) denied while log-only (not in ENFORCE)")
    # W3 (shell) END TO END: the REAL ENFORCE denies a genuine violation right now, live
    verdict7_live = decide_shell(ev7, hits7)
    out7_live = (verdict7_live or {}).get("hookSpecificOutput", {})
    if out7_live.get("permissionDecision") != "deny" or "W3" not in out7_live.get("permissionDecisionReason", ""):
        failures.append("W3 (shell) did not deny end-to-end under the REAL ENFORCE (expected {W2, W3})")
    # W3 (tool)'s structure, and combine_deny merges it with a std-rules deny on the SAME
    # Write/Edit/MultiEdit/NotebookEdit call rather than one silently overwriting the other
    ev8 = {"tool_name": "Write", "cwd": W3_ROOT, "tool_input": {"file_path": "C:\\snap-f1\\x.md"}}
    w3_hits8 = evaluate_write_path_event(ev8)
    verdict8 = decide_write_path(ev8, w3_hits8, enforce=frozenset({"W3"}))
    out8 = (verdict8 or {}).get("hookSpecificOutput", {})
    if out8.get("permissionDecision") != "deny" or "W3" not in out8.get("permissionDecisionReason", ""):
        failures.append("W3 (tool) did not deny when enforced")
    # W3 (tool) END TO END: the REAL ENFORCE denies a genuine violation right now, live
    verdict8_live = decide_write_path(ev8, w3_hits8)
    out8_live = (verdict8_live or {}).get("hookSpecificOutput", {})
    if out8_live.get("permissionDecision") != "deny" or "W3" not in out8_live.get("permissionDecisionReason", ""):
        failures.append("W3 (tool) did not deny end-to-end under the REAL ENFORCE (expected {W2, W3})")
    src9 = Source("short a = 0;\n", C, None, True, "Write")
    verdict9 = decide(src9, [("C18s", [(0, "short a = 0;")])], enforce=frozenset({"C18s"}))
    combined = combine_deny(verdict9, verdict8)
    combo_reason = (combined or {}).get("hookSpecificOutput", {}).get("permissionDecisionReason", "")
    if "C18s" not in combo_reason or "W3" not in combo_reason:
        failures.append("combine_deny did not merge a std-rules deny with a W3 (tool) deny")
    # W5: agents do not spawn agents (its own section; cases and checks live there)
    w5_count, w5_failures = w5_self_test()
    failures.extend(w5_failures)
    print("self-test: %d cases, %d rules, %d failure(s)"
          % (len(CASES) + len(DEV_SERVER_CASES) + len(DELETE_CASES) + len(PS_COMMA_CASES) +
             len(W3_TOOL_CASES) + len(W3_SHELL_CASES) + len(W3_PS_COMMA_CASES) +
             len(W3_PS_AUDIT_CASES) + len(W3_CMD_EXE_CASES) + 3 + w5_count,  # +1 junction, +2 realpath-shape
             len(ids) + 3, len(failures)))
    for f in failures:
        print("  FAIL " + f.encode("ascii", "backslashreplace").decode("ascii"))
    return 0 if not failures else 1


if __name__ == "__main__":
    if "--self-test" in sys.argv:
        sys.exit(self_test())
    main()
