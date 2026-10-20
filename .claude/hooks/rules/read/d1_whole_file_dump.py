"""D1c, D1s - read a long file in parts, never dump it whole (RULES.md sect. 36). Log-only: never in ENFORCE.

    evaluate_shell(event)  Bash/PowerShell -> [("D1c", detail)] when the command prints a whole long file back with
                           `cat`/`Get-Content`/`gc`/`type` (files totalling over CAT_LINES lines), [("D1s", detail)] for
                           `sed -n 'a,bp'` printing over SED_SPAN lines - with nothing after it that cuts the output.
                           Two ids so the user can enforce one arm and not the other (the replay says why).

Nothing is run: the command text is parsed, and each named file is counted (at most READ_CAP bytes). Any doubt
(a variable, an unreadable or missing file, an unbalanced quote) means no hit.
"""
import glob
import os
import re
import time

from hooklib.output import deny
from hooklib.paths import msys_to_windows
from hooklib.policy import ENFORCE, MODE
from hooklib.shell import mask_quotes, shell_tokens, split_top_level

CAT_LINES = 300  # a whole-file print over this many lines (user, 2026-10-19: "~300")
SED_SPAN = 200  # a `sed -n a,bp` range over this many lines (user, 2026-10-19: "~200")
READ_CAP = 256 * 1024  # most bytes read to count one file's lines; a file past it is certainly long
MAX_FILES = 40  # most path words in one call, and most files they expand to; past it the call is not judged
SKIP_CHARS = "$`%~"  # a word with any of these names a path only at run time

MSG = {
    "D1c": "Whole-file dump. Printing a long file in one go pays for every line on every later turn. Run "
           "`grep -n <pattern> <file>` first to find the part you need, then read a narrow range: the Read tool "
           "with offset and limit, or `sed -n 'a,bp' <file>` spanning 200 lines or fewer "
           "(user rule 2026-10-19, team_workflow.md, \"Keep agent runs short\").",
    "D1s": "Wide sed range. A `sed -n` printing more than 200 lines is a whole-file dump in two steps. Run "
           "`grep -n <pattern> <file>` first to find the part you need, then read a narrow range: the Read tool "
           "with offset and limit, or `sed -n 'a,bp' <file>` spanning 200 lines or fewer "
           "(user rule 2026-10-19, team_workflow.md, \"Keep agent runs short\").",
}

BASH_READERS = frozenset({"cat"})
PS_READERS = frozenset({"cat", "type", "gc", "get-content"})
# a pipe into one of these still returns the whole stream; into anything else (grep, head, wc, Select-Object, a
# file writer, a script) it is taken to cut or consume the output
PASS_THROUGH = frozenset({"cat", "tee", "less", "more", "sort", "nl", "tr", "out-string", "out-host", "write-output",
                          "get-content", "gc", "type"})
PS_CUT_FLAGS = ("totalcount", "head", "first", "tail", "last")  # -TotalCount, -Head, -First, -Tail, -Last (and prefixes)
PS_VALUE_FLAGS = frozenset({"encoding", "readcount", "delimiter", "filter", "include", "exclude", "stream", "credential",
                            "totalcount", "head", "tail", "first", "last"})
DRIVE_PATH = re.compile(r"^[A-Za-z]:[\\/]")
DRIVE_RELATIVE = re.compile(r"^[A-Za-z]:(?![\\/])")
FD_REDIRECT = re.compile(r"\d*>&\d*|&>>?")  # 2>&1, >&2, &>f: the & is part of a redirect, not a command separator
SED_RANGE = re.compile(r"(?<![\w$])(\d+)\s*,\s*(\d+|\$)\s*p(?![\w])")
REDIRECT_QUIET = re.compile(r"\d*>&\d+|\d?>+\s*(?:/dev/null|nul\b)")  # 2>&1, 2>/dev/null: the output still returns
REDIRECT_OUT = re.compile(r"(?<![\d&<])>")  # any other `>` sends the output to a file


