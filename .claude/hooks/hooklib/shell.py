"""Shell-command segmentation and tokenizing, without a real shell - one copy, shared by W1
(execute), W2 (delete) and W3 (write). delete_verb_targets lives here too: W2 judges HOW a delete's
target is written and W3 judges WHERE it lands, over the same raw target list."""
import re
import shlex
from typing import NamedTuple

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
# a heredoc operator: `<<` or `<<-`, but never one half of a `<<<` here-string (W2 hotfix, 2026-09-29)
HEREDOC_OP = re.compile(r"(?<!<)<<(?!<)(-?)")
COMMENT_START = re.compile(r"(?:^|\s)#")  # an unquoted `#` at a word start begins a comment
HEREDOC_WORD_END = set(";&|<>()")  # an unquoted delimiter word stops at whitespace or one of these
# shell grammar that can prefix a command in its segment without being the command itself: a loop or
# `if` body after `do`/`then`/`else`, an `if`/`while`/`until` condition, `time [-p]`, `!`, a `(`
# subshell - plus env assignments (`A=1 B=2`), in any interleaving. Stripped in one pass before the
# command word is read, or `do rm $f` hides its `rm` (W2 hotfix, 2026-09-29; one pass, not a loop,
# so a long chain stays linear - review, same day).
COMMAND_PREFIX = re.compile(r"^\s*(?:(?:do|then|else|elif|if|while|until|!|time(?:\s+-p)?)\s+|\(+\s*"
                            r"|[A-Za-z_]\w*=\S*\s+)+", re.I)


def heredoc_word(s, k):
    """The heredoc delimiter word starting at s[k], with its quotes and backslashes removed (bash
    quote removal) - `'EOF'`, `"EOF"`, `\\EOF` and `END-X` all name their terminator line exactly."""
    out = []
    quote = None
    n = len(s)
    while k < n:
        ch = s[k]
        if quote:
            if ch == quote:
                quote = None
            else:
                out.append(ch)
        elif ch in ("'", '"'):
            quote = ch
        elif ch == "\\":
            if k + 1 < n:
                out.append(s[k + 1])
                k += 1
        elif ch.isspace() or ch in HEREDOC_WORD_END:
            break
        else:
            out.append(ch)
        k += 1
    return "".join(out)


def mask_arith(masked):
    """masked with every `(( ... ))` span - `$(( a << b ))`, a shift, not a heredoc - replaced by x's.
    Each `((` pairs with the nearest `))` after it, in one forward pass: linear, where a regex tried
    from every `((` was quadratic on a long run with no `))` (review, 2026-09-29: 20k `((` took 12.8 s)."""
    if "((" not in masked:
        return masked
    out = list(masked)
    i = 0
    while True:
        p = masked.find("((", i)
        if p < 0:
            break
        q = masked.find("))", p + 2)
        if q < 0:
            break  # no `))` after p, so none after any later `((` either
        out[p:q + 2] = "x" * (q + 2 - p)
        i = q + 2
    return "".join(out)


def heredoc_openers(seg):
    """[(delimiter, strip_tabs), ...] for every real heredoc operator in `seg`, in order. Only an
    UNQUOTED `<<` counts - one inside a quoted argument, a `#` comment, a `<<<` here-string or an
    arithmetic `(( ))` shift is not a heredoc (W2 hotfix, 2026-09-29: each used to swallow every
    command after it as a fake body)."""
    masked = mask_quotes(seg)
    masked = mask_arith(masked)
    cm = COMMENT_START.search(masked)
    if cm:
        masked = masked[:cm.start()]
    out = []
    for m in HEREDOC_OP.finditer(masked):
        k = m.end()
        while k < len(seg) and seg[k] in (" ", "\t"):
            k += 1
        word = heredoc_word(seg, k)
        if word:
            out.append((word, m.group(1) == "-"))
    return out


