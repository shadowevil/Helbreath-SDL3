"""W2 - delete by fully qualified path only (RULES.md sect. 24). In ENFORCE (the user's call,
2026-09-28).

    evaluate_shell(event)  Bash/PowerShell -> [("W2", (segment, verb, target, reason)), ...]

split_top_level splits on a bare newline too and swallows heredoc bodies whole, so a delete on its
own line, or one glommed onto a following command by an editor's line breaks, is still seen on its
own; a heredoc body's text is never scanned as commands, while the rest of the opener's line and
everything after the terminator are. shell_tokens drops a leading compound keyword (`do`, `then`,
`else`, `if`, `while`, `!`, `time`, `(`), so a loop or `if` body's delete is read like a top-level
one (W2 hotfix, 2026-09-29). Literal shell code nested in a command (`eval '...'`, `bash -c '...'`, a
literal piped into a shell, ...: hooklib.nested) is judged the same way (round 4); when nested code cannot be
read, or a delete segment does not tokenize, a delete verb with a non-literal target anywhere in the text fires.
Not covered: a delete inside `python -c "..."` (os.remove, shutil.rmtree), which is not shell code; see RULES.md.

A target written in single quotes is literal (Bash and PowerShell alike): a `$` or backtick inside it is a
plain character, not a variable (HB-0172). The single-quoted value of a PowerShell -LiteralPath also never
globs, so a wildcard in it is a plain character too; every other rule still applies to it.
A `'...'` word is not trusted where shlex and the shell can read the quotes differently (an escaped double
quote, a PowerShell smart quote, a colon value that is not one quoted string): see hooklib.shell.single_quotes_trusted.

Raw target extraction (delete_verb_targets_q, with delete_verb_targets for W3) lives in hooklib.shell, shared with W3 (a delete is a
write to the filesystem too, and W3 judges where it lands)."""
import base64
import bisect
import json
import re
import time

from hooklib.fixtures import FQP, FQW
from hooklib.nested import command_name, commands, scan_cached
from hooklib.output import deny, excerpt
from hooklib.policy import ENFORCE, MODE
from hooklib.shell import (VAR_OR_SUBST, delete_verb_targets, delete_verb_targets_q, prepared_text, quotes_in_step,
                          shell_tokens, single_quotes_trusted, split_top_level, strip_comment)

MSG = {
    "W2": "Delete with a non-static-resolvable target (user rule 2026-09-28, environment.md sect. 1: "
          "\"fully qualified paths not static-unresolvable targets\"). Rewrite the target as a literal "
          "absolute path (C:\\... , \\\\server\\... , or /c/...) naming every directory - never a "
          "relative path, $variable, ${...}, $env:, %VAR%, ~, $(...) or backtick substitution (a '...' "
          "single-quoted target is literal, so a $ inside it is fine), a delete "
          "fed by a pipe, or a delete with no path at all. A wildcard (* ? [...]) is fine only in the "
          "final file-name segment of an otherwise literal path, and never together with a recursive "
          "flag (-r, -rf, -Recurse, /s) or on rmdir/rd, which always resolve to directories.",
}

# "wildcards are allowed, but only for files. Directories and paths up to the file need to be fully
# qualified" (user, 2026-09-28, environment.md sect. 1). A wildcard is fine ONLY in the final,
# file-name segment of an otherwise literal absolute path - never in a directory segment, and never
# together with a recursive flag or on rmdir/rd (either could sweep whole directories).
RMDIR_VERBS = {"rmdir", "rd"}
TILDE_HOME = re.compile(r"^~[A-Za-z0-9_.\-]*([\\/].*)?$")  # a LEADING ~ only, not e.g. SHADOW~1
PERCENT_VAR = re.compile(r"%[A-Za-z_]\w*%")
WILDCARD = re.compile(r"[*?\[\]]")
WIN_ABS = re.compile(r"^[A-Za-z]:[\\/]")
# the anywhere test for code this parser cannot read (round 4): a delete verb as a word of its own (after a blank,
# an operator, a `/` or a literal `\n` / `\0` / `\t` escape), a non-literal word, and what ends a command between them
OPAQUE_VERB = re.compile(r"(?:(?<![\w.-])|(?<=\\[n0t]))(?:rm|rmdir|del|erase|rd|remove-item|ri)(?![\w.-])", re.I)
NON_LITERAL_TARGET = re.compile(r"\$[\w{(@*#?!-]|`|%\w+%")
OPAQUE_SEPARATOR = re.compile(r"[;&|\n]|\\[n0]")
FIRST_WORD = re.compile(r"\s*([^\s'\"]+)")
INTERPRETERS = frozenset({"python", "python3", "py", "node", "perl", "ruby", "php"})  # their -c / -e code is not shell


def bad_delete_target(verb, is_recursive, path, single_quoted=False, literal_path=False):
    """Why `path` is not a safe, fully-qualified delete target for this `verb`, or None if it is fine.
    `single_quoted`: the word was wrapped in single quotes, so nothing in it expands. `literal_path`: it was the
    single-quoted value of a PowerShell -LiteralPath, which does not glob either."""
    if not path:
        return "an empty target"
    if VAR_OR_SUBST.search(path) and not single_quoted:
        return "a variable or command substitution"
    if PERCENT_VAR.search(path):
        return "a %VAR% reference"
    if TILDE_HOME.match(path):
        return "a ~ home-dir reference"
    if WILDCARD.search(path) and not literal_path:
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


def opaque_delete(cmd):
    """The first delete verb in cmd's raw text followed, before the next `;` `&` `|`, line break or literal `\\n` /
    `\\0`, by a non-literal word, as text; or None. Linear: each verb is matched to the next separator and the
    next non-literal by bisection."""
    seps = [m.start() for m in OPAQUE_SEPARATOR.finditer(cmd)]
    subs = [m.start() for m in NON_LITERAL_TARGET.finditer(cmd)]
    if not subs:
        return None
    for m in OPAQUE_VERB.finditer(cmd):
        k = bisect.bisect_left(seps, m.end())
        stop = seps[k] if k < len(seps) else len(cmd)
        k = bisect.bisect_left(subs, m.end())
        if k < len(subs) and subs[k] < stop:
            return cmd[m.start():stop]
    return None


