"""Shell code nested inside a typed command (RULES.md sect. 24 "nested shell code", round 4). W2 and W3 judge each piece
of literal code found here exactly like a typed command; this module only finds it.

    scan(cmd, powershell) -> Scan(codes=[Nested(text, powershell), ...], opaque=bool)

Literal code: the argument of `eval`, `bash|sh|zsh|dash|ksh -c` (any option cluster holding `c`: `-lc`, `-ec`),
`pwsh|powershell -Command` (and `-EncodedCommand`, decoded; powershell.exe's bare positional), `Invoke-Expression|iex`,
`cmd /c|/k`, the command behind a wrapper (`sudo`, `env`, `command`, `exec`, `nohup`, `nice`, `timeout`), `xargs`'s command
(its stdin arguments read as `$XARGS_INPUT`) and `find -exec`'s (the path as `$FIND_PATH`). Fed code: when a command reads
code from its standard input (a shell with no code and no script, `-s`, `-Command -`, `/dev/stdin`, a bare `iex`, a
`read ... eval "$c"` loop), every printf / echo literal, `<<<` here-string and `cat` heredoc in the command is read as
code too, with `\\n` and `\\0` decoded to line breaks; a heredoc into a shell is always code. Opaque: code that cannot be
read (its command word is itself a variable or substitution: `eval "$c"`, `bash -c "$cmd"`) or any stdin reader; W2 then
looks for a delete verb with a non-literal target anywhere in the text. Nesting is followed MAX_DEPTH levels deep, over
at most BUDGET_CHARS of code in MAX_CODES pieces; past that the command is opaque too, so only the anywhere test reads
the rest."""
import base64
import binascii
import functools
import re
from typing import List, NamedTuple

from hooklib.shell import command_word, prepared_text, split_top_level, strip_comment, word_spans

MAX_DEPTH = 4  # levels of code inside code that are read
BUDGET_CHARS = 20_000  # nested code read per command in all; past it (or MAX_CODES), only the anywhere test
MAX_CODES = 2_000  # pieces of nested code read per command (each is scanned, then judged by W2 and W3)
POSIX_SHELLS = frozenset({"bash", "sh", "zsh", "dash", "ksh", "ash", "mksh", "fish", "csh", "tcsh"})
PS_SHELLS = frozenset({"pwsh", "powershell"})
CMD_SHELLS = frozenset({"cmd"})
PS_EVAL = frozenset({"invoke-expression", "iex"})
PRODUCERS = frozenset({"printf", "echo", "print", "write-output", "write-host"})
HEREDOC_FEEDERS = frozenset({"cat", "tee"})  # a heredoc into one of these is fed on, never run itself
# a wrapper's options that take the next word as their value; the wrapper runs the command after them
WRAPPER_VALUE_FLAGS = {
    "sudo": frozenset({"-u", "-g", "-C", "-D", "-h", "-p", "-r", "-t", "-U", "-T"}),
    "doas": frozenset({"-u", "-C"}),
    "env": frozenset({"-u", "-C", "-S", "--unset", "--chdir", "--split-string"}),
    "exec": frozenset({"-a"}),
    "nice": frozenset({"-n"}),
    "ionice": frozenset({"-c", "-n", "-p", "-P", "-u"}),
    "timeout": frozenset({"-s", "-k"}),
    "command": frozenset(),
    "nohup": frozenset(),
    "setsid": frozenset(),
    "stdbuf": frozenset({"-i", "-o", "-e"}),
    "busybox": frozenset(),
    "watch": frozenset({"-n", "--interval", "-d"}),
    "wsl": frozenset({"-d", "--distribution", "-u", "--user", "--cd"}),
}
WRAPPERS = frozenset(WRAPPER_VALUE_FLAGS)
CODE_FLAG_RUNNERS = frozenset({"su", "script", "flock"})  # run the code given to -c / --command (code_flag_value)
CODE_LONG_FLAG = "--command"
ENV_SPLIT_FLAGS = ("-S", "--split-string")  # env's string, split into the command and its arguments
GIT_EXEC_FLAGS = ("-x", "--exec")  # `git rebase -x CMD`: CMD runs as shell code after each commit
PARALLEL_INPUT = "$PARALLEL_INPUT"  # what GNU parallel puts in place of `{}`, or appends
PARALLEL_ARGS = frozenset({":::", "::::", ":::+", "::::+"})
PARALLEL_VALUE_FLAGS = frozenset({"-j", "--jobs", "-S", "--sshlogin", "-N", "-n", "-L", "-l", "--delay", "--timeout"})
BASE64_TOOLS = frozenset({"base64", "openssl"})
BASE64_DECODE_FLAGS = frozenset({"-d", "--decode", "-D"})
PROCESS_SUBST = "<("  # `bash <(...)` / `source <(...)`: the inner command's output is the program
XARGS_VALUE_FLAGS = frozenset({"-I", "-i", "-n", "-P", "-d", "-a", "-L", "-l", "-s", "-E", "-e"})
XARGS_INPUT = "$XARGS_INPUT"  # what xargs appends or substitutes: the words it reads, unknown here
FIND_PATH = "$FIND_PATH"  # what find puts in place of `{}`
FIND_EXEC = frozenset({"-exec", "-execdir", "-ok", "-okdir"})
FIND_EXEC_END = frozenset({";", "\\;", "+"})
PS_COMMAND_FLAG = "-command"
PS_ENCODED_FLAG = "-encodedcommand"
PS_FILE_FLAG = "-file"
PS_VALUE_FLAGS = ("-executionpolicy", "-windowstyle", "-outputformat", "-inputformat", "-version", "-psconsolefile",
                  "-workingdirectory", "-configurationname", "-settingsfile", "-custompipename")