def skip_heredoc_bodies(cmd, i, pending):
    """The index just past the last body in `pending`, read from cmd[i] (the line after the one that
    opened them) in order. A body ends at a line that IS its delimiter exactly (bash parity; `<<-`
    strips leading tabs first); an unterminated one runs to the end, as bash reads it."""
    n = len(cmd)
    for delim, strip_tabs in pending:
        while i < n:
            eol = cmd.find("\n", i)
            line = cmd[i:eol if eol >= 0 else n].rstrip("\r")
            i = (eol + 1) if eol >= 0 else n
            if (line.lstrip("\t") if strip_tabs else line) == delim:
                break
    return i


def split_top_level(cmd):
    """cmd split into segments at an unquoted ; && || | & { } or a bare newline (a doubled ;/&/|
    counts as one boundary). `{`/`}` are split too (audit finding, 2026-09-28) so a delete nested in
    a PowerShell `if (...) { ... }`/`foreach (...) { ... }`/scriptblock, or a bash `{ ...; }` group
    or function body, is not hidden - this is a flat cut, not real brace-depth parsing, so it can
    over-split (e.g. a literal `{`/`}` inside an unquoted argument), which only ever means an
    argument gets checked as its own segment, never that a real write/delete goes unseen.

    Heredocs, as bash reads them (W2 hotfix, 2026-09-29): each real operator (heredoc_openers) queues
    its delimiter, the REST of its line is still split and checked as commands (`cat <<'EOF' && rm
    ...`, `cat <<EOF | python -`), and the bodies are swallowed whole starting at the next unquoted
    newline, so text inside one (Python, a file's contents, ...) is never mistaken for a typed delete
    or write, while everything after the terminator is checked like any top-level command."""
    segments = []
    buf = []
    i = 0
    n = len(cmd)
    quote = None
    pending = []
    while i < n:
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
            pending.extend(heredoc_openers(seg))
            buf = []
            i = j
            if c == "\n" and pending:
                i = skip_heredoc_bodies(cmd, i, pending)
                pending = []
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


def strip_command_prefix(segment):
    """segment with every leading compound-command keyword and env assignment (COMMAND_PREFIX)
    removed, so the command word comes first."""
    return COMMAND_PREFIX.sub("", segment, count=1)


# Where shlex's reading of the quotes can part from the shell's, a `'...'` word is not trusted as literal and the
# target is judged as if unquoted (the safe direction: it can only fire more). HB-0172 review, 2026-10-06.
# bash: `\"` inside "..." and `\'` inside $'...' are escapes, shlex ends the string at them; `$'...'` (ANSI-C) and
# `$"..."` (locale) are quoted strings shlex does not see opening, as it opens a quote only at the START of a word
BASH_QUOTE_ESCAPE = re.compile(r"""\\["']|\$["']""")
PS_ESCAPED_DQUOTE = re.compile(r'`"')  # PowerShell: the same, with the backtick escape
# PowerShell reads U+2018-U+201B as single quotes (they END a '...' string) and U+201C-U+201E as double quotes
# (a "..." string, where a `'$d'` expands); shlex knows neither. Written as escapes: source stays ASCII.
PS_SMART_QUOTE = re.compile("[\u2018-\u201e]")
PS_FLAG_COLON_WORD = re.compile(r"^-[A-Za-z]+:$")  # `-LiteralPath:` glued to its quoted value: the one quote PowerShell code makes mid-word on purpose


