"""Shell-command segmentation and tokenizing, without a real shell - one copy, shared by W1
(execute), W2 (delete) and W3 (write). delete_verb_targets lives here too: W2 judges HOW a delete's
target is written and W3 judges WHERE it lands, over the same raw target list."""
import re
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
COMMENT_AFTER_OPERATOR = "\n;&|()<>"  # a `#` right after one of these starts a word, so a comment (split_top_level)
HEREDOC_WORD_END = set(";&|<>()")  # an unquoted delimiter word stops at whitespace or one of these
# shell grammar that can prefix a command in its segment without being the command itself: a loop or
# `if` body after `do`/`then`/`else`, an `if`/`while`/`until` condition, `time [-p]`, `!`, a `(`
# subshell - plus env assignments (`A=1 B=2`), in any interleaving. Stripped in one pass before the
# command word is read, or `do rm $f` hides its `rm` (W2 hotfix, 2026-09-29; one pass, not a loop,
# so a long chain stays linear - review, same day). An assignment's value may be quoted (`X="a b"`): the old `\S*`
# cut it at the blank and left a lone quote that made the whole segment untokenizable (round 4).
COMMAND_PREFIX = re.compile(r"^\s*(?:(?:do|then|else|elif|if|while|until|!|time(?:\s+-p)?)\s+|\(+\s*"
                            r"""|[A-Za-z_]\w*=(?:'[^']*'|"(?:[^"\\]|\\[\s\S])*"|[^\s'"])*\s+)+""", re.I)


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


def skip_heredoc_bodies(cmd, i, pending, bodies=None):
    """The index just past the last body in `pending` ((delimiter, strip_tabs[, opener segment]), ...), read from
    cmd[i] (the line after the one that opened them) in order. A body ends at a line that IS its delimiter exactly
    (bash parity; `<<-` strips leading tabs first); an unterminated one runs to the end, as bash reads it. With
    `bodies`, each body is appended to it as (opener segment, body text)."""
    n = len(cmd)
    for entry in pending:
        delim, strip_tabs = entry[0], entry[1]
        start = i
        end = n
        while i < n:
            eol = cmd.find("\n", i)
            line = cmd[i:eol if eol >= 0 else n].rstrip("\r")
            line_start = i
            i = (eol + 1) if eol >= 0 else n
            if (line.lstrip("\t") if strip_tabs else line) == delim:
                end = line_start
                break
        if bodies is not None:
            bodies.append((entry[2] if len(entry) > 2 else "", cmd[start:end]))
    return i


def comment_starts(cmd, i):
    """Whether an unquoted `#` at cmd[i] starts a comment for split_top_level: at the start, or after a blank (that an
    odd run of backslashes does not escape) or an operator. Bash reading; in PowerShell a backslash is no escape, so
    there this can only miss a comment, which keeps the old reading."""
    if i == 0:
        return True
    prev = cmd[i - 1]
    if prev in COMMENT_AFTER_OPERATOR:
        return True
    if prev not in " \t":
        return False
    if i >= 2 and cmd[i - 2] == "`":
        return False  # PowerShell's escaped blank: the `#` is inside the word
    k = i - 2
    while k >= 0 and cmd[k] == "\\":
        k -= 1
    return (i - 2 - k) % 2 == 0


def brace_opens_group(cmd, i):
    """Whether the `{` at cmd[i] stands alone as a word (a Bash group or function body): at the start or after a blank or
    an operator, and followed by a blank or the end."""
    before = i == 0 or cmd[i - 1] in GROUP_BRACE_BEFORE
    after = i + 1 >= len(cmd) or cmd[i + 1] in SHLEX_WHITESPACE
    return before and after