def find_delete_hits(cmd, powershell=False):
    """[(segment, verb, target, reason), ...] for every unsafe (W2) delete in this command string and in every
    piece of literal shell code nested in it (hooklib.nested: `eval '...'`, `bash -c '...'`, a literal piped into
    a shell, ...). When some nested code cannot be read (`eval "$c"`, `bash -c "$cmd"`, a shell reading a pipe)
    and nothing else fired, a delete verb with a non-literal target anywhere in the raw text fires (round 4)."""
    out = []
    for text, ps in commands(cmd, powershell):
        out.extend(command_hits(text, ps))
    if not out and scan_cached(cmd, powershell).opaque:
        found = opaque_delete(cmd)
        if found is not None:
            out.append((found.strip(), "(nested)", None, "a delete inside shell code this parser cannot read"))
    return out


def command_hits(cmd, powershell=False):
    """[(segment, verb, target, reason), ...] for every unsafe (W2) delete in this one command string.
    target is None for a `find -delete` / `find -exec rm`, or a delete with no explicit path
    (pipe-fed, or none given at all). `powershell` (from the event's own tool_name) gates whether a
    comma in a target is a PowerShell array separator or a literal Bash filename character."""
    out = []
    for seg in split_top_level(cmd):
        toks = shell_tokens(seg, powershell)
        if toks is None:
            head = FIRST_WORD.match(prepared_text(seg, powershell))
            if head and command_name(head.group(1)) in INTERPRETERS:
                continue  # `python -c "..."`: its program is not shell code
            found = opaque_delete(seg)  # quotes this parser cannot pair (HB-0373 item 2): the anywhere test
            if found is not None:
                out.append((seg.strip(), "(unreadable)", None, "a delete in a segment this parser cannot tokenize"))
            continue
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
        d = delete_verb_targets_q(seg, powershell)
        if d is None:
            continue
        verb, targets, is_recursive = d
        if not targets:
            out.append((seg.strip(), verb, None, "no explicit path (possibly pipe-fed)"))
            continue
        for t in targets:
            why = bad_delete_target(head_l, is_recursive, t.text, t.single_quoted, t.literal_path)
            if why:
                out.append((seg.strip(), verb, t.text, why))
    return out


def evaluate_shell(event):
    """[("W2", (segment, verb, target, reason)), ...] for a Bash/PowerShell event."""
    hits = []
    if (event.get("tool_name") or "") in ("Bash", "PowerShell"):
        cmd = (event.get("tool_input") or {}).get("command") or ""
        if cmd:
            powershell = (event.get("tool_name") or "") == "PowerShell"
            for seg, verb, target, reason in find_delete_hits(cmd, powershell):
                hits.append(("W2", (seg, verb, target, reason)))
    return hits


def log_rows(event, tool_hits, shell_hits, ms):
    ts = time.strftime("%Y-%m-%dT%H:%M:%S%z")
    rows = []
    for rid, detail in shell_hits:
        seg, verb, target, reason = detail
        rows.append({
            "ts": ts, "mode": "enforce" if rid in ENFORCE else MODE, "rule": rid,
            "tool": event.get("tool_name"), "file": None, "whole": None, "n": 1,
            "lines": [], "sample": [excerpt("%s -> %s: %s" % (verb, target or "(no path)", reason))],
            "session": event.get("session_id"), "agent": event.get("agent_id"),
            "ms": ms, "msg": MSG.get(rid, ""),
        })
    return rows


def decide(event, tool_hits, shell_hits, enforce=None):
    """The PreToolUse deny for the W2 hits once "W2" is enforced, or None."""
    enforce = ENFORCE if enforce is None else enforce
    reasons = []
    for rid, detail in shell_hits:
        if rid not in enforce:
            continue
        seg, _verb, target, reason = detail
        where = target or "(no explicit path)"
        reasons.append("W2: `%s` -> %s: %s - %s" % (excerpt(seg), where, reason, MSG.get(rid, "")))
    return deny(" | ".join(reasons)) if reasons else None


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
    # W2 hotfix, 2026-09-29: the live bypass - a loop body's `do rm ...` segment began with `do`, so
    # its rm was never read as a delete. The exact observed command first, then its parts.
    ("cd " + FQP + "/working && cat > " + FQP + "/working/.claude-working/test/shot.py <<'EOF'\n"
     "import os\nos.remove(p)\nEOF\npython " + FQP + "/working/.claude-working/test/shot.py\n"
     "for f in a b c; do rm -f " + FQP + "/build/screenshots/$f.png; done", True),
    ("cat > x.py <<'EOF'\nprint(1)\nEOF\nrm -f $X/a.png", True),                # heredoc, then a delete
    ("cat <<-EOF > x.txt\n\tbody\n\tEOF\nrm -rf $TMPDIR/x", True),              # <<- (tab-stripped end)
    ("python - <<EOF\nprint(1)\nEOF\nrm -rf build", True),                      # unquoted <<EOF
    ("for f in a b; do rm -f " + FQP + "/build/$f.png; done", True),            # loop body
    ("while read f; do rm -f \"$f\"; done < list.txt", True),                   # while-loop body
    ("if true; then rm -rf build; else rm -rf out; fi", True),                  # then / else bodies
    ("if rm -f build/x; then :; fi", True),                                     # an if condition
    ("! rm -rf $X", True),                                                      # negated pipeline
    ("time rm -rf build", True),                                                # time prefix
    ("time -p rm -rf build", True),                                             # time -p prefix
    ("(rm -rf $X)", True),                                                      # subshell
    ("cat > f.py <<'EOF' && rm -rf $X\nprint(1)\nEOF", True),                   # rest of the opener's line
    ("cat <<'EOF' | python - ; rm -rf $X\nprint(1)\nEOF", True),                # same, after a pipe
    ('grep -n "<<EOF" f.txt\nrm -rf $X', True),                                 # a quoted << is no heredoc
    ("cat <<< hello\nrm -rf $X", True),                                         # nor a <<< here-string
    ("echo $((1<<3))\nrm -rf $X", True),                                        # nor an arithmetic shift
    ("echo hi # see <<EOF\nrm -rf $X", True),                                   # nor one in a comment
    ("cat <<END-X\nbody\nEND-X\nrm -rf $X", True),                              # a delimiter with a dash
    ("cat <<A <<B\na\nA\nb\nB\nrm -rf $X", True),                               # two heredocs, then a delete
    ("cat > " + FQP + "/working/x.sh <<'EOF'\nrm -rf $TMP/*\nfor f in *; do rm $f; done\nEOF",
     False),                                                                    # rm only in the body
    ("cat > x.py <<'EOF'\nimport os\nos.remove(p)\nEOF\nrm -f " + FQP + "/working/x.py", False),  # literal after
    ("cat <<-EOF\n\trm -rf build\n\tEOF", False),                               # <<- body
    ("cat <<EOF\nrm -rf $HOME\nEOF", False),                                    # unquoted <<EOF body
    ("cat <<A <<B\nrm a\nA\nrm b\nB", False),                                   # both bodies are data
    ("cat <<EOF\n  EOF\nrm -rf build\nEOF", False),                             # "  EOF" does not end <<EOF
    ("for f in a b; do rm -f " + FQP + "/build/x.png; done", False),            # literal loop-body delete
    ("echo do rm -rf build", False),                                            # keywords only as arguments
    ("if true; then git rm -f a.txt; fi", False),                               # git rm stays exempt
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