def count_lines(path):
    """The line count of a readable regular file (at most READ_CAP bytes read), else None."""
    try:
        if not os.path.isfile(path):
            return None
        with open(path, "rb") as fh:
            data = fh.read(READ_CAP)
    except OSError:
        return None
    n = data.count(b"\n")
    if data and not data.endswith(b"\n"):
        n += 1
    return n


def head_word(seg):
    """The lower-case command word of a segment, quotes and a leading `&` dropped."""
    m = re.match(r"\s*&?\s*['\"]?([^\s'\"|;]+)", seg)
    return m.group(1).lower() if m else ""


def segments(cmd, powershell):
    """[(segment, piped_to_next_segment)] for every top-level segment of cmd; a segment whose position cannot be
    found is marked piped, which exempts it (fail open)."""
    out = []
    pos = 0
    masked = FD_REDIRECT.sub(lambda m: m.group(0).replace("&", "_"), cmd)  # same length: positions still match cmd
    for seg in split_top_level(masked, powershell=powershell):
        at = masked.find(seg, pos)
        if at < 0:
            out.append((seg, True))
            continue
        end = at + len(seg)
        rest = cmd[end:end + 4].lstrip()
        out.append((cmd[at:end], rest.startswith("|") and not rest.startswith("||")))
        pos = end
    return out


def returns_whole(segs, i):
    """Whether segment i's output reaches the tool result uncut: not piped, or piped only through pass-through filters."""
    j = i
    while segs[j][1]:
        j += 1
        if j >= len(segs) or head_word(segs[j][0]) not in PASS_THROUGH:
            return False
    return True


def resolve(word, base):
    """The absolute path word names, or None when it cannot be known without running the shell."""
    if not word or any(c in word for c in SKIP_CHARS):
        return None
    if word.startswith(("\\\\", "//")):
        return None  # UNC and \.\ device paths: opening one can stall on the network far past the hook timeout
    p = msys_to_windows(word) if word.startswith("/") else word
    if DRIVE_PATH.match(p):
        return os.path.normpath(p)
    if p.startswith(("/", "\\")) or DRIVE_RELATIVE.match(p) or not base:
        return None  # rooted without a drive, `C:name`, or relative with no known base
    return os.path.normpath(os.path.join(base, p))


def expand(path):
    """The files a path word stands for (a glob is expanded, capped)."""
    if any(c in path for c in "*?["):
        return sorted(glob.glob(path))[:MAX_FILES]
    return [path]


def ps_reader_files(toks):
    """The path words of a Get-Content-style call, or None when it carries a cutting flag (-TotalCount, -Tail, ...)."""
    files = []
    i = 1
    while i < len(toks):
        t = toks[i]
        if t.startswith("-") and len(t) > 1:
            name = t[1:].split(":")[0].lower()
            if name and any(f.startswith(name) for f in PS_CUT_FLAGS):
                return None
            if name and ("path".startswith(name) or "literalpath".startswith(name)):
                if ":" in t:
                    files.append(t.split(":", 1)[1])
                elif i + 1 < len(toks):
                    files.append(toks[i + 1])
                    i += 1
            elif name in PS_VALUE_FLAGS or (name and any(v.startswith(name) for v in PS_VALUE_FLAGS)):
                i += 1
        else:
            files.append(t)
        i += 1
    return files


def sed_parts(toks):
    """(script text, files) of a `sed -n` call, or None when it is not a quiet sed."""
    quiet = False
    scripts = []
    files = []
    i = 1
    while i < len(toks):
        t = toks[i]
        if t in ("-n", "--quiet", "--silent"):
            quiet = True
        elif t in ("-e", "--expression") and i + 1 < len(toks):
            scripts.append(toks[i + 1])
            i += 1
        elif t.startswith("-") and len(t) > 1 and not t.startswith("--"):
            if "n" in t[1:] and not any(c in t for c in "ef"):
                quiet = True
        elif not t.startswith("-"):
            if not scripts and not files:
                scripts.append(t)
            else:
                files.append(t)
        i += 1
    return (" ; ".join(scripts), files) if quiet and scripts else None