def split_top_level(cmd, bodies=None, powershell=None):
    """cmd split into segments at an unquoted ; && || | & { } or a bare newline (a doubled ;/&/|
    counts as one boundary). `{`/`}` are split too (audit finding, 2026-09-28) so a delete nested in
    a PowerShell `if (...) { ... }`/`foreach (...) { ... }`/scriptblock, or a bash `{ ...; }` group
    or function body, is not hidden - this is a flat cut, not real brace-depth parsing, so it can
    over-split (e.g. a literal `{`/`}` inside an unquoted argument), which only ever means an
    argument gets checked as its own segment. The one exception is an expansion: the `{` of `${` (a Bash parameter
    expansion, a PowerShell braced variable) and its matching `}` are kept in the word (round-4 finding, 2026-10-06:
    the cut turned `rm -rf /c/x/${D}` into `rm -rf /c/x/$`, a literal-looking target, and W2 allowed it).

    Heredocs, as bash reads them (W2 hotfix, 2026-09-29): each real operator (heredoc_openers) queues
    its delimiter, the REST of its line is still split and checked as commands (`cat <<'EOF' && rm
    ...`, `cat <<EOF | python -`), and the bodies are swallowed whole starting at the next unquoted
    newline, so text inside one (Python, a file's contents, ...) is never mistaken for a typed delete
    or write, while everything after the terminator is checked like any top-level command. With `bodies`, each
    heredoc body is appended to it as (opener segment, body text) (nested shell code, hooklib.nested).

    A `#` comment (comment_starts) runs to the end of its line: its text stays in the segment (strip_comment decides
    what to cut), but no quote opens and nothing splits inside it (round-4 nested-code finding: an apostrophe in
    `# it's` opened a phantom quote that swallowed the next line's delete). Not inside an open backquote (bash ends
    the substitution at its closing backquote, comment or not), and not at all in a command holding a PowerShell
    `<#` block comment (its ` #>` is no line comment): there the old reading stands.

    `powershell` names the shell (round 5, HB-0373). None keeps the shell-blind reading above (W1, G1, A1, F1). False
    reads Bash: a backslash escapes the next character (`\\;` is no boundary, `\\'` opens no quote: P2), a
    backslash-newline joins the lines (P4), a `<#` is nothing special (item 1), and a `{` glued to a word is brace
    expansion, kept in the word with its matching `}` (P1: `rm -rf /c/x/{a,b}/$d` used to read as `rm -rf /c/x/`); only a
    `{` standing alone as a word opens a group. True reads PowerShell: a backtick escapes the next character, a
    backtick-newline joins the lines, and a `<# ... #>` block comment becomes a blank (it ends a word, P3) with nothing
    inside it opening a quote or splitting (item 1). In every mode a bare `{}` word is a word, not a block (item 2:
    `find -exec CMD {} \\;`)."""
    segments = []
    buf = []
    i = 0
    n = len(cmd)
    quote = None
    pending = []
    expansion_depth = 0  # open `${` braces: their `{` and `}` belong to the word, not a block
    line_comments = powershell is not None or PS_BLOCK_COMMENT not in cmd
    bash = powershell is False
    escape = None if powershell is None else ("`" if powershell else "\\")
    string_escape = "`" if powershell else "\\"  # the escape inside "...": PowerShell's backtick, else a backslash
    word_braces = 0  # Bash: open `{` glued to a word (brace expansion): their `{` and `}` belong to the word
    ps_blocks = []  # PowerShell: per open `{`, the word buffer a glued block interrupted, or None for a free one
    backquote_open = False
    while i < n:
        c = cmd[i]
        if quote:
            buf.append(c)
            if c == quote:
                quote = None
            elif c == string_escape and quote == '"' and i + 1 < n:
                buf.append(cmd[i + 1])
                i += 1
            i += 1
            continue
        if c == escape and i + 1 < n:
            if cmd[i + 1] == "\n":
                i += 2  # a line continuation: the two lines are one
                continue
            buf.append(cmd[i:i + 2])  # an escaped character is plain text
            i += 2
            continue
        if c in ("'", '"'):
            quote = c
            buf.append(c)
            i += 1
            continue
        if powershell and cmd.startswith(PS_BLOCK_COMMENT, i):
            close = cmd.find(PS_BLOCK_COMMENT_END, i + 2)
            if close >= 0:
                buf.append(" ")  # a block comment ends the word before it and holds nothing that runs
                i = close + len(PS_BLOCK_COMMENT_END)
                continue
        if c == "{" and cmd.startswith("{}", i):
            buf.append("{}")  # a bare `{}` (find's and xargs' placeholder) is a word
            i += 2
            continue
        if bash and c == "{" and not (i > 0 and cmd[i - 1] == "$") and not brace_opens_group(cmd, i):
            word_braces += 1
            buf.append(c)
            i += 1
            continue
        if bash and c == "}" and word_braces > 0 and expansion_depth == 0:
            word_braces -= 1
            buf.append(c)
            i += 1
            continue
        if bash and word_braces and (c in SHLEX_WHITESPACE or c in ";&|()"):
            word_braces = 0  # brace expansion never spans a blank or an operator
        if (c == "{" and i > 0 and cmd[i - 1] == "$") or (c == "}" and expansion_depth > 0):
            expansion_depth += 1 if c == "{" else -1
            buf.append(c)
            i += 1
            continue
        if powershell and c == "{":
            if i > 0 and cmd[i - 1] not in GROUP_BRACE_BEFORE:
                # a block glued to a word (`a{b}c`, `%{...}`): its text is a segment of its own and the word keeps a `{}`
                # in its place, so the arguments after the `}` stay with their command (round-5 review item 4)
                ps_blocks.append(buf)
                buf = []
                i += 1
                continue
            ps_blocks.append(None)  # a free-standing block: cut as before
        if powershell and c == "}" and ps_blocks:
            outer = ps_blocks.pop()
            if outer is not None:
                segments.append("".join(buf))
                buf = outer
                buf.append("{}")
                i += 1
                continue
        if c == "`" and not powershell and (i == 0 or cmd[i - 1] != "\\"):
            backquote_open = not backquote_open
        if c == "#" and line_comments and not backquote_open and expansion_depth == 0 and comment_starts(cmd, i):
            eol = cmd.find("\n", i)
            eol = n if eol < 0 else eol
            buf.append(cmd[i:eol])
            i = eol
            continue
        if c in (";", "&", "|", "\n", "{", "}"):
            j = i + 1
            if c != "\n" and j < n and cmd[j] == c:
                j += 1
            seg = "".join(buf)
            segments.append(seg)
            pending.extend(opener + (seg,) for opener in heredoc_openers(seg))
            buf = []
            i = j
            if c == "\n" and pending:
                i = skip_heredoc_bodies(cmd, i, pending, bodies)
                pending = []
            continue
        buf.append(c)
        i += 1
    segments.append("".join(buf))
    segments.extend("".join(outer) for outer in ps_blocks if outer is not None)  # words around an unclosed block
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
PS_FLAG_MAX = 64  # characters a `-Flag:` word may hold (real flag names are far shorter); bounds the colon test
# the only characters shlex (posix=False, whitespace_split) ends a word on - NOT str.isspace(): NBSP, VT, FF, FS, NEL,
# U+2003, U+2028, U+3000 and the like are word characters to shlex (HB-0372)
SHLEX_WHITESPACE = " \t\r\n"
SHLEX_QUOTES = "'\""
UNQUOTED_WORD = re.compile(r"[^ \t\r\n]+")
# what a quoted run glued mid-word may not hold for shlex and the shell to still agree on the word (HB-0372): a word
# break shlex would take (whitespace) or anything that can move where the shell's string ends (`$`, a backtick, and in
# Bash a backslash; a PowerShell path's backslash is a plain character)
GLUED_UNSAFE = re.compile(r"[ \t\r\n$`\\]")
GLUED_UNSAFE_PS = re.compile(r"[ \t\r\n$`]")
COMMENT_BLANK = " \t"  # a `#` starts a comment only after one of these (both shells), never after a CR or a quote
# an expansion or substitution the `#` may sit inside, where it starts no comment: its opener and the bracket that
# closes it. One still open at the `#` (expansions_closed) means no cut.
EXPANSION_OPENERS = {"${": "}", "$(": ")", "$[": "]", "<(": ")", ">(": ")"}
NESTED_CLOSERS = {"(": ")", "{": "}", "[": "]"}
EXPANSION_UNSAFE = "'\"`\\"  # inside an expansion, a quote, backtick or backslash can move where it ends: no cut
PS_BLOCK_COMMENT = "<#"
PS_BLOCK_COMMENT_END = "#>"
# PowerShell's argument breaks beyond shlex's four (P3): its other whitespace, as escapes so the source stays ASCII
PS_EXTRA_BLANKS = "\u000b\u000c\u0085\u00a0\u1680\u2000\u2001\u2002\u2003\u2004\u2005\u2006\u2007\u2008\u2009\u200a" \
                  "\u2028\u2029\u202f\u205f\u3000"