# HB-0172: a single-quoted word is literal in Bash (tested with powershell=False) - a `$` or backtick in it is a
# plain character - while a double-quoted word, an unquoted word and a quote that does not wrap the whole word
# still expand, and every other rule (relative, ~, %VAR%, wildcard) still applies to a single-quoted target.
SINGLE_QUOTE_CASES = [
    ("rm -f '" + FQP + "/data$d.db'", False),                           # `$` in single quotes: literal
    ("rm -f '" + FQP + "/data`x`.db'", False),                          # backtick in single quotes: literal
    ("rm -f '" + FQP + "/${x}/f.db'", False),                           # ${...} in single quotes: literal
    ("rm -f '" + FQP + "/$(pwd)/f.db'", False),                         # $(...) in single quotes: literal
    ("rm -f '" + FQP + "/a$x' '" + FQP + "/b$y'", False),               # several single-quoted targets
    ("rm -rf '" + FQP + "/build/$tmp'", False),                         # literal, recursive, no wildcard
    ("rm -f \"" + FQP + "/data$d.db\"", True),                          # double quotes still expand
    ("rm -f \"" + FQP + "/data`x`.db\"", True),                         # ... and so does a backtick in them
    ("rm -f " + FQP + "/data$d.db", True),                              # unquoted still expands
    ("rm -f '" + FQP + "/a'$X", True),                                  # a variable glued after the quote
    ("rm -f $X'" + FQP + "/a'", True),                                  # a variable glued before it
    ("rm -f '" + FQP + "/a' \"$d\"", True),                             # a double-quoted second word
    ("rm -f '$HOME/x'", True),                                          # literal, but a relative path
    ("rm -rf '" + FQP + "/probe/*'", True),                             # single quotes do not stop a wildcard + -r
    ("rm -f '" + FQP + "/pr*be/x.db'", True),                           # ... nor one in a directory segment
    ("rm -f '~/x'", True),                                              # ... nor a ~
    ("rm -f '%TEMP%\\x'", True),                                        # ... nor a %VAR%
    # review, 2026-10-06 (repro 2): `\"` inside "..." is a bash escape that shlex does not know, so shlex reads
    # `'.../$d'` as single-quoted while bash is still inside the double quotes and expands $d
    ("rm -rf \"" + FQP + "/a\\\" '" + FQP + "/$d' " + FQP + "/b\\\"\"", True),
    ("rm -f \"" + FQP + "/a\\\" '" + FQP + "/x$d'", True),              # the same, the string never closes cleanly
    ("echo \\\"x\\\"; rm -f '" + FQP + "/data$d.db'", False),           # `\"` in ANOTHER segment: still literal
    # review round 2, 2026-10-06: inside ANSI-C `$'...'` a `\'` is an escape, so bash reads the `'` after the space as
    # the string's end and `$d` as bare (it expands); shlex ends the string at the `\'` and sees `'.../$d'` as a word
    ("rm /c/x/$'a\\' '/c/x/$d' /z'", True),                              # the reviewer's repros, verbatim
    ("rm -rf /c/x/$'q\\' '/c/x/$d' /q'", True),
    ("rm " + FQP + "/$'a\\' '" + FQP + "/$d' /z'", True),               # the same under the project root
    ("rm -rf " + FQP + "/$'q\\' '" + FQP + "/$d' /q'", True),
    # the same desync without an escape: both shells open a string in the MIDDLE of a word, shlex only at its start
    ("rm " + FQP + "/\"a '" + FQP + "/$d' /z\"", True),                  # a glued double quote
    ("rm " + FQP + "/$\"a '" + FQP + "/$d' /z\"", True),                 # a glued $"..." string
    ("rm -f '/c/x/data$d.db'", False),                                   # an ordinary single-quoted delete
    ("rm -f \"" + FQP + "/ok.db\" '" + FQP + "/data$d.db'", False),     # a double-quoted word, then a single-quoted one
    ("echo $'a'; rm -f '" + FQP + "/data$d.db'", False),                # `$'` in ANOTHER segment: still literal
    ("rm -f --force '" + FQP + "/data$d.db' '" + FQP + "/b$e.db'", False),
    # the PowerShell-only smart quotes mean nothing to bash: a literal character in a single-quoted word
    ("rm -f '" + FQP + "/a\u2019$d\u2019'", False),
]

