"""Shell-command segmentation and tokenizing, without a real shell - one copy, shared by W1
(execute), W2 (delete) and W3 (write). delete_verb_targets lives here too: W2 judges HOW a delete's
target is written and W3 judges WHERE it lands, over the same raw target list."""
import re
import shlex

ENV_ASSIGN = re.compile(r"^\s*(?:[A-Za-z_]\w*=\S*\s+)+")
DELETE_VERBS = {"rm", "rmdir", "remove-item", "ri", "del", "erase", "rd"}
# PowerShell flags that take a following value which is not itself a delete target
VALUE_FLAGS = {"-erroraction", "-filter", "-include", "-exclude", "-credential", "-stream"}
CMD_FLAG = re.compile(r"^/[A-Za-z](?::\S*)?$")  # a cmd.exe-style /s /q /f switch, not a posix path
# a PowerShell `-Flag:value` colon-attached form (`-LiteralPath:'C:\x'`) - shlex/expand_ps_commas
# glue the flag NAME and its FIRST array element into one token, so this has to be split back apart
# before the usual "starts with -" flag test ever sees it, or the whole thing (flag AND value) gets
# misread as an opaque flag and the value is silently lost (security fix, 2026-09-28 review).
COLON_FLAG_VALUE = re.compile(r"^(-[a-z]+):(.+)$", re.I)
PS_BOOL_LITERAL = re.compile(r"^\$(true|false)$", re.I)  # `-Force:$true` - a switch, never a target
VAR_OR_SUBST = re.compile(r"\$\{|\$env:|\$\(|`|\$[A-Za-z_]", re.I)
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