def quotes_in_step(text, powershell):
    """Whether every quote in text opens at the START of a word, as shlex reads them. Both shells also open a string
    in the MIDDLE of a word (`a"b $d c"` is one word that expands `$d`; Bash's `$'a\\' '/x/$d' /z'` is one word too),
    which shlex reads as a bare character and then takes a later `'...'` inside that string for a single-quoted word of
    its own. One pass, in the order shlex reads; a closing quote ends the word, as shlex ends it. PowerShell's
    `-Flag:'value'` is the single mid-word quote it writes on purpose, so it stays in step."""
    quote = None
    in_word = False
    word_start = 0
    for i, c in enumerate(text):
        if quote:
            if c == quote:
                quote = None
                in_word = False
        elif c.isspace():
            in_word = False
        elif c == "'" or c == '"':
            if in_word and not (powershell and PS_FLAG_COLON_WORD.match(text[word_start:i])):
                return False
            quote = c
            in_word = False
        elif not in_word:
            in_word = True
            word_start = i
    return True


def single_quotes_trusted(segment, powershell):
    """Whether a `'...'` word of this segment is really single-quoted for the shell that runs it, not only for shlex:
    no escape or string form shlex cannot see (BASH_QUOTE_ESCAPE; PowerShell's backtick-escaped quote and smart quotes)
    and every quote opens at the start of a word (quotes_in_step). Any doubt withdraws the exemption: the target is
    judged as if unquoted, which can only fire more."""
    if powershell:
        if PS_ESCAPED_DQUOTE.search(segment) or PS_SMART_QUOTE.search(segment):
            return False
    elif BASH_QUOTE_ESCAPE.search(segment):
        return False
    return quotes_in_step(prepared_text(segment, powershell), powershell)


def is_single_quoted_word(word, trusted):
    """Whether word (quotes still on) is ONE `'...'` string: wrapped in single quotes with no single quote inside
    (an inner one means shlex glued several pieces into one word), and `trusted` - a bool, or a no-argument callable
    (single_quotes_trusted for the segment) that is only called once the word has the right shape, so a segment with
    no single-quoted word is never scanned."""
    if len(word) < 2 or word[0] != "'" or word[-1] != "'" or "'" in word[1:-1]:
        return False
    return trusted() if callable(trusted) else trusted


class Token(NamedTuple):
    """One word of a segment: its text with the outer quotes stripped, and whether it was wrapped in single quotes
    (`'...'` - fully literal in both Bash and PowerShell: no `$`, backtick or substitution inside it expands)."""
    text: str
    single_quoted: bool


def shell_tokens(segment, powershell=False):
    """segment's words with quotes stripped, redirections (2>nul, >>out.log, ...) dropped, or None
    if it does not tokenize (unbalanced quotes - fails open: the segment is skipped rather than
    guessed at). `powershell` gates expand_ps_commas: a Bash filename may legitimately contain a
    literal comma (`rm x,y` is ONE target named "x,y"), so comma-splitting only runs for a segment
    that is actually PowerShell - callers pass this from the event's own tool_name (bug found in
    review, 2026-09-28: `rm C:\\...\\x,y` was misread as two targets and `y` flagged as relative)."""
    toks = shell_tokens_q(segment, powershell)
    return None if toks is None else [t.text for t in toks]


def prepared_text(segment, powershell):
    """The text shlex is given for a segment: its command prefix and a leading call operator removed, a PowerShell
    comma list split into words."""
    s = strip_command_prefix(segment).strip()
    s = re.sub(r"^&\s*", "", s)  # a leading PowerShell call operator
    return expand_ps_commas(s) if powershell else s


def lazy_trust(segment, powershell):
    """A no-argument callable giving single_quotes_trusted(segment, powershell), computed at most once."""
    cache = []

    def trusted():
        if not cache:
            cache.append(single_quotes_trusted(segment, powershell))
        return cache[0]
    return trusted