PS_PAREN_GLUE = " \t\r\n$@(,:=!"  # a `(` after one of these is part of an expression, not a new argument
PS_SPLIT_HINT = re.compile("[" + PS_EXTRA_BLANKS + "]|[^ \\t\\r\\n$@(,:=!][({]")
PS_HERE_STRING = re.compile(r"""@(['"])[ \t]*\r?\n.*?\n\1@""", re.S)  # collapse_here_strings
PS_HERE_STRING_MAX = 64  # here-string openers collapse_here_strings reads per segment
PS_GLUED_OPENERS = "({"  # a `(` or `{` glued to a word starts a new argument (ps_split_arguments)
MAX_COMMAND_CHARS = 128 * 1024  # longer commands are not parsed: W2 / W3 judge them from the raw text (review item 5)
EXE_EXTENSION = ".exe"
BRACE_MAX = 64  # brace-expansion words read per word; past it the unexpanded word is judged with them
BRACE_WORD_MAX = 4096  # characters of a word brace expansion reads; a longer word is judged as written
GROUP_BRACE_BEFORE = " \t\r\n;&|()"  # what may precede a `{` that opens a Bash group (brace_opens_group)
# where a comment ends: a LF in both shells; PowerShell 5.1 also ends one at a lone CR (round-4 review N1; it does
# not at U+0085, U+2028 or U+2029)
COMMENT_END_PS = re.compile(r"[\r\n]")