# HB-0172, tested with powershell=True: a single-quoted string never expands in PowerShell, and the single-quoted
# value of -LiteralPath (or an abbreviation / alias of it) is not globbed either. Only the FIRST value after the
# flag is marked literal: the rest of a comma array cannot be told from a second positional (-Path, which globs).
PS_SINGLE_QUOTE_CASES = [
    ("Remove-Item -LiteralPath '" + FQW + "\\bin\\server\\data$d.db'", False),         # the observed 2026-09-30 refusal
    ("Remove-Item '" + FQW + "\\bin\\server\\data$d.db'", False),                      # positional (-Path)
    ("Remove-Item -Path '" + FQW + "\\bin\\server\\data$d.db' -Force", False),         # -Path
    ("Remove-Item -LiteralPath:'" + FQW + "\\data$d.db'", False),                      # colon form
    ("Remove-Item -LiteralPath '" + FQW + "\\a$d.db','" + FQW + "\\b$e.db'", False),   # array: `$` literal in each
    ("Remove-Item -LiteralPath '" + FQW + "\\data`x`.db'", False),                     # a backtick is no escape in '...'
    ("Remove-Item -LiteralPath '" + FQW + "\\a[1]\\f.txt'", False),                    # [ ] in a directory: literal path
    ("Remove-Item -LiteralPath '" + FQW + "\\a[1]' -Recurse -Force", False),           # ... even with -Recurse
    ("Remove-Item -Lit '" + FQW + "\\a[1]\\f.txt'", False),                            # abbreviated flag
    ("Remove-Item -LiteralPath:'" + FQW + "\\a[1]\\f.txt'", False),                    # colon form, wildcard
    ("Remove-Item -LiteralPath \"" + FQW + "\\data$d.db\"", True),                     # double quotes still expand
    ("Remove-Item -LiteralPath " + FQW + "\\data$d.db", True),                         # unquoted still expands
    ("Remove-Item -Path \"" + FQW + "\\data$d.db\"", True),                            # -Path, double quotes
    ("Remove-Item -LiteralPath '" + FQW + "\\a' $d", True),                            # an unquoted variable after it
    ("Remove-Item -LiteralPath:'" + FQW + "\\a',$d", True),                            # ... as an array element
    ("Remove-Item -LiteralPath '$env:TEMP\\x'", True),                                 # literal, but a relative path
    ("Remove-Item -LiteralPath '~\\x'", True),                                         # a ~ still resolves
    ("Remove-Item -LiteralPath '%TEMP%\\x'", True),                                    # %VAR% is still refused
    ("Remove-Item -Path '" + FQW + "\\Shadow*\\x.db'", True),                          # -Path globs, quoted or not
    ("Remove-Item -Path '" + FQW + "\\a[1]\\f.txt'", True),                            # ... [ ] included
    ("Remove-Item -LiteralPath '" + FQW + "\\a' '" + FQW + "\\dir*\\f'", True),        # 2nd word is positional -Path
    ("Remove-Item -LiteralPath:'" + FQW + "\\a','" + FQW + "\\dir*\\f'", True),        # 2nd array element: not marked
    ("Remove-Item -LiteralPath '" + FQW + "\\a' -Path '" + FQW + "\\dir*\\f'", True),  # an explicit -Path after it
    ("Remove-Item -Force '" + FQW + "\\dir*\\f'", True),                               # no -LiteralPath at all
    # review, 2026-10-06 (repro 1): a colon value counts as single-quoted only when it is ONE '...' string. The
    # whole `-Flag:'a'$d''` is one shlex word that starts and ends with a quote, but `$d` sits outside them
    ("Remove-Item -Path:'" + FQW + "\\a'$d''", True),
    ("Remove-Item -Recurse:'" + FQW + "\\ok'$d''", True),
    ("Remove-Item -LiteralPath:'" + FQW + "\\a'$d''", True),
    # review, 2026-10-06 (repro 2): a backtick-escaped quote inside "..." - shlex ends the string, PowerShell does not.
    # These also fire on the backtick itself (VAR_OR_SUBST), so single_quotes_trusted is asserted directly below too.
    ("Remove-Item \"" + FQW + "\\a`\" '" + FQW + "\\$d' " + FQW + "\\b`\"\"", True),
    ("Remove-Item -LiteralPath \"" + FQW + "\\a`\" '" + FQW + "\\$d' " + FQW + "\\b`\"\"", True),
    ("Write-Host `\"x`\"; Remove-Item '" + FQW + "\\data$d.db'", False),               # in ANOTHER segment: still literal
    # review round 2, 2026-10-06: PowerShell also opens a string in the middle of a word (`a"b $d c"` is one word
    # that expands $d), shlex only at the start of one. The `-Flag:'value'` form is the one mid-word quote that is safe.
    ("Remove-Item " + FQW + "\\\"a '" + FQW + "\\$d' " + FQW + "\\z\"", True),
    ("Remove-Item -LiteralPath " + FQW + "\\x\"a '" + FQW + "\\$d' " + FQW + "\\z\"", True),
    ("Remove-Item \"" + FQW + "\\ok.db\" '" + FQW + "\\data$d.db'", False),             # in step: a word-start "..." first
    ("Remove-Item -Force:$true -LiteralPath:'" + FQW + "\\data$d.db'", False),          # colon forms are in step
    # review, 2026-10-06 (repro 3): PowerShell ends a '...' string at U+2018 U+2019 U+201A U+201B (shlex does not),
    # so the `$d` after one is outside the string and expands; the double smart quotes U+201C-U+201E open a "..."
    # string, where a `'$d'` expands too. A smart quote anywhere in the segment withdraws the exemption.
    ("Remove-Item '" + FQW + "\\a\u2019$d\u2019'", True),
    ("Remove-Item '" + FQW + "\\a\u2018$d\u2018'", True),
    ("Remove-Item '" + FQW + "\\a\u201a$d\u201a'", True),
    ("Remove-Item '" + FQW + "\\a\u201b$d\u201b'", True),
    ("Remove-Item -LiteralPath '" + FQW + "\\a\u2019$d\u2019'", True),
    ("Remove-Item -LiteralPath:'" + FQW + "\\a\u2019$d\u2019'", True),
    ("Remove-Item " + FQW + "\\a\u201c '" + FQW + "\\x$d' " + FQW + "\\b\u201d", True),  # '..$d' inside a smart "..."
    ("Remove-Item -LiteralPath '" + FQW + "\\a[1]\\f' " + FQW + "\\x\u2019", True),          # a smart quote elsewhere withdraws the -LiteralPath wildcard exemption
]

# HB-0372: shlex ends a word only on space, tab, CR and LF. Any other str.isspace() character is a word character to
# shlex, so a quote after it is glued mid-word and opens a string in the shell (Bash: never whitespace; PowerShell:
# whitespace, so the string starts right there), and the `'...$d'` shlex reads as a word sits inside that string. Each
# must fire, in both shells. Written as escapes: the source stays ASCII.
ODD_WHITESPACE = ("\u00a0", "\u000b", "\u000c", "\u001c", "\u0085", "\u2003", "\u2028", "\u3000")
WHITESPACE_CASES = ([("rm /c/x/a" + ch + "\"b '/c/x/$d' /z\"", False, True) for ch in ODD_WHITESPACE]
                    + [("Remove-Item C:\\x\\a" + ch + "\"b 'C:\\x\\$d' C:\\z\"", True, True) for ch in ODD_WHITESPACE]
                    + [("rm '/c/x/a\u00a0$d'", False, False),                    # inside a single-quoted word: literal
                       ("rm /c/x/a\u00a0 '/c/x/$d'", False, False),              # a word of its own, then a real space
                       ("Remove-Item 'C:\\x\\a\u3000$d'", True, False)])