PS_VALUE_ALIASES = frozenset({"-ep", "-ex", "-wd", "-of", "-if", "-w", "-o", "-i", "-v"})
PS_FLAG_MIN = 3  # characters of an abbreviated PowerShell flag read as the flag it starts (`-com`, `-enc`)
STDIN_PATHS = frozenset({"/dev/stdin", "-"})
# a word that is not literal code: a variable, a substitution, a parameter
NON_LITERAL = re.compile(r"\$[\w{(@*#?!-]|`|%\w+%")
EXE_SUFFIX = re.compile(r"\.exe$", re.I)
REDIRECT = re.compile(r"^(\d*)(<<<|<<-?|<>|<&|>&|&>>?|>>?|<)(.*)$")  # a redirection word: fd, operator, glued target
OCTAL = "01234567"
OCTAL_MAX = 3  # digits after `\0` printf reads as one octal escape
ESCAPES = {"n": "\n", "r": "\r", "t": "\t", "\\": "\\"}


class Nested(NamedTuple):
    """One piece of literal shell code: its text, and whether PowerShell runs it."""
    text: str
    powershell: bool


class Scan(NamedTuple):
    """Every piece of literal code found in a command, and whether some code could not be read (opaque)."""
    codes: List[Nested]
    opaque: bool


def command_name(word):
    """A command word as a bare lowercase name: no directory, no `.exe`."""
    return EXE_SUFFIX.sub("", word.replace("\\", "/").rsplit("/", 1)[-1].lower())


def unquote(word, powershell):
    """word with the shell's quote removal: Bash single quotes are literal, double quotes keep `\\"`, `\\\\`, `\\$` and
    `\\``-escapes, a backslash outside quotes escapes the next character; PowerShell's escape is the backtick and a
    doubled quote is one quote."""
    escape = "`" if powershell else "\\"
    out = []
    quote = None
    i = 0
    n = len(word)
    while i < n:
        c = word[i]
        if quote == "'":
            if c == "'" and powershell and i + 1 < n and word[i + 1] == "'":
                out.append("'")
                i += 1
            elif c == "'":
                quote = None
            else:
                out.append(c)
        elif quote == '"':
            if c == '"' and powershell and i + 1 < n and word[i + 1] == '"':
                out.append('"')
                i += 1
            elif c == '"':
                quote = None
            elif c == escape and i + 1 < n and (powershell or word[i + 1] in '"\\$`'):
                out.append(word[i + 1])
                i += 1
            else:
                out.append(c)
        elif c in ("'", '"'):
            quote = c
        elif c == escape and i + 1 < n:
            out.append(word[i + 1])
            i += 1
        else:
            out.append(c)
        i += 1
    return "".join(out)