def word_spans(s):
    """[(start, end), ...] of the words shlex.split(s, posix=False) returns, in one linear pass (HB-0371). shlex builds
    a word one character at a time (`self.token = self.token + c`), quadratic in its length: one 200 KB word took
    1.3-3.0 s. Same reading: a word ends only on SHLEX_WHITESPACE; a quote opens a string only at the start of a word and
    the string ends at the same quote (posix=False: no escapes), which also ends the word; a quote inside a word is a
    plain character. ValueError on a string that never closes, as shlex raises."""
    spans = []
    i = 0
    n = len(s)
    while i < n:
        c = s[i]
        if c in SHLEX_WHITESPACE:
            i += 1
        elif c in SHLEX_QUOTES:
            close = s.find(c, i + 1)
            if close < 0:
                raise ValueError("No closing quotation")
            spans.append((i, close + 1))
            i = close + 1
        else:
            end = UNQUOTED_WORD.match(s, i).end()
            spans.append((i, end))
            i = end
    return spans


def split_words(s):
    """shlex.split(s, posix=False), linear (word_spans)."""
    return [s[a:b] for a, b in word_spans(s)]


def comment_blank_before(text, i, powershell):
    """Whether the `#` at text[i] follows a real blank: the start of the text, or a space or tab that a Bash backslash
    does not escape (an odd run of backslashes before it glues it into the word)."""
    if i == 0:
        return True
    if text[i - 1] not in COMMENT_BLANK:
        return False
    if powershell:
        return True
    k = i - 2
    while k >= 0 and text[k] == "\\":
        k -= 1
    return (i - 2 - k) % 2 == 0


def read_words(text, powershell, find_comment=False):
    """(in step, comment offset) for one reading of text's quotes, in the order shlex reads them. In step: no quote that
    shlex and the shell read differently. Both shells also open a string in the MIDDLE of a word (`a"b $d c"` is one word
    that expands `$d`; Bash's `$'a\\' '/x/$d' /z'` is one word too), which shlex reads as a bare character and then takes a
    later `'...'` inside that string for a single-quoted word of its own. A mid-word string stays in step only when it
    holds no whitespace, `$`, backtick or Bash backslash (GLUED_UNSAFE): both then read the same word around it
    (`2>"/dev/null"`, `--opt="x"`). A closing word-start quote ends the word, as shlex ends it. PowerShell's
    `-Flag:'value'` is the mid-word quote it writes on purpose. With find_comment, the offset of the first unquoted `#`
    that begins a word after a real blank (comment_blank_before) is returned, else -1; the reading stops there."""
    quote = None
    in_word = False
    word_start = 0
    i = 0
    n = len(text)
    while i < n:
        c = text[i]
        if quote:
            if c == quote:
                quote = None
                in_word = False
        elif c in SHLEX_WHITESPACE:
            in_word = False
        elif c in SHLEX_QUOTES:
            if in_word and not (powershell and i - word_start <= PS_FLAG_MAX
                                and PS_FLAG_COLON_WORD.match(text[word_start:i])):
                close = text.find(c, i + 1)
                if close < 0 or (GLUED_UNSAFE_PS if powershell else GLUED_UNSAFE).search(text, i + 1, close):
                    return False, -1
                i = close + 1
                continue
            quote = c
            in_word = False
        elif c == "#" and find_comment and not in_word and comment_blank_before(text, i, powershell):
            return True, i
        elif not in_word:
            in_word = True
            word_start = i
        i += 1
    return True, -1


def quotes_in_step(text, powershell):
    """Whether shlex and the shell read text's quotes alike (read_words)."""
    return read_words(text, powershell)[0]