# HB-0372: the round-3 false positives (W2 is enforced, so each one blocked a command), and the shapes the fixes must
# still catch. (command, powershell, must fire)
COMMENT_CASES = [
    # a trailing comment is not part of the command (its words used to be targets: `#` itself was "a relative path")
    ("rm -f '/c/x/a$d' # don't care", False, False),
    ("rm -f /c/x/a # note", False, False),
    ("rm -f /c/x/a\t# a tab before it", False, False),
    ("rm -f '/c/x/a$d' # it\\'s fine", False, False),                    # an escape inside the comment, not before it
    ("rm -f /c/x/a\\\\ # an escaped backslash, then a real blank", False, False),
    ("rm -f '/c/x/a$d' # x; rm -rf $d", False, False),                 # a `;` in a comment is comment text (round 4)
    ("rm -f '/c/x/a$d' # x\nrm -rf $d", False, True),                   # but the comment ends at the line break
    ("Remove-Item -LiteralPath 'C:\\x\\a$d' # don't care", True, False),
    ("Remove-Item C:\\x\\a -Force # note", True, False),
    # a quote glued mid-word with nothing in it that can move the string's end
    ("rm -f '/c/x/a$d' 2>\"/dev/null\"", False, False),
    ("rm -f --interactive=\"never\" '/c/x/a$d'", False, False),
    ("Remove-Item -LiteralPath 'C:\\x\\a$d' 2>\"C:\\x\\err.txt\"", True, False),  # a PowerShell backslash is plain
    # an empty string glued after a quoted word adds nothing to it
    ("rm -f '/c/x/a$d'\"\"", False, False),
    ("rm -f '/c/x/a$d'''", False, False),
    ("Remove-Item -LiteralPath 'C:\\x\\a$d'\"\"", True, False),
    # must still fire: a `#` the shell does not read as a comment keeps every later word a target
    ("rm \"/c/x/a\\\" #\" $d", False, True),                               # `\"` before it: bash is still in the string
    ("rm /c/x/a\\ #b $d", False, True),                                  # an escaped blank glues `#b` into the word
    ("rm /c/x/a\\\\\\ #b $d", False, True),                              # three backslashes: still escaped
    ("rm /c/x/$'\\' #' $d", False, True),                                # inside an ANSI-C string
    ("rm '/c/x/a'#b $d", False, True),                                    # glued to a quote: not a word start
    ("rm /c/x/a\r#b $d", False, True),                                    # a CR is no blank to bash
    ("rm /c/x/a\"b #c\" $d", False, True),                                 # inside a mid-word string
    ("rm /c/x/a # it's\nrm -rf $d", False, True),                         # the next line is kept (one segment here)
    ("rm /c/x/a${x:- #} $d", False, True),                                # inside an expansion
    # round-4 finding: `split_top_level` cut at the `{` of `${`, so `rm -rf /c/x/${D}` read as the literal-looking
    # `/c/x/$` and was allowed (live, enforced). An expansion's braces now stay in the word.
    ("rm -rf /c/x/${D}", False, True),
    ("rm -rf /c/x/${D}/y", False, True),
    ("rm -f /c/x/${a:-${b}}/z", False, True),
    ("Remove-Item C:\\x\\${env:TEMP}", True, True),
    ("Remove-Item -Recurse C:\\x\\${env:TEMP}\\y -Force", True, True),
    ("if ($a) { Remove-Item C:\\x\\${env:TEMP} }", True, True),
    ("if ($a) { Remove-Item C:\\x\\a }", True, False),                         # a block is still cut at its braces
    ("echo ${x}; rm -f /c/x/a", False, False),
    ("rm /c/x/a`: #` $d", False, True),
    ("rm /c/x/a$(: #) $d", False, True),
    ("Remove-Item C:\\x\\a <#C:\\x\\b #> $d", True, True),                   # a PowerShell block comment
    ("Remove-Item C:\\x\\a\u2018 #\u2019 $d", True, True),                     # a smart quote opens a string
    ("Remove-Item C:\\x\\a` #b $d", True, True),                             # a backtick-escaped blank
    # must still fire: the glued-quote and glued-empty fixes do not hide a target
    ("rm /c/x/\"a '/c/x/$d' /z\"", False, True),                            # whitespace in the glued string
    # ... and with no `$` at all: the glued string's blanks are what part shlex's words from the shell's, so the
    # `'..*'` is not trusted as -LiteralPath's own value (no wildcard exemption): a wildcard with -Recurse fires
    ("Remove-Item C:\\x\\\"a -LiteralPath 'C:\\x\\*' -Force\" -Recurse", True, True),
    ("rm -f '/c/x/a'\"\"$d", False, True),                                   # the word after the empty string
    ("rm -f \"\" /c/x/a", False, True),                                      # an empty word of its own
    ("rm -f '/c/x/a'\"$d\"", False, True),                                   # a non-empty glued string
    # round-4 review N1: a lone CR ends a PowerShell comment (5.1 runs the next line); U+0085, U+2028 and U+2029 do not.
    # Bash reads a CR as part of the comment.
    ("Remove-Item C:\\x\\a # c\rRemove-Item $d", True, True),
    ("Remove-Item -LiteralPath 'C:\\x\\a$d' # it's\rRemove-Item -Recurse C:\\x\\b\\*", True, True),
    ("Remove-Item C:\\x\\a # c\r\nRemove-Item $d", True, True),
    ("Remove-Item C:\\x\\a # c\u0085Remove-Item $d", True, False),
    ("Remove-Item C:\\x\\a # c\u2028Remove-Item $d", True, False),
    ("Remove-Item C:\\x\\a # c\u2029Remove-Item $d", True, False),
    ("rm -f /c/x/a # c\rrm -rf $d", False, False),
    # round-4 review N2: an expansion before the `#` withdrew the cut, the apostrophe left the segment untokenizable and
    # every rule skipped it. A closed expansion keeps the cut; one still open at the `#`, or holding a quote or a
    # backslash, keeps the segment whole as before.
    ("rm -rf ${D}/x # 'x", False, True),
    ("rm -rf /c/x/${D} # 'x", False, True),
    ("rm -rf /c/x/$(pwd) # 'x", False, True),
    ("rm -rf /c/x/${a:-${b}} # don't", False, True),
    ("Remove-Item C:\\x\\${env:TEMP} # don't", True, True),
    ("rm -rf /c/x/${x:-\"}\" #} $d", False, True),
    ("rm -rf /c/x/$(echo \\) #) $d", False, True),
    ("rm -f /c/x/a 2>${LOG} # it's", False, False),
    ("rm -f '/c/x/a$d' <(true) # don't", False, False),
]