def total_lines(words, base, counter):
    """(lines over all the files, number of files) for the path words, or None if any file cannot be counted."""
    total = 0
    n = 0
    if len(words) > MAX_FILES:
        return None
    for w in words:
        p = resolve(w, base)
        if p is None:
            return None
        for f in expand(p):
            c = counter(f)
            if c is None:
                return None
            total += c
            n += 1
            if n > MAX_FILES:
                return None
    return (total, n) if n else None


def sends_to_file(masked):
    """Whether an unquoted `>` redirects this segment's output to a file."""
    return bool(REDIRECT_OUT.search(REDIRECT_QUIET.sub("", masked)))


def dump_hits(cmd, cwd, powershell, counter=count_lines):
    """[detail, ...] for every whole-file dump in cmd over its threshold. `counter(path)` gives a file's line count or None."""
    return [detail for kind, n, detail in dump_measures(cmd, cwd, powershell, counter)
            if n > (SED_SPAN if kind == "sed" else CAT_LINES)]


def dump_measures(cmd, cwd, powershell, counter=count_lines):
    """[(kind, lines, detail), ...] for every uncut dump segment in cmd, whatever its length: kind is "cat" or "sed",
    lines the lines the segment prints (the replay sweeps thresholds over these)."""
    hits = []
    base = cwd or os.environ.get("CLAUDE_PROJECT_DIR") or ""
    segs = segments(cmd, powershell)
    for i, (seg, _piped) in enumerate(segs):
        head = head_word(seg)
        masked = mask_quotes(seg)
        if head in ("cd", "set-location", "pushd", "sl"):
            toks = shell_tokens(seg, powershell=powershell) or []
            target = [t for t in toks[1:] if not t.startswith("-")]
            base = resolve(target[0], base) if target else None
            continue
        reader = head in (PS_READERS if powershell else BASH_READERS)
        if not (reader or head == "sed"):
            continue
        if "<<" in masked or sends_to_file(masked) or not returns_whole(segs, i):
            continue
        toks = shell_tokens(seg, powershell=powershell)
        if not toks or len(toks) < 2:
            continue
        if reader:
            if powershell:
                words = ps_reader_files(toks)
            else:
                words = [t for t in toks[1:] if not t.startswith("-") and not t.startswith("<")]
            if not words:
                continue
            got = total_lines(words, base, counter)
            if got:
                hits.append(("cat", got[0], "%s %s (%d lines)" % (head, " ".join(words)[:100], got[0])))
        else:
            parts = sed_parts(toks)
            if not parts or not parts[1]:
                continue
            script, words = parts
            ranges = SED_RANGE.findall(script)
            if not ranges:
                continue
            got = total_lines(words, base, counter)
            if not got:
                continue
            span = 0
            for a, b in ranges:
                lo = int(a)
                hi = got[0] if b == "$" else min(int(b), got[0])
                span += max(0, hi - lo + 1)
            hits.append(("sed", span, "sed -n %s %s (%d lines printed)" % (script[:40], " ".join(words)[:80], span)))
    return hits


def evaluate_shell(event, counter=count_lines):
    """[("D1c" | "D1s", detail)] for each whole-file dump in a Bash/PowerShell command, else []."""
    tool = event.get("tool_name") or ""
    if tool not in ("Bash", "PowerShell"):
        return []
    cmd = (event.get("tool_input") or {}).get("command") or ""
    if not cmd or not re.search(r"\b(?:cat|sed|type|gc|get-content)\b", cmd, re.I):
        return []
    return [("D1s" if d.startswith("sed") else "D1c", d)
            for d in dump_hits(cmd, event.get("cwd"), tool == "PowerShell", counter)]