def expansions_closed(head):
    """Whether every expansion opened in head (EXPANSION_OPENERS: `${`, `$(`, `$[`, `<(`, `>(`) is closed again, with no
    quote, backtick or backslash inside one (any of them can move where it ends). One pass with a stack of the brackets
    still to close; a bracket opened inside an expansion is nested and must close too."""
    stack = []
    i = 0
    n = len(head)
    while i < n:
        opener = head[i:i + 2]
        if opener in EXPANSION_OPENERS:
            stack.append(EXPANSION_OPENERS[opener])
            i += 2
            continue
        c = head[i]
        if stack:
            if c in EXPANSION_UNSAFE:
                return False
            if c in NESTED_CLOSERS:
                stack.append(NESTED_CLOSERS[c])
            elif c == stack[-1]:
                stack.pop()
        i += 1
    return not stack


def comment_end(segment, at, powershell):
    """The offset where the comment that starts at segment[at] ends (its line break), or -1 when it runs to the end."""
    if powershell:
        m = COMMENT_END_PS.search(segment, at)
        return m.start() if m else -1
    return segment.find("\n", at)


def strip_comment(segment, powershell):
    """segment without a trailing `# comment` (HB-0372: its words were read as arguments, so a delete with a comment
    fired W2 on `#`, and an apostrophe in it withdrew the single-quote exemption). Cut only where the shell itself reads a
    comment, from the `#` to the end of its line (comment_end; a later line of the segment is kept and read as before).
    Any doubt keeps the segment whole, which reads the comment's words as arguments, as before: quotes not in step
    (read_words), a Bash escape or `$'`/`$"` string before the `#` (BASH_QUOTE_ESCAPE), a backtick before it, an
    expansion still open at it (expansions_closed), a PowerShell smart quote before it or a `<#` block comment anywhere
    in the segment."""
    if "#" not in segment:
        return segment
    in_step, at = read_words(segment, powershell, find_comment=True)
    if not in_step or at < 0:
        return segment
    head = segment[:at]
    if "`" in head or not expansions_closed(head):
        return segment
    if powershell:
        if PS_BLOCK_COMMENT in segment or PS_SMART_QUOTE.search(head):
            return segment
    elif BASH_QUOTE_ESCAPE.search(head):
        return segment
    eol = comment_end(segment, at, powershell)
    return head + (segment[eol:] if eol >= 0 else "")


def single_quotes_trusted(segment, powershell):
    """Whether a `'...'` word of this segment is really single-quoted for the shell that runs it, not only for shlex:
    no escape or string form shlex cannot see (BASH_QUOTE_ESCAPE; PowerShell's backtick-escaped quote and smart quotes)
    and every quote opens at the start of a word (quotes_in_step). Any doubt withdraws the exemption: the target is
    judged as if unquoted, which can only fire more. A comment the shell reads is not part of the segment (strip_comment)."""
    segment = strip_comment(segment, powershell)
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


def ps_split_arguments(s):
    """s with what PowerShell also reads as an argument break made a plain space (P3, HB-0373): its extra whitespace
    (PS_EXTRA_BLANKS: NBSP, NEL, VT, FF, U+2003, U+2028, U+3000, ...), and a blank before an unquoted `(` glued to a word
    (`C:\\x\\a('..')` is the two arguments `C:\\x\\a` and `..`). Quoted text is left alone."""
    out = []
    quote = None
    braced = False  # inside a `${...}` variable name, where `(` is a plain character: `${env:ProgramFiles(x86)}`
    for i, c in enumerate(s):
        if quote:
            if c == quote:
                quote = None
        elif braced:
            braced = c != "}"
        elif c == "{" and i > 0 and s[i - 1] == "$":
            braced = True
        elif c in ("'", '"'):
            quote = c
        elif c in PS_EXTRA_BLANKS:
            c = " "
        elif c in PS_GLUED_OPENERS and i > 0 and s[i - 1] not in PS_PAREN_GLUE:
            out.append(" ")
        out.append(c)
    return "".join(out)


def prepared_text(segment, powershell):
    """The text shlex is given for a segment: its command prefix and a leading call operator removed, a PowerShell
    comma list split into words and PowerShell's other argument breaks made blanks (ps_split_arguments)."""
    s = strip_command_prefix(segment).strip()
    s = re.sub(r"^&\s*", "", s)  # a leading PowerShell call operator
    if not powershell:
        return s
    if PS_SPLIT_HINT.search(s):
        s = ps_split_arguments(s)
    return expand_ps_commas(s)