def decode_escapes(s):
    """s with printf's / `echo -e`'s escapes decoded: `\\n`, `\\r`, `\\t`, `\\\\`, and `\\0` (with up to three octal
    digits, a NUL) as a line break, since a NUL separates commands for a `read -d ""` loop."""
    out = []
    i = 0
    n = len(s)
    while i < n:
        c = s[i]
        if c == "\\" and i + 1 < n:
            nxt = s[i + 1]
            if nxt == "0":
                j = i + 2
                while j < n and j < i + 2 + OCTAL_MAX and s[j] in OCTAL:
                    j += 1
                out.append("\n")
                i = j
                continue
            if nxt in ESCAPES:
                out.append(ESCAPES[nxt])
                i += 2
                continue
        out.append(c)
        i += 1
    return "".join(out)


def segment_words(seg, powershell):
    """(prepared text, [(start, end), ...]) of a segment's words, glued words merged (`'a'"b"` is one word to both
    shells), or (text, None) when it does not tokenize."""
    s = prepared_text(strip_comment(seg, powershell), powershell)
    try:
        spans = word_spans(s)
    except ValueError:
        return s, None
    merged = []
    for a, b in spans:
        if merged and merged[-1][1] == a:
            merged[-1] = (merged[-1][0], b)
        else:
            merged.append((a, b))
    return s, merged


def is_ps_flag(word, full, short=()):
    """Whether a lowercase PowerShell flag is `full` or an abbreviation of it (PS_FLAG_MIN characters up), or an alias."""
    return word in short or (len(word) >= PS_FLAG_MIN and full.startswith(word))


class Found:
    """What one text holds: literal codes (with whether an eval runs them), the literals it could feed a shell,
    and the stdin / unreadable flags."""

    def __init__(self):
        self.codes = []
        self.fed = []
        self.consumer = False
        self.unreadable = False
        self.has_read = False
        self.base64 = False  # a `base64 -d` in the text: what is fed on may be base64 (item 3)
        self.in_substitution = False  # reading the inside of a `<( ... )` (scan_segment)
        self.stdin_code = set()  # segments whose shell reads its program from a heredoc / here-string

    def code(self, text, powershell, by_eval=False):
        self.codes.append((Nested(text, powershell), by_eval))


def without_redirects(un):
    """(un without its redirection words and their targets, whether stdin is redirected away from the pipe)."""
    out = []
    stdin_redirected = False
    j = 0
    while j < len(un):
        m = REDIRECT.match(un[j])
        if m is None:
            out.append(un[j])
            j += 1
            continue
        fd, op, glued = m.groups()
        if op.startswith("<") and fd in ("", "0"):
            stdin_redirected = True
        j += 1 if glued else 2
    return out, stdin_redirected


def posix_shell(un, found):
    """True when `bash` reads its program from stdin (`-s`, no code, `/dev/stdin`); records `-c CODE`. A script
    file is out of reach."""
    has_c = False
    stdin = False
    j = 1
    while j < len(un):
        w = un[j]
        if w == "--":
            j += 1
            break
        if w in ("-o", "+o", "-O", "+O", "--rcfile", "--init-file"):
            j += 2
            continue
        if w.startswith("--"):
            j += 1
            continue
        if len(w) > 1 and w[0] in "-+":
            has_c = has_c or "c" in w[1:]
            stdin = stdin or "s" in w[1:]
            j += 1
            continue
        break
    if has_c:
        if j < len(un):
            found.code(un[j], False)
        return False
    return stdin or j >= len(un) or un[j] in STDIN_PATHS