# Round 4: shell code nested in a command (hooklib.nested) is judged like a typed one: (command, powershell, must fire)
ENCODED_DELETE = base64.b64encode("Remove-Item $env:TEMP\\x -Recurse".encode("utf-16-le")).decode("ascii")
ENCODED_LIST = base64.b64encode("Get-ChildItem C:\\x".encode("utf-16-le")).decode("ascii")
NESTED_CASES = [
    ("eval 'rm -rf $d'", False, True),
    ("eval rm -rf build", False, True),
    ("bash -c 'rm -rf $d'", False, True),
    ("sh -c 'rm -rf build'", False, True),
    ("zsh -c \"rm -rf $d\"", False, True),
    ("/usr/bin/bash -lc 'rm -rf $d'", False, True),                     # an option cluster holding c
    ("bash -e -o pipefail -c 'rm -rf $d'", False, True),
    ("bash -c \"bash -c 'rm -rf build'\"", False, True),                 # two levels
    ("nohup bash -c 'rm -rf $d' &", False, True),
    ("sudo rm -rf build", False, True),                                  # wrappers
    ("env FOO=1 rm -rf $d", False, True),
    ("timeout 10 rm -rf $d", False, True),
    ("printf 'rm -rf $d' | bash", False, True),                          # a literal fed to a shell
    ("echo 'rm -rf $d' | sh", False, True),
    ("echo 'rm -rf $d' | bash -s", False, True),
    ("printf 'ls\\nrm -rf build\\n' | bash", False, True),              # printf's `\n` decoded: the rm is a line
    ("printf 'ls\\0rm -rf build\\0' | while IFS= read -r -d '' c; do eval \"$c\"; done", False, True),  # `\0` too
    ("FOO=1 bash -c 'rm -rf build'", False, True),                      # an assignment before the command word
    ("X=\"a b\" bash -c 'rm -rf build'", False, True),                  # a quoted assignment value (COMMAND_PREFIX)
    ("X='a b' Y=\"c\\\"d\" rm -rf build", False, True),                 # live: untokenizable, skipped, allowed
    ("X=\"a b\" rm -f " + FQP + "/x.txt", False, False),
    ("printf 'ls\\nrm -rf $d\\n' | bash /dev/stdin", False, True),
    ("printf 'echo hi # it'\"'\"'s\\nrm -rf $d\\0' | (d=VAL; bash -c 'rm(){ echo RM \"$@\"; }; "
     "while IFS= read -r -d \"\" c; do eval \"$c\"; done')", False, True),  # the reviewer's probe
    ("printf 'echo hi # it'\"'\"'s\\nrm -rf $d\\0' | while IFS= read -r -d '' c; do eval \"$c\"; done",
     False, True),                                                       # a read / eval loop
    ("bash <<< 'rm -rf $d'", False, True),                               # a here-string into a shell
    ("source /dev/stdin <<< 'rm -rf $d'", False, True),
    ("bash <<'EOF'\nrm -rf $d\nEOF", False, True),                       # a heredoc into a shell
    ("cat <<'EOF' | bash\necho hi # it's\nrm -rf $d\nEOF", False, True),
    ("pwsh -NoProfile -Command \"Remove-Item $env:TEMP\\x\"", False, True),
    ("powershell -nop -c \"Remove-Item build -Recurse\"", False, True),
    ("powershell -EncodedCommand " + ENCODED_DELETE, False, True),
    ("pwsh -enc " + ENCODED_DELETE, False, True),
    ("powershell \"Remove-Item build\"", False, True),                   # powershell.exe's bare positional
    ("Invoke-Expression 'Remove-Item $env:TEMP\\x'", True, True),
    ("iex \"Remove-Item build\"", True, True),
    ("'Remove-Item build' | iex", True, True),
    ("cmd /c rd /s /q build", False, True),
    ("cmd.exe /c \"del %TEMP%\\x.txt\"", False, True),
    ("ls | xargs rm -f", False, True),                                   # xargs: its input is not literal
    ("git ls-files -z | xargs -0 rm -f", False, True),
    ("ls | xargs -I % rm -f /c/x/%", False, True),                       # (`{}` splits as a block: P1)
    ("find /c/x -name '*.o' -exec sh -c 'rm \"$1\"' _ {} \\;", False, True),
    ("c='rm -rf '\"$d\"; eval \"$c\"", False, True),                     # unreadable: the anywhere test
    ("cmd=\"rm -rf $d\"; bash -c \"$cmd\"", False, True),
    ("bash -c \"$(printf 'rm -rf %s' \"$d\")\"", False, True),
    ("x=$(printf 'ls\\nrm -rf $d'); eval \"$x\"", False, True),           # a literal `\n` starts the verb's word
    ("eval \"$c\"; rm -f " + FQP + "/x.txt; echo $d", False, False),      # the anywhere test stops at a `;`
    ("bash -c 'rm -f /c/abs/file.txt'", False, False),                   # literal nested deletes, fully qualified
    ("bash -c 'rm -f " + FQP + "/x.txt'", False, False),
    ("eval 'rm -f " + FQP + "/x.txt'", False, False),
    ("printf 'rm -f " + FQP + "/x.txt\\n' | bash", False, False),
    ("eval \"$(ssh-agent)\"", False, False),                             # unreadable, but no delete
    ("eval \"$(ssh-agent)\" && rm -f " + FQP + "/x.txt", False, False),
    ("eval \"$cmd\"", False, False),
    ("bash -c \"$cmd\"; echo removed", False, False),
    ("bash -c 'echo hi'", False, False),
    ("eval 'echo $d'", False, False),
    ("printf 'rm -rf $d\\n'", False, False),                             # nothing reads it as code
    ("echo 'rm -rf $d' > " + FQP + "/x.sh", False, False),
    ("printf 'ls $d\\n' | bash", False, False),
    ("bash " + FQP + "/x.sh <<'EOF'\nrm -rf $d\nEOF", False, False),     # a script's stdin is its data
    ("python - <<'EOF'\nimport os\nos.remove(p)\nEOF", False, False),
    ("git commit -m \"$(cat <<'EOF'\nrm -rf $d\nEOF\n)\"", False, False),
    ("sudo apt-get install -y jq", False, False),
    ("xargs -0 grep -l foo", False, False),
    ("ls | xargs -I % rm -f " + FQP + "/x.txt", False, False),
    ("find . -name '*.o' -exec ls {} \\;", False, False),
    ("powershell -NoProfile -File " + FQW + "\\x.ps1", False, False),
    ("pwsh -Command \"Get-ChildItem " + FQW + "\"", False, False),
    ("powershell -EncodedCommand " + ENCODED_LIST, False, False),
    ("cmd /c dir", False, False),
    ("Invoke-Expression 'Get-ChildItem'", True, False),
    ("'hello' | Write-Output", True, False),
    ("printf '%s\\0' a b | xargs -0 -I{} echo {}", False, False),
    # P6: a comment's apostrophe opens no quote, so the next line's delete is read (typed directly, no eval)
    ("echo hi # it's\nrm -rf $d", False, True),
    ("ls # don't\nrm -rf build", False, True),
    ("Write-Host hi # it's\nRemove-Item $d", True, True),
    ("echo `true #`; rm -rf $d", False, True),                           # bash ends the backquote, comment or not
    ("<# a #>; Remove-Item $d", True, True),                             # a block comment's ` #>` is no line comment
    ("Write-Host a` #x; Remove-Item $d", True, True),                    # a backtick-escaped blank: `#` is mid-word
    ("Write-Host `$a a` #x; Remove-Item $d", True, True),               # the same after an earlier escape
    ("rm -f /c/x/a 2>`echo #` $d", False, True),                         # strip_comment's backtick refusal
    # HB-0373 item 2: a delete segment that does not tokenize gets the anywhere test
    ("rm -rf /c/x/${D:-\"a\"} # 'x", False, True),
    ("rm -rf /c/x/${D:-\\a} # 'x", False, True),
    ("rm -rf /c/x/$(echo 'a') # 'x", False, True),
    ("rm -rf /c/x/`d` # 'x", False, True),
    ("rm -rf /c/x/a\" \"$d", False, True),
    ("rm -f /c/x/a\" \"b", False, False),                                # untokenizable, but nothing expands
    ("python -c \"print('rm -f \\\"$d\\\"')\" '", False, False),          # an interpreter's program is not shell code
    ("nohup python x.py > \"$S/out.txt\" 2>&1 &", False, False),
    ("echo hi # it's\nls " + FQP, False, False),
]