def collapse_here_strings(segment):
    """segment with every PowerShell here-string (`@'` or `@"` at a line end, through a line starting `'@` / `"@`)
    replaced by an empty `''`: its body is one argument whose quotes are data, which no word reader here pairs. Used only
    for a segment that does not tokenize as written (round-5 re-review, the replay's two here-string false positives)."""
    if segment.count("@'") + segment.count('@"') > PS_HERE_STRING_MAX:
        return segment  # each unclosed opener scans to the end: past this many, the segment stays as written
    return PS_HERE_STRING.sub("''", segment)


def command_word(word, powershell):
    """A command word as the shell finds it (P4, HB-0373): quotes removed (`r''m`, `r"m"`, `rm""`), the escape character
    removed (Bash `\\rm`, PowerShell `` r`m ``), any directory dropped (`/bin/rm`), `.exe` dropped, lowercase."""
    w = word.replace("'", "").replace('"', "").replace("`" if powershell else "\\", "")
    w = w.replace("\\", "/").rsplit("/", 1)[-1].lower()
    return w[:-len(EXE_EXTENSION)] if w.endswith(EXE_EXTENSION) else w


def brace_alternatives(word, start):
    """(open, close, [alternative, ...]) for the first Bash brace expansion in word at or after start - a `{` (not `${`)
    whose matching `}` holds a top-level comma - or None. One pass with a stack of open braces and their commas; of the
    expansions closed, the one opened first wins (Bash expands left to right)."""
    stack = []
    best = None
    for j in range(start, len(word)):
        ch = word[j]
        if ch == "{":
            stack.append((j, []))
        elif ch == "," and stack:
            stack[-1][1].append(j)
        elif ch == "}" and stack:
            o, commas = stack.pop()
            if commas and (o == 0 or word[o - 1] != "$") and (best is None or o < best[0]):
                best = (o, j, commas)
    if best is None:
        return None
    o, j, commas = best
    cuts = [o] + commas + [j]
    return o, j, [word[cuts[k] + 1:cuts[k + 1]] for k in range(len(cuts) - 1)]


def brace_expand(word):
    """word's Bash brace expansions (`/c/x/{a,b}/f` -> `/c/x/a/f`, `/c/x/b/f`; nested too), at most BRACE_MAX words; past
    that, the words so far plus word itself (P1, HB-0373). [word] when it holds none."""
    if "{" not in word or "," not in word or len(word) > BRACE_WORD_MAX:
        return [word]
    done = []
    work = [(word, 0)]
    while work and len(done) < BRACE_MAX:
        w, start = work.pop()
        found = brace_alternatives(w, start)
        if found is None:
            done.append(w)
            continue
        i, j, alternatives = found
        for alt in reversed(alternatives):
            work.append((w[:i] + alt + w[j + 1:], i))
    if work:
        done.append(word)  # past the cap: the unexpanded word is judged too
    return done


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
    counts in a segment where shlex and the shell can read the quotes differently (single_quotes_trusted). A trailing
    comment is cut first (strip_comment), and an empty `""` / `''` glued to the end of the word before it is dropped:
    Bash reads `'a'""` as the one word `a`, PowerShell as `a` and an empty argument, which names no path (HB-0372: it
    used to be an empty target)."""
    segment = strip_comment(segment, powershell)
    s = prepared_text(segment, powershell)
    try:
        spans = word_spans(s)  # shlex.split(s, posix=False): never eats backslashes in C:\... paths
    except ValueError:
        return None
    out = []
    trusted = lazy_trust(segment, powershell)
    prev_end = -1
    for start, end in spans:
        t = s[start:end]
        glued_empty = start == prev_end and t in ('""', "''")
        prev_end = end
        if glued_empty or REDIRECT_TOKEN.match(t):
            continue
        single = is_single_quoted_word(t, trusted)
        if len(t) >= 2 and t[0] == t[-1] and t[0] in ("'", '"'):
            t = t[1:-1]
        out.append(Token(t, single))
    if out and not powershell and not out[0].single_quoted and out[0].text.startswith("{"):
        # a Bash brace expansion as the command word is the command and its first arguments: `{rm,-rf,$d}` (P1)
        out[:1] = [Token(w, False) for w in brace_expand(out[0].text)]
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
    if not toks or command_word(toks[0].text, powershell) not in DELETE_VERBS:
        return None
    if not powershell:  # each Bash brace expansion of a target is a target of its own (P1)
        toks = toks[:1] + [Token(w, t.single_quoted) for t in toks[1:]
                           for w in ([t.text] if t.single_quoted else brace_expand(t.text))]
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