def ps_shell(un, name, found):
    """True when `pwsh|powershell` reads its program from stdin (`-Command -`, no command); records `-Command CODE...`,
    `-EncodedCommand B64` (decoded) and powershell.exe's bare positional command. A `-File` script is out of reach."""
    j = 1
    mode = None
    while j < len(un):
        wl = un[j].lower()
        if not wl.startswith("-") or wl == "-":
            break
        if wl == "-c" or is_ps_flag(wl, PS_COMMAND_FLAG):
            mode = "command"
            j += 1
            break
        if wl in ("-e", "-ec") or is_ps_flag(wl, PS_ENCODED_FLAG):
            mode = "encoded"
            j += 1
            break
        if wl == "-f" or is_ps_flag(wl, PS_FILE_FLAG):
            mode = "file"
            j += 1
            break
        if wl in PS_VALUE_ALIASES or any(is_ps_flag(wl, full) for full in PS_VALUE_FLAGS):
            j += 2
            continue
        j += 1
    rest = un[j:]
    if mode is None:
        mode = "command" if (name == "powershell" and rest) else ("file" if rest else "stdin")
    if mode == "encoded":
        try:
            found.code(base64.b64decode(rest[0], validate=True).decode("utf-16-le"), True)
        except (IndexError, ValueError, binascii.Error, UnicodeDecodeError):
            found.opaque = True
    elif mode == "command" and rest and rest != ["-"]:
        found.code(" ".join(rest), True)
    else:
        return mode != "file" or rest[:1] == ["-"]
    return False


def wrapper_end(name, un, i):
    """The index of the command a wrapper runs (past its options, env's assignments, timeout's duration), or len(un)."""
    flags = WRAPPER_VALUE_FLAGS[name]
    j = i + 1
    while j < len(un):
        w = un[j]
        if w == "--":
            return j + 1
        if name == "command" and w in ("-v", "-V"):
            return len(un)  # it prints, it does not run
        if w.startswith("-") and len(w) > 1:
            j += 2 if w in flags else 1
            continue
        if name == "env" and "=" in w:
            j += 1
            continue
        if name == "timeout":
            return j + 1  # the duration
        return j
    return j


def words_end(words, raw, i):
    """Where the command starting at word i ends: before the first redirection word (it redirects the outer command,
    which is judged on its own), or at the last word."""
    k = next((k for k in range(i + 1, len(raw)) if REDIRECT.match(raw[k])), len(raw))
    return words[k - 1][1]


def xargs_code(s, words, raw, un, i):
    """xargs's command as code, the words it reads from stdin standing in as XARGS_INPUT (substituted for `-I`'s
    string, appended otherwise)."""
    j = i + 1
    replace = None
    while j < len(un) and un[j].startswith("-") and len(un[j]) > 1:
        if un[j] in XARGS_VALUE_FLAGS:
            if un[j] in ("-I", "-i") and j + 1 < len(un):
                replace = un[j + 1]
            j += 2
        elif un[j].startswith("-I") and len(un[j]) > 2:
            replace = un[j][2:]
            j += 1
        else:
            j += 1
    if j >= len(un):
        return None
    rest = s[words[j][0]:words_end(words, raw, j)]
    return rest.replace(replace, XARGS_INPUT) if replace else rest + " " + XARGS_INPUT


def find_exec_codes(s, words, un):
    """The command of each `find -exec ... ;` as code, `{}` standing in as FIND_PATH."""
    out = []
    j = 0
    while j < len(un):
        if un[j] in FIND_EXEC and j + 1 < len(un):
            k = j + 1
            while k < len(un) and un[k] not in FIND_EXEC_END:
                k += 1
            end = words[k - 1][1] if k > j + 1 else words[j][1]
            if un[j + 1] != "rm":  # W2 judges `find -exec rm` itself
                out.append(s[words[j + 1][0]:end].replace("{}", FIND_PATH))
            j = k
        j += 1
    return out