# Parser timing (review, 2026-09-29): each must parse under PERF_LIMIT_S, or the hook stalls every
# call. A regex tried from every `((` took 12.8 s on the first; a prefix loop was quadratic on the third.
PERF_LIMIT_S = 0.5
PERF_CASES = [
    "echo " + "((" * 20000 + "; ls",
    "((<<" * 20000,
    "A=1 do " * 20000 + "rm -rf $X",
    # the quote scan (single_quotes_trusted) runs once per segment that holds a single-quoted word: linear
    "rm -f " + ("'" + FQP + "/a$d' ") * 5000,
    ("rm -f '" + FQP + "/a$d'; ") * 3000,
    "rm " + FQP + "/" + "a'b' " * 5000,
    # HB-0372: the comment cut, glued strings and one long word all read linearly (shlex was quadratic on a long word)
    "rm '" + FQP + "/a$d' " + "# x " * 20000,
    "rm '" + FQP + "/a$d' " + "a\"b\"" * 20000,
    "rm " + FQP + "/" + "a" * 200000,
    "rm '" + FQP + "/a$d' " + "a\\ #" * 20000,
    # round 4: nested code is read to a fixed depth and budget, and the anywhere test is linear
    "eval x; " * 3000,                                                  # segment-heavy, sized like the shapes above
    "eval x " * 20000,                                                  # one eval, 20k words
    "bash -c \"" * 2000 + "rm -rf $d",
    "printf 'rm a\\n' | bash; " * 1000,
    "printf '" + "a\\n" * 50000 + "' | bash",                         # past the nested budget: opaque
]
# the anywhere test alone (W2's outer parse of one 30k-target segment is the P5 shape, HB-0373)
OPAQUE_PERF_CASES = ["eval \"$c\"; " + "rm " * 30000 + "x", "rm \\n" * 30000 + "$x", "rm " + "a" * 300000 + " $x"]


