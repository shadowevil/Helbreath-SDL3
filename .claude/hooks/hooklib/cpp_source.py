"""The C++ side of a Write/Edit/MultiEdit: which files the C++ rules police (repo_rel), the lexer
(comments stripped and string contents emptied, per line), Source (the file as it will be after the
write, its scopes, and which lines the write changed), the rule registry every rules/write/cpp module
adds itself to with @rule, and evaluate().

What a rule sees: the file as it will be after the write, and the set of lines the write changed (a
line diff against the file on disk). A rule reports only changed lines, so an edit is judged on
what it adds, never on what the file already held. When the file cannot be read (replay, or an Edit
whose old_string is not found) the new text alone is judged, diffed against old_string, and rules
that need the whole file (needs="whole": C5p, C18w; and the file-scope half of C7c) stay quiet."""
import difflib
import os
import re

from hooklib.output import excerpt

FILE_MAX_BYTES = 2 * 1024 * 1024
HEADER_EXT = (".h", ".hpp", ".hh", ".inl")
SOURCE_EXT = (".cpp", ".cc", ".cxx")
SRC_AREAS = ("client", "server", "shared", "loginserver", "tools")
SKIP_SEGMENTS = ("/external/", "/reference/", "/working/", "/build/", "/.backups/")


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


RULES = []


def rule(rid, needs=None):
    def wrap(fn):
        RULES.append((rid, fn, needs))
        return fn
    return wrap


# shared by more than one rule module: C3 and C12 both skip a named const; C11 and C17 both know
# which words can never be a type name
CONST_VAR = re.compile(r"^\s*(?:static\s+)?const\s+[\w:<>, ]+?\s+\w+\s*(?:\[[^\]]*\]\s*)?=")
NOT_TYPES = {"return", "delete", "throw", "case", "else", "goto", "co_return", "co_yield", "co_await", "sizeof",
             "new", "using", "typedef", "friend", "operator", "do", "and", "or", "not"}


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


def run_case_table(module_name, msg, cases):
    """(case count, [failure, ...]) for one rule module's (rule, path, text, must fire) table: each
    case judged as a whole-file Write, and each rule the module registered has a message and at least
    one must-fire and one must-not-fire case."""
    ids = {rid for rid, _fn, _n in RULES}
    own = [rid for rid, fn, _n in RULES if fn.__module__ == module_name]
    failures = []
    for rid, path, text, want in cases:
        if rid not in ids:
            failures.append("%s: no such rule" % rid)
            continue
        got = any(r == rid for r, _ in evaluate(Source(text, path, None, True, "Write")))
        if got != want:
            failures.append("%s must %s: %r" % (rid, "fire" if want else "not fire", text[:70]))
    for rid in own:
        if rid not in msg:
            failures.append("%s has no message" % rid)
        if not any(c[0] == rid and c[3] for c in cases) or not any(c[0] == rid and not c[3] for c in cases):
            failures.append("%s lacks a must-fire or must-not-fire case" % rid)
    return len(cases), failures