def log_rows(event, tool_hits, shell_hits, ms):
    ts = time.strftime("%Y-%m-%dT%H:%M:%S%z")
    return [{
        "ts": ts, "mode": "enforce" if rid in ENFORCE else MODE, "rule": rid,
        "tool": event.get("tool_name"), "file": None, "whole": None, "n": 1,
        "lines": [], "sample": [detail],
        "session": event.get("session_id"), "agent": event.get("agent_id"),
        "ms": ms, "msg": MSG.get(rid, ""),
    } for rid, detail in shell_hits]


def decide(event, tool_hits, shell_hits, enforce=None):
    """The PreToolUse deny once "D1c" / "D1s" is enforced, or None. Never in the real ENFORCE."""
    enforce = ENFORCE if enforce is None else enforce
    reasons = ["%s: %s - %s" % (rid, detail, MSG.get(rid, "")) for rid, detail in shell_hits if rid in enforce]
    return deny(" | ".join(reasons)) if reasons else None


HOOKS_DIR = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BIG = os.path.join(HOOKS_DIR, "RULES.md")  # a real long file, to prove the real counter
SMALL = os.path.join(HOOKS_DIR, "shell_guard.py")  # a real short one

FAKE_LINES = {"C:\\r\\big.cpp": 812, "C:\\r\\big2.cpp": 500, "C:\\r\\small.cpp": 120, "C:\\r\\edge.cpp": 300,
              "C:\\r\\over.cpp": 301}