def here_strings(s, words):
    """The literal of each `<<<` here-string in a segment."""
    out = []
    for n, (a, b) in enumerate(words):
        w = s[a:b]
        if w == "<<<" and n + 1 < len(words):
            out.append(s[words[n + 1][0]:words[n + 1][1]])
        elif w.startswith("<<<") and len(w) > 3:
            out.append(w[3:])
    return out


def head_command(text, powershell):
    """The command a segment runs, as command_word reads it, past any WRAPPERS and their options, assignments and
    timeout's duration (`sudo -u x rm ...` -> `rm`), split on blanks only: for a segment that does not tokenize
    (round-5 re-review item 1). "" when there is none."""
    words = prepared_text(text, powershell).split()
    i = 0
    while i < len(words):
        name = command_word(words[i], powershell)
        if name not in WRAPPER_VALUE_FLAGS:
            return name
        flags = WRAPPER_VALUE_FLAGS[name]
        i += 1
        while i < len(words) and (words[i].startswith("-") or "=" in words[i]
                                  or (name == "timeout" and words[i][:1].isdigit())):
            i += 2 if words[i] in flags else 1
    return ""


def env_split_code(un):
    """The command `env -S STRING [args]` runs (STRING split into words), or None without -S."""
    for k in range(1, len(un)):
        w = un[k]
        if w in ENV_SPLIT_FLAGS and k + 1 < len(un):
            return " ".join(un[k + 1:])
        if w.startswith(ENV_SPLIT_FLAGS[1] + "="):
            return " ".join([w.split("=", 1)[1]] + un[k + 1:])
        if w.startswith(ENV_SPLIT_FLAGS[0]) and len(w) > len(ENV_SPLIT_FLAGS[0]):
            return " ".join([w[len(ENV_SPLIT_FLAGS[0]):]] + un[k + 1:])
        if not w.startswith("-") and "=" not in w:
            return None  # the command: options after it are its own
    return None


def code_flag_value(un):
    """The code given to `-c` / `--command` (or an option cluster ending in c: `script -qc`), or None."""
    for k in range(1, len(un)):
        w = un[k]
        if w.startswith(CODE_LONG_FLAG + "="):
            return w.split("=", 1)[1]
        if (w == CODE_LONG_FLAG or (len(w) > 1 and w[0] == "-" and w[1] != "-" and w.endswith("c"))) and k + 1 < len(un):
            return un[k + 1]
    return None


def flock_command(s, words, raw, un):
    """The command `flock [options] FILE COMMAND...` runs, as text, or None (`flock FD`, or no command)."""
    j = 1
    while j < len(un) and un[j].startswith("-") and len(un[j]) > 1:
        j += 2 if un[j] in ("-w", "--timeout", "-E", "--conflict-exit-code") else 1
    j += 1  # the lock file
    if j >= len(un):
        return None
    return s[words[j][0]:words_end(words, raw, j)]


def git_exec_codes(un):
    """The code each `git rebase -x CMD` / `--exec CMD` runs."""
    if "rebase" not in un:
        return []
    out = []
    for k in range(un.index("rebase") + 1, len(un)):
        w = un[k]
        if w in GIT_EXEC_FLAGS and k + 1 < len(un):
            out.append(un[k + 1])
        elif w.startswith(GIT_EXEC_FLAGS[1] + "="):
            out.append(w.split("=", 1)[1])
        elif w.startswith(GIT_EXEC_FLAGS[0]) and len(w) > len(GIT_EXEC_FLAGS[0]) and not w.startswith("--"):
            out.append(w[len(GIT_EXEC_FLAGS[0]):])
    return out