def shell_tokens_q(segment, powershell=False):
    """shell_tokens, but each word is a Token that also says whether it was single-quoted (HB-0172). Only a
    word that is wholly `'...'` counts: shlex ends a quoted word at its closing quote, so `'a'$b` is the two
    words `'a'` and `$b`, and a quote glued mid-word (`a'$b'`) makes no single-quoted word at all. Nothing
    counts in a segment where shlex and the shell can read the quotes differently (single_quotes_trusted)."""
    s = prepared_text(segment, powershell)
    try:
        toks = shlex.split(s, posix=False)  # posix=False: never eats backslashes in C:\... paths
    except ValueError:
        return None
    out = []
    trusted = lazy_trust(segment, powershell)
    for t in toks:
        if REDIRECT_TOKEN.match(t):
            continue
        single = is_single_quoted_word(t, trusted)
        if len(t) >= 2 and t[0] == t[-1] and t[0] in ("'", '"'):
            t = t[1:-1]
        out.append(Token(t, single))
    return out


class DeleteTarget(NamedTuple):
    """One target of a delete: its text, whether it was single-quoted, and whether it was the single-quoted value
    of a PowerShell -LiteralPath (which also never globs, so a wildcard in it is a plain character)."""
    text: str
    single_quoted: bool
    literal_path: bool


def is_literal_path_flag(flag):
    """Whether a PowerShell flag is -LiteralPath, an unambiguous abbreviation of it (-Lit, ...) or an alias."""
    f = flag.lower()
    return (len(f) >= 3 and "-literalpath".startswith(f)) or f in ("-lp", "-pspath")


def delete_verb_targets(seg, powershell=False):
    """delete_verb_targets_q with the targets as plain strings: W3 judges where a delete lands, not how its path
    was quoted. (verb, [target text, ...], is_recursive), or None for a segment that is not a delete."""
    d = delete_verb_targets_q(seg, powershell)
    if d is None:
        return None
    verb, targets, is_recursive = d
    return verb, [t.text for t in targets], is_recursive


def delete_verb_targets_q(seg, powershell=False):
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
    the space form - every comma-split element that follows it, up to the next flag, is one too.

    HB-0172: each target is a DeleteTarget that also records single-quoting and, for the first value of a
    PowerShell -LiteralPath (space or colon form), literal_path. Only that first value: the comma-split array
    after it cannot be told from a second positional (-Path, which does glob), so it is not marked."""
    toks = shell_tokens_q(seg, powershell)
    if not toks or toks[0].text.lower() not in DELETE_VERBS:
        return None
    flags = []
    targets = []
    literal_next = False  # the next positional word is the value of a PowerShell -LiteralPath
    trusted = lazy_trust(seg, powershell)
    i = 1
    while i < len(toks):
        t = toks[i].text
        tl = t.lower()
        if tl == "--":
            i += 1
            continue
        m = COLON_FLAG_VALUE.match(t) if powershell else None
        if m:
            base_flag = m.group(1)
            value = m.group(2)
            single = is_single_quoted_word(value, trusted)  # ONE '...' string, else `'a'$d''` would pass
            if len(value) >= 2 and value[0] == value[-1] and value[0] in ("'", '"'):
                value = value[1:-1]
            flags.append(base_flag)
            if base_flag.lower() in VALUE_FLAGS or PS_BOOL_LITERAL.match(value):
                i += 1
                continue
            targets.append(DeleteTarget(value, single, single and is_literal_path_flag(base_flag)))
            j = i + 1
            while j < len(toks) and not toks[j].text.startswith("-") and not CMD_FLAG.match(toks[j].text):
                targets.append(DeleteTarget(toks[j].text, toks[j].single_quoted, False))
                j += 1
            i = j
            literal_next = False
            continue
        if t.startswith("-") or CMD_FLAG.match(t):
            flags.append(t)
            literal_next = powershell and is_literal_path_flag(t)
            i += 2 if tl in VALUE_FLAGS else 1
            continue
        targets.append(DeleteTarget(t, toks[i].single_quoted, literal_next and toks[i].single_quoted))
        literal_next = False
        i += 1
    is_recursive = any(BASH_RECURSIVE.match(f) or PS_RECURSIVE.match(f) or LONG_RECURSIVE.match(f)
                        or CMD_RECURSIVE.match(f) for f in flags)
    return toks[0].text, targets, is_recursive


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