# (tool, command, must fire), fake line counts, cwd C:\r
CASES = [
    ("Bash", "cat big.cpp", True),
    ("Bash", "cat -n big.cpp", True),
    ("Bash", "cat /c/r/big.cpp", True),
    ("Bash", "cat small.cpp big.cpp", True),
    ("Bash", "cat small.cpp small.cpp edge.cpp", True),  # 540 together
    ("Bash", "cat over.cpp", True),
    ("Bash", "cat big.cpp | cat", True),
    ("Bash", "cat big.cpp 2>/dev/null", True),
    ("Bash", "cat big.cpp 2>&1", True),
    ("Bash", "cd /c/r && cat big.cpp", True),
    ("Bash", "echo a; cat big.cpp; echo b", True),
    ("Bash", "sed -n '1,500p' big.cpp", True),
    ("Bash", "sed -n '10,400p' big.cpp", True),
    ("Bash", "sed -n -e '1,150p' -e '300,450p' big.cpp", True),  # 301 printed together
    ("Bash", "sed -n '1,$p' big.cpp", True),
    ("Bash", "sed -n 5,300p big.cpp", True),
    ("PowerShell", "Get-Content big.cpp", True),
    ("PowerShell", "gc big.cpp", True),
    ("PowerShell", "Get-Content -Path big.cpp -Raw", True),
    ("PowerShell", "Get-Content -Encoding utf8 big.cpp", True),
    ("PowerShell", "type big.cpp", True),
    ("PowerShell", "cat big.cpp", True),
    ("PowerShell", "Get-Content C:\\r\\big.cpp | Out-String", True),
    ("Bash", "cat small.cpp", False),
    ("Bash", "cat edge.cpp", False),  # exactly 300
    ("Bash", "cat small.cpp small.cpp", False),
    ("Bash", "cat missing.cpp", False),
    ("Bash", "cat big.cpp | grep foo", False),
    ("Bash", "cat big.cpp | head -50", False),
    ("Bash", "cat big.cpp | tail -n 20", False),
    ("Bash", "cat big.cpp | wc -l", False),
    ("Bash", "cat big.cpp | sed -n '1,40p'", False),
    ("Bash", "cat big.cpp | cat | grep x", False),
    ("Bash", "cat big.cpp > copy.cpp", False),
    ("Bash", "cat big.cpp big2.cpp >> all.cpp", False),
    ("Bash", "cat <<EOF\nline\nEOF", False),
    ("Bash", "cat > note.md <<'EOF'\nbig.cpp\nEOF", False),
    ("Bash", "cat >> note.md <<EOF\nx\nEOF", False),
    ("Bash", "cat - ", False),
    ("Bash", "cat", False),
    ("Bash", "cat $f", False),
    ("Bash", "cat \"$DIR/big.cpp\"", False),
    ("Bash", "x=$(cat big.cpp)", False),
    ("Bash", "git show HEAD:big.cpp | cat", False),
    ("Bash", "cat 'unbalanced big.cpp", False),
    ("Bash", "echo cat big.cpp", False),
    ("Bash", "grep -n foo big.cpp", False),
    ("Bash", "sed -n '10,60p' big.cpp", False),
    ("Bash", "sed -n '10,210p' big.cpp", True),  # 201 lines, over
    ("Bash", "sed -n '10,209p' big.cpp", False),  # exactly 200
    ("Bash", "sed -n '1,500p' small.cpp", False),  # clamped to the file: 120
    ("Bash", "sed -n '1,500p' missing.cpp", False),
    ("Bash", "sed -n '1,500p'", False),  # stdin, no file
    ("Bash", "sed -n '1,500p' big.cpp | grep x", False),
    ("Bash", "sed -i 's/a/b/' big.cpp", False),
    ("Bash", "sed 's/a/b/' big.cpp", False),
    ("Bash", "sed -n '/foo/p' big.cpp", False),
    ("PowerShell", "Get-Content big.cpp -TotalCount 50", False),
    ("PowerShell", "Get-Content big.cpp -Tail 40", False),
    ("PowerShell", "Get-Content big.cpp | Select-Object -First 50", False),
    ("PowerShell", "Get-Content big.cpp | Select-String foo", False),
    ("PowerShell", "Get-Content big.cpp | Measure-Object -Line", False),
    ("PowerShell", "Get-Content big.cpp | Set-Content copy.cpp", False),
    ("PowerShell", "(Get-Content big.cpp)[0..40]", False),
    ("PowerShell", "Get-Content small.cpp", False),
    ("PowerShell", "Get-Content missing.cpp", False),
    ("PowerShell", "Get-Content $path", False),
    ("PowerShell", "Get-Content big.cpp > out.txt", False),
    ("PowerShell", "type small.cpp", False),
    ("Write", "cat big.cpp", False),
    ("Bash", "cat big.cpp 2>&1 | head", False),
    ("Bash", "cat big.cpp 2>&1 | grep x", False),
    ("Bash", "cat big.cpp 2>&1 | wc -l", False),
    ("Bash", "cat big.cpp 2>&1 | tail -3", False),
    ("Bash", "sed -n 1,400p big.cpp 2>&1 | head", False),
    ("Bash", "cat big.cpp &>/dev/null", False),
    ("Bash", "cat big.cpp &> out.txt", False),
    ("Bash", "cat big.cpp 2>&1 && echo ok", True),  # the & of 2>&1 is not a separator; the && still is
    ("PowerShell", "Get-Content big.cpp 2>&1 | Select-Object -First 5", False),
]
UNC_COMMANDS = ["cat //10.255.255.1/share/x", "cat \\\\10.255.255.1\\share\\x", "cat //./pipe/x",
                "cat //?/C:/r/big.cpp", "cat /etc/passwd", "cat C:big.cpp", "sed -n '1,500p' //host/share/x", "cat //host/share/x big.cpp"]
MANY_FILES = "cat " + " ".join("f%d.cpp" % i for i in range(MAX_FILES + 1))