def parallel_codes(s, words, raw, un):
    """What GNU parallel runs: its command template with `{}` (or an appended input) as PARALLEL_INPUT; with no
    template, every argument after `:::` is a command of its own."""
    j = 1
    while j < len(un) and un[j].startswith("-") and len(un[j]) > 1 and un[j] not in PARALLEL_ARGS:
        j += 2 if un[j] in PARALLEL_VALUE_FLAGS else 1
    k = next((k for k in range(j, len(un)) if un[k] in PARALLEL_ARGS), len(un))
    if k > j:
        template = s[words[j][0]:words[k - 1][1]]
        return [template.replace("{}", PARALLEL_INPUT) if "{}" in template else template + " " + PARALLEL_INPUT]
    return [w for w in un[k + 1:] if w not in PARALLEL_ARGS]


def process_substitutions(s):
    """The inner text of each `<( ... )` in s (to its matching parenthesis, or the end)."""
    out = []
    p = s.find(PROCESS_SUBST)
    while p >= 0:
        depth = 1
        q = p + len(PROCESS_SUBST)
        while q < len(s) and depth:
            depth += 1 if s[q] == "(" else (-1 if s[q] == ")" else 0)
            q += 1
        out.append(s[p + len(PROCESS_SUBST):q - 1 if depth == 0 else q])
        p = s.find(PROCESS_SUBST, q)
    return out


def decoded_base64(text):
    """text decoded as base64 to UTF-8 code, or None when it is not."""
    try:
        return base64.b64decode("".join(text.split()), validate=True).decode("utf-8")
    except (ValueError, binascii.Error, UnicodeDecodeError):
        return None


def scan_segment(seg, powershell, found):
    """Record what one segment holds into found."""
    s, words = segment_words(seg, powershell)
    if words is None:
        found.unreadable = True
        return
    if not words:
        return
    raw = [s[a:b] for a, b in words]
    un = [unquote(w, powershell) for w in raw]
    if NON_LITERAL.search(raw[0]):
        found.unreadable = True  # the command word itself is a variable or substitution
        return
    name = command_name(un[0])
    if name == "env":
        split = env_split_code(un)
        if split is not None:
            found.code(split, powershell)
            return
    if name in CODE_FLAG_RUNNERS:
        code = code_flag_value(un)
        if code is None and name == "flock":
            code = flock_command(s, words, raw, un)
        if code is not None:
            found.code(code, powershell)
        return
    if (name in POSIX_SHELLS or name in (".", "source")) and PROCESS_SUBST in s:
        found.consumer = True  # `bash <(printf 'rm ...')`: what the inner command prints is the program
        if not found.in_substitution:  # one level: a substitution inside one is left to the anywhere test (linear)
            found.in_substitution = True
            for inner in process_substitutions(s):
                scan_text(inner, powershell, found)
            found.in_substitution = False
        return
    if name in BASE64_TOOLS and any(w in BASE64_DECODE_FLAGS for w in un[1:]):
        found.base64 = True
        return
    if name == "git":
        for code in git_exec_codes(un):
            found.code(code, powershell)
        return
    if name == "parallel":
        for code in parallel_codes(s, words, raw, un):
            found.code(code, powershell)
        return
    if name in WRAPPERS:
        i = wrapper_end(name, un, 0)
        if i < len(un):
            found.code(s[words[i][0]:words_end(words, raw, i)], powershell)
        return
    args, stdin_redirected = without_redirects(un)
    if name in POSIX_SHELLS:
        program_on_stdin = posix_shell(args, found)
    elif name in PS_SHELLS:
        program_on_stdin = ps_shell(args, name, found)
    else:
        program_on_stdin = name in (".", "source") and len(args) > 1 and args[1] in STDIN_PATHS
    for lit in here_strings(s, words):
        if program_on_stdin:
            found.code(unquote(lit, powershell), name in PS_SHELLS)  # `bash <<< 'code'`: the code itself
        else:
            found.fed.append(Nested(unquote(lit, powershell), powershell))
    if program_on_stdin:
        if stdin_redirected:
            found.stdin_code.add(seg)
        else:
            found.consumer = True
    elif powershell and len(un) == 1 and raw[0][:1] in ("'", '"'):
        found.fed.append(Nested(un[0], True))  # a bare string, piped on: `'rm x' | iex`
    elif name in CMD_SHELLS:
        k = next((k for k in range(1, len(un)) if un[k].lower() in ("/c", "/k")), None)
        if k is not None and k + 1 < len(un):
            found.code(" ".join(un[k + 1:]), False)
    elif name == "eval" and not powershell:
        if len(un) > 1:
            found.code(" ".join(un[1:]), False, by_eval=True)
    elif name in PS_EVAL:
        args = [w for w in un[1:] if w.lower() not in ("-command", "-c")]
        if args:
            found.code(" ".join(args), True, by_eval=True)
        else:
            found.consumer = True
    elif name == "read":
        found.has_read = True
    elif name == "xargs":
        code = xargs_code(s, words, raw, un, 0)
        if code is not None:
            found.code(code, powershell)
    elif name == "find":
        for code in find_exec_codes(s, words, un):
            found.code(code, powershell)
    elif name in PRODUCERS:
        for w in un[1:]:
            if not w.startswith("-"):
                found.fed.append(Nested(decode_escapes(w), False))


