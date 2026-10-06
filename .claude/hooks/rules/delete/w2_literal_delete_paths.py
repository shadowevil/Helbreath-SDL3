"""W2 - delete by fully qualified path only (RULES.md sect. 24). In ENFORCE (the user's call,
2026-09-28).

    evaluate_shell(event)  Bash/PowerShell -> [("W2", (segment, verb, target, reason)), ...]

split_top_level splits on a bare newline too and swallows heredoc bodies whole, so a delete on its
own line, or one glommed onto a following command by an editor's line breaks, is still seen on its
own; a heredoc body's text is never scanned as commands, while the rest of the opener's line and
everything after the terminator are. shell_tokens drops a leading compound keyword (`do`, `then`,
`else`, `if`, `while`, `!`, `time`, `(`), so a loop or `if` body's delete is read like a top-level
one (W2 hotfix, 2026-09-29). Not covered: a delete verb that is not the
first word of its own segment even so - `bash -c "... ; rm ..."`'s inner `rm` is one more token of
the outer `bash` segment, not a segment of its own - or a delete inside `python -c "..."`
(os.remove, shutil.rmtree), since neither is a shell command this parser can see; see RULES.md.

A target written in single quotes is literal (Bash and PowerShell alike): a `$` or backtick inside it is a
plain character, not a variable (HB-0172). The single-quoted value of a PowerShell -LiteralPath also never
globs, so a wildcard in it is a plain character too; every other rule still applies to it.
A `'...'` word is not trusted where shlex and the shell can read the quotes differently (an escaped double
quote, a PowerShell smart quote, a colon value that is not one quoted string): see hooklib.shell.single_quotes_trusted.

Raw target extraction (delete_verb_targets_q, with delete_verb_targets for W3) lives in hooklib.shell, shared with W3 (a delete is a
write to the filesystem too, and W3 judges where it lands)."""
import json
import re
import time

from hooklib.fixtures import FQP, FQW
from hooklib.output import deny, excerpt
from hooklib.policy import ENFORCE, MODE
from hooklib.shell import (VAR_OR_SUBST, delete_verb_targets, delete_verb_targets_q, shell_tokens,
                          single_quotes_trusted, split_top_level)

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
]


def run_self_test():
    """(case count, [failure, ...]) for W2."""
    failures = []
    for cmd in PERF_CASES:
        started = time.perf_counter()
        find_delete_hits(cmd)
        took = time.perf_counter() - started
        if took > PERF_LIMIT_S:
            failures.append("W2 parse took %.2fs (limit %.1fs): %r" % (took, PERF_LIMIT_S, cmd[:40]))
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
            + len(PERF_CASES) + 1 + len(trust_cases), failures)