def run_self_test():
    """(case count, [failure, ...]) for D1."""
    failures = []
    for rid in ("D1c", "D1s"):
        if rid not in MSG:
            failures.append("%s has no message" % rid)
            continue
        for needle in ("grep -n", "offset", "200"):
            if needle not in MSG[rid]:
                failures.append("%s message lacks %r" % (rid, needle))
        if rid in ENFORCE:
            failures.append("%s must stay log-only" % rid)

    def cnt(path):
        return FAKE_LINES.get(path)
    for tool, cmd, want in CASES:
        ev = {"tool_name": tool, "cwd": "C:\\r", "tool_input": {"command": cmd}}
        found = evaluate_shell(ev, counter=cnt)
        got = bool(found)
        if got and cmd.startswith("sed") and [rid for rid, _d in found] != ["D1s"]:
            failures.append("D1 wrong arm id for %r: %r" % (cmd[:50], [r for r, _d in found]))
        if got and cmd.startswith(("cat", "type", "gc", "Get-Content")) and "sed" not in cmd and any(rid != "D1c" for rid, _d in found):
            failures.append("D1 wrong arm id for %r: %r" % (cmd[:50], [r for r, _d in found]))
        if got != want:
            failures.append("D1 must %s: tool=%s cmd=%r" % ("fire" if want else "not fire", tool, cmd[:70]))
    # the real counter on real files, and a missing one
    real = [("cat " + BIG, True), ("cat " + SMALL, False), ("cat " + BIG + "_nope", False),
            ("sed -n '1,400p' " + BIG, True), ("sed -n '1,100p' " + BIG, False)]
    for cmd, want in real:
        ev = {"tool_name": "Bash", "cwd": HOOKS_DIR, "tool_input": {"command": cmd.replace("\\", "/")}}
        if bool(evaluate_shell(ev)) != want:
            failures.append("D1 real-file case wrong: %r (want %s)" % (cmd[-40:], want))
    # a UNC, device or rootless path is never opened (a dead share stalls a read for tens of seconds)
    opened = []

    def spy(path):
        opened.append(path)
        return 999
    for cmd in UNC_COMMANDS:
        if dump_hits(cmd, "C:\\r", False, counter=spy) or dump_hits(cmd.replace("cat ", "Get-Content "), "C:\\r", True, counter=spy):
            failures.append("D1 judged a path it must not open: %r" % cmd)
    if opened:
        failures.append("D1 opened a UNC or rootless path: %r" % opened[:3])
    if dump_hits(MANY_FILES, "C:\\r", False, counter=spy):
        failures.append("D1 judged a call with more than MAX_FILES path words")
    # a word that names no path until run time is skipped, never guessed
    if dump_hits("cat ${DIR}/a.txt", "C:\\r", False, counter=lambda p: 999):
        failures.append("D1 fired on an unresolved variable")
    # the deny exists only when an arm is enforced, and never otherwise; each arm is enforced on its own
    ev = {"tool_name": "Bash", "cwd": "C:\\r", "tool_input": {"command": "cat big.cpp; sed -n '1,500p' big.cpp"}}
    hits = evaluate_shell(ev, counter=cnt)
    if sorted(r for r, _d in hits) != ["D1c", "D1s"]:
        failures.append("D1 arms wrong for a cat and a sed: %r" % (hits,))
    if decide(ev, [], hits) is not None:
        failures.append("D1 denied while log-only")
    only_c = decide(ev, [], hits, enforce=frozenset({"D1c"}))
    only_s = decide(ev, [], hits, enforce=frozenset({"D1s"}))
    reason_c = ((only_c or {}).get("hookSpecificOutput") or {}).get("permissionDecisionReason", "")
    reason_s = ((only_s or {}).get("hookSpecificOutput") or {}).get("permissionDecisionReason", "")
    if "D1c" not in reason_c or "D1s" in reason_c or "D1s" not in reason_s or "D1c" in reason_s:
        failures.append("D1 arms are not enforced independently")
    rows = log_rows(ev, [], hits, 1)
    if len(rows) != 2 or any(r["mode"] != MODE for r in rows):
        failures.append("D1 log rows are not log-only")
    # speed: a 500-segment command is parsed in well under a second
    t0 = time.perf_counter()
    dump_hits("cat a.txt | grep x; " * 500, "C:\\r", False, counter=cnt)
    if time.perf_counter() - t0 > 2.0:
        failures.append("D1 parse is slow")
    return len(CASES) + len(UNC_COMMANDS) + len(real) + 10, failures