def run_self_test():
    """(case count, [failure, ...]) for W2."""
    failures = []
    for cmd in PERF_CASES:
        started = time.perf_counter()
        find_delete_hits(cmd)
        took = time.perf_counter() - started
        if took > PERF_LIMIT_S:
            failures.append("W2 parse took %.2fs (limit %.1fs): %r" % (took, PERF_LIMIT_S, cmd[:40]))
    for cmd in OPAQUE_PERF_CASES:
        started = time.perf_counter()
        opaque_delete(cmd)
        took = time.perf_counter() - started
        if took > PERF_LIMIT_S:
            failures.append("W2 anywhere test took %.2fs (limit %.1fs): %r" % (took, PERF_LIMIT_S, cmd[:40]))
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
    for cmd, want in SINGLE_QUOTE_CASES:
        got = bool(find_delete_hits(cmd))
        if got != want:
            failures.append("W2 (single quotes) must %s: %r" % ("fire" if want else "not fire", cmd[:90]))
    if not any(c[1] for c in SINGLE_QUOTE_CASES) or not any(not c[1] for c in SINGLE_QUOTE_CASES):
        failures.append("W2 SINGLE_QUOTE_CASES lacks a must-fire or must-not-fire case")
    for cmd, want in PS_SINGLE_QUOTE_CASES:
        got = bool(find_delete_hits(cmd, powershell=True))
        if got != want:
            failures.append("W2 (powershell, single quotes) must %s: %r" % ("fire" if want else "not fire", cmd[:90]))
    if not any(c[1] for c in PS_SINGLE_QUOTE_CASES) or not any(not c[1] for c in PS_SINGLE_QUOTE_CASES):
        failures.append("W2 PS_SINGLE_QUOTE_CASES lacks a must-fire or must-not-fire case")
    # single_quotes_trusted: the per-segment switch behind the exemption (review, 2026-10-06)
    trust_cases = [
        ("rm -f '" + FQP + "/a$d'", False, True),
        ("rm -rf \"" + FQP + "/a\\\" '" + FQP + "/$d'", False, False),   # bash `\"`
        ("rm -f '" + FQP + "/a\u2019$d'", False, True),                 # smart quotes mean nothing to bash
        ("Remove-Item '" + FQW + "\\a$d'", True, True),
        ("Remove-Item \"" + FQW + "\\a`\" '" + FQW + "\\$d'", True, False),  # PowerShell backtick-escaped `"`
        ("Remove-Item '" + FQW + "\\a$d' \"\\x\\\"", True, True),       # a `\"` is no escape in PowerShell
        ("rm -f '/c/x/a$d'", False, True),
        ("rm \"a b\" 'c$d'", False, True),                              # a word-start "..." then a '...': in step
        ("rm /c/x/$'a\\' '/c/x/$d' /z'", False, False),                 # ANSI-C `\'` (review round 2)
        ("rm /c/x/$\"a\" '/c/x/$d'", False, False),                     # a `$"` string
        ("rm /c/x/\"a '/c/x/$d' /z\"", False, False),                   # a quote glued mid-word
        ("Remove-Item C:\\x\\\"a 'C:\\x\\$d' b\"", True, False),        # the same in PowerShell
        ("Remove-Item -LiteralPath:'C:\\x$d'", True, True),             # `-Flag:'value'` is in step
        ("Remove-Item -Force -LiteralPath 'C:\\x$d','C:\\y$e'", True, True),
        ("Remove-Item -Path:\"C:\\x\" 'C:\\y$d'", True, True),
    ]
    trust_cases += [("Remove-Item '" + FQW + "\\a" + ch + "$d'", True, False)
                    for ch in ("\u2018", "\u2019", "\u201a", "\u201b", "\u201c", "\u201d", "\u201e")]
    for cmd, ps, want in trust_cases:
        if single_quotes_trusted(cmd, ps) != want:
            failures.append("single_quotes_trusted(powershell=%s) must be %s: %r" % (ps, want, cmd[:90]))
    for cmd, ps, want in WHITESPACE_CASES + COMMENT_CASES:
        if bool(find_delete_hits(cmd, ps)) != want:
            failures.append("W2 (HB-0372, powershell=%s) must %s: %r" % (ps, "fire" if want else "not fire", cmd[:90]))
    for cmd, ps, want in NESTED_CASES:
        if bool(find_delete_hits(cmd, ps)) != want:
            failures.append("W2 (nested, powershell=%s) must %s: %r" % (ps, "fire" if want else "not fire", cmd[:90]))
    ev_nested = {"tool_name": "Bash", "tool_input": {"command": "bash -c 'rm -rf $d'"}}
    if not any(r == "W2" for r, _ in evaluate_shell(ev_nested)):
        failures.append("W2: evaluate_shell did not read the code inside bash -c")
    # the scan itself: odd whitespace never ends a word, and the cut takes only a real comment
    step_cases = [("rm /c/x/a" + ch + "\"b '/c/x/$d' /z\"", False) for ch in ODD_WHITESPACE]
    for cmd, ps in step_cases:
        if quotes_in_step(cmd, ps):
            failures.append("quotes_in_step must be False: %r" % cmd)
    cut_cases = [("rm a # b", False, "rm a "), ("rm a #b\nrm c", False, "rm a \nrm c"), ("rm a#b", False, "rm a#b"),
                 ("rm '#' # c", False, "rm '#' "), ("rm a <# b #> c", True, "rm a <# b #> c"), ("# all", False, ""),
                 ("rm a\\ #b", False, "rm a\\ #b"), ("Remove-Item C:\\a\\ #b", True, "Remove-Item C:\\a\\ "),
                 ("Remove-Item a # c\rRemove-Item b", True, "Remove-Item a \rRemove-Item b"),   # N1
                 ("Remove-Item a # c\u2028b", True, "Remove-Item a "), ("rm a # c\rrm b", False, "rm a "),
                 ("rm ${D} # 'x", False, "rm ${D} "), ("rm $(a (b)) # c", False, "rm $(a (b)) "),  # N2
                 ("rm ${x:- #}", False, "rm ${x:- #}"), ("rm ${x:-\"}\" #}", False, "rm ${x:-\"}\" #}"),
                 ("rm $(a \\) #)", False, "rm $(a \\) #)"), ("rm <(a #) b", False, "rm <(a #) b"),
                 ("rm $(x (y) # z)", False, "rm $(x (y) # z)")]
    for cmd, ps, want in cut_cases:
        if strip_comment(cmd, ps) != want:
            failures.append("strip_comment(%r) must be %r, got %r" % (cmd, want, strip_comment(cmd, ps)))
    # W3 reads the same targets as plain text: the single-quoted ones come back unchanged, quotes stripped
    d = delete_verb_targets("Remove-Item -LiteralPath '" + FQW + "\\a$d.db','" + FQW + "\\b.db' -Force", True)
    if d != ("Remove-Item", [FQW + "\\a$d.db", FQW + "\\b.db"], False):
        failures.append("delete_verb_targets (W3's view) changed: %r" % (d,))
    # evaluate_shell itself gates powershell off event["tool_name"], not a caller-supplied flag
    ev_bash_comma = {"tool_name": "Bash", "tool_input": {"command": "rm " + FQP + "/x,y"}}
    if any(r == "W2" for r, _ in evaluate_shell(ev_bash_comma)):
        failures.append("W2: evaluate_shell_event comma-split a literal Bash filename (tool_name=Bash)")
    ev_ps_comma = {"tool_name": "PowerShell",
                   "tool_input": {"command": "Remove-Item -LiteralPath '" + FQW + "\\a\\x.png',y.png"}}
    if not any(r == "W2" for r, _ in evaluate_shell(ev_ps_comma)):
        failures.append("W2: evaluate_shell_event did not comma-split a PowerShell array (tool_name=PowerShell)")
    # W2's structure: decide denies once its id is PASSED in enforce (an explicit override
    # here), and does not when it is not - the mechanism is generic, independent of the real
    # ENFORCE set's current contents.
    ev3 = {"tool_name": "Bash", "session_id": "s1", "tool_input": {"command": "rm -rf build"}}
    hits3 = evaluate_shell(ev3)
    verdict3 = decide(ev3, [], hits3, enforce=frozenset({"W2"}))
    out3 = (verdict3 or {}).get("hookSpecificOutput", {})
    if out3.get("permissionDecision") != "deny" or "W2" not in out3.get("permissionDecisionReason", ""):
        failures.append("W2 did not deny when enforced")
    else:
        try:
            json.dumps(verdict3, ensure_ascii=True).encode("ascii")
        except UnicodeEncodeError:
            failures.append("W2 deny output is not ASCII")
    if decide(ev3, [], hits3, enforce=frozenset()) is not None:
        failures.append("W2 denied while log-only (not in ENFORCE)")
    # W2 END TO END: the REAL ENFORCE (no override passed) is {"W2", "W3"} today, so a genuine W2
    # violation must actually deny right now, live - not just when the test forces it in
    verdict3_live = decide(ev3, [], hits3)
    out3_live = (verdict3_live or {}).get("hookSpecificOutput", {})
    if out3_live.get("permissionDecision") != "deny" or "W2" not in out3_live.get("permissionDecisionReason", ""):
        failures.append("W2 did not deny end-to-end under the REAL ENFORCE (expected {W2, W3})")
    return (len(DELETE_CASES) + len(PS_COMMA_CASES) + len(SINGLE_QUOTE_CASES) + len(PS_SINGLE_QUOTE_CASES)
            + len(PERF_CASES) + 1 + len(trust_cases) + len(WHITESPACE_CASES) + len(COMMENT_CASES) + len(step_cases)
            + len(cut_cases) + len(NESTED_CASES) + len(OPAQUE_PERF_CASES) + 1, failures)