def scan_text(text, powershell, found):
    """Record what one piece of code holds (each segment, and its heredoc bodies) into found."""
    if not text.strip():
        found.unreadable = True
        return
    bodies = []
    for seg in split_top_level(text, bodies, powershell=powershell):
        scan_segment(seg, powershell, found)
    for opener, body in bodies:
        s, words = segment_words(opener, powershell)
        name = command_name(s[words[0][0]:words[0][1]]) if words else ""
        if opener in found.stdin_code:
            found.code(body, name in PS_SHELLS)  # `bash <<'EOF'`: the body is the program
        elif name in HEREDOC_FEEDERS:
            found.fed.append(Nested(body, powershell))


def scan(cmd, powershell):
    """Scan(codes, opaque) for every piece of literal code nested in cmd, to MAX_DEPTH levels and BUDGET_CHARS."""
    codes = []
    opaque = False
    consumer = False
    has_read = False
    eval_unreadable = False
    decodes_base64 = False
    fed = []
    fed_taken = 0
    spent = 0
    work = [(Nested(cmd, powershell), False, 0)]
    while work:
        code, by_eval, depth = work.pop()
        found = Found()
        scan_text(code.text, code.powershell, found)
        if depth and found.unreadable:
            opaque = True
            eval_unreadable = eval_unreadable or by_eval
        has_read = has_read or found.has_read
        consumer = consumer or found.consumer or (has_read and eval_unreadable)  # a `read ... eval "$c"` loop
        opaque = opaque or consumer
        decodes_base64 = decodes_base64 or found.base64
        fed.extend(found.fed)
        inner = found.codes
        if not work and not inner and consumer and fed_taken < len(fed):
            inner = [(c, False) for c in fed[fed_taken:]]  # once all code is read: the literals a stdin reader runs
            if decodes_base64:  # `echo <b64> | base64 -d | bash`: the decoded literal is the program (item 3)
                inner += [(Nested(d, False), False) for d in map(decoded_base64, [c.text for c in fed[fed_taken:]])
                          if d is not None]
            fed_taken = len(fed)
        for nested, nested_by_eval in inner:
            spent += len(nested.text)
            if depth >= MAX_DEPTH or spent > BUDGET_CHARS or len(codes) >= MAX_CODES:
                opaque = True  # past the reach of this reader: only the anywhere test still sees it
                break
            codes.append(nested)
            work.append((nested, nested_by_eval, depth + 1))
    return Scan(codes, opaque)


@functools.lru_cache(maxsize=4)
def scan_cached(cmd, powershell):
    """scan, once per command: W2 and W3 both ask for it in one hook call."""
    return scan(cmd, powershell)


def commands(cmd, powershell):
    """[(text, powershell), ...]: the command itself, then every piece of literal code nested in it."""
    return [(cmd, powershell)] + [(c.text, c.powershell) for c in scan_cached(cmd, powershell).codes]
