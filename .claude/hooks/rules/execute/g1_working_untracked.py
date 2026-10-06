"""G1 - nothing under working/ is ever tracked by git (RULES.md sect. 31). Log-only: never in ENFORCE.

    evaluate_shell(event)  Bash/PowerShell -> [("G1", (segment, git command, target, reason)), ...] for a typed
                           git command that would put a path under working/ into the index: a forced `git add`
                           of working/ (or of a pathspec that includes it), an explicit `git add working/...`,
                           `git update-index --add`, `git mv` into working/, and a checkout / restore --staged /
                           reset from another revision of a working/ path.

A command text can only be judged where it names the path. What the index holds after a merge, a revert, a
GUI client or a plain `git reset --hard <old commit>` is not in the text: that is the git pre-commit check
described in RULES.md sect. 31, not this rule. The root is the event's `project_dir` (a test / replay stand-in),
else CLAUDE_PROJECT_DIR, else the event's `cwd` (hooklib.paths.w3_root); a `cd` earlier in the same command and
`git -C <dir>` move the directory a relative path is read against."""
import fnmatch
import os
import time

from hooklib.fixtures import FQP, FQW
from hooklib.output import deny, excerpt
from hooklib.paths import msys_to_windows, w3_is_inside, w3_root
from hooklib.policy import ENFORCE, MODE
from hooklib.shell import VAR_OR_SUBST, shell_tokens, split_top_level

MSG = {
    "G1": "A git command that would put a path under working/ into the index. working/ is untracked wholesale "
          "(user rule 2026-10-06: \"all of working should be untracked by git\"; .gitignore carries it, and "
          "nothing there is tracked), so never `git add -f` it, never name a working/ path to `git add`, "
          "`git update-index --add`, `git mv` or a checkout from another revision. Scratch and work in progress "
          "stay on disk, ignored. If a file there must be versioned, it belongs somewhere else in the repo.",
}

WORKING_DIR = "working"  # the directory at the project root that is never tracked
GIT_NAMES = frozenset({"git", "git.exe"})
CD_VERBS = frozenset({"cd", "chdir", "pushd", "set-location", "sl"})
# git's own global options that take the next word as their value (`-C dir` also moves the working directory)
GLOBAL_VALUE_FLAGS = frozenset({"-c", "--git-dir", "--work-tree", "--namespace", "--super-prefix", "--config-env"})
UNDER = "under"  # the pathspec names working/ or something in it (a glob that matches working counts)
BROAD = "broad"  # the pathspec covers the project root or above, so a FORCED add takes working/ with it
REASON_ADD_FORCED = "a forced add of a working/ path"
REASON_ADD_PLAIN = "an add of a working/ path (git refuses an ignored path without -f; the attempt is flagged)"
REASON_ADD_BROAD = "a forced add of a pathspec that includes the ignored working/"
REASON_UPDATE_INDEX = "update-index --add of a working/ path (it does not honour .gitignore)"
REASON_MV = "a git mv into working/ (the moved file stays tracked there)"
REASON_CHECKOUT = "a checkout from another revision of a working/ path (it stages the old file)"
REASON_RESTORE = "a restore --staged from another revision of a working/ path"
REASON_RESET = "a reset to another revision of a working/ path (it stages the old file)"
SAME_REVISIONS = frozenset({"head", "@"})  # `git reset HEAD <path>` only unstages
COMMAND_MAX_CHARS = 300_000  # a command past this is skipped (as A1 does): its segmenting is a per-character loop
MAX_PATHSPECS = 1000  # pathspecs and directories read per command; a hostile one cannot outrun the hook timeout


def project_root(event):
    """The project root as an absolute Windows path, or None."""
    given = event.get("project_dir")
    if given:
        return os.path.normpath(msys_to_windows(given))
    return w3_root(event)


def is_absolute(path):
    return len(path) > 1 and path[1] == ":" or path.startswith("\\\\")


def parse_magic(spec):
    """(path, from the root, is an exclusion) for a git pathspec: `:/x`, `:!x`, `:^x`, `:(top,exclude)x`."""
    if spec.startswith(":("):
        close = spec.find(")")
        if close > 0:
            magic = spec[2:close].split(",")
            return spec[close + 1:], "top" in magic, "exclude" in magic
    if spec.startswith(":"):
        i = 1
        while i < len(spec) and spec[i] in "/!^":
            i += 1
        marks = spec[1:i]
        return spec[i:], "/" in marks, "!" in marks or "^" in marks
    return spec, False, False


class Reader:
    """Reads the pathspecs and directories of ONE command against one project root. Each read spends from a budget
    (MAX_PATHSPECS), so a command of thousands of paths or `cd`s costs bounded time; once it is spent nothing more
    is judged (fails open) and a directory stays where it was."""

    def __init__(self, root):
        self.root = root
        self.left = MAX_PATHSPECS

    def resolve(self, path, base):
        """path (MSYS or Windows, relative to base) as an absolute normalized path; base once the budget is spent."""
        if self.left <= 0:
            return base
        self.left -= 1
        p = msys_to_windows(path)
        return os.path.normpath(p if is_absolute(p) else os.path.join(base, p))

    def classify(self, spec, cwd):
        """UNDER, BROAD or None for one pathspec, read against cwd."""
        if self.left <= 0 or VAR_OR_SUBST.search(spec):
            return None  # spent, or not statically resolvable: not judged
        path, top, exclude = parse_magic(spec)
        if exclude:
            return None
        target = self.resolve(path, self.root if top else cwd) if path else (self.root if top else cwd)
        target_n = os.path.normcase(target)
        root_n = os.path.normcase(self.root)
        if w3_is_inside(root_n, target_n):
            first = target_n[len(root_n):].lstrip("\\").split("\\", 1)[0]
            if not first:
                return BROAD
            return UNDER if fnmatch.fnmatch(WORKING_DIR, first) else None
        if w3_is_inside(target_n, root_n):
            return BROAD  # an ancestor of the project root
        return None


def excludes_working(specs, cwd, reader):
    """Whether a pathspec in specs EXCLUDES working/ (`:!working`), which keeps a broad forced add out of it."""
    for spec in specs:
        path, top, exclude = parse_magic(spec)
        if exclude and path and reader.classify(path, reader.root if top else cwd) == UNDER:
            return True
    return False


def split_args(args, value_flags=()):
    """(flags, positionals before `--`, words after `--`); a flag in value_flags swallows the next word."""
    flags = []
    pos = []
    after = []
    dashdash = False
    skip = False
    for a in args:
        if skip:
            skip = False
        elif dashdash:
            after.append(a)
        elif a == "--":
            dashdash = True
        elif a.startswith("-") and len(a) > 1:
            flags.append(a)
            skip = a in value_flags
        else:
            pos.append(a)
    return flags, pos, after


def short_flags(flags):
    """Every single-dash flag letter given, case-sensitive (`-fA` -> "fA"); long flags contribute nothing."""
    return "".join(f[1:] for f in flags if not f.startswith("--"))


def under_any(specs, cwd, reader):
    for spec in specs:
        if reader.classify(spec, cwd) == UNDER:
            return spec
    return None


def add_hits(args, cwd, reader):
    flags, pos, after = split_args(args)
    short = short_flags(flags)
    specs = pos + after
    if "--dry-run" in flags or "n" in short or "--update" in flags or "u" in short:
        return []  # a dry run adds nothing; -u only updates what is already tracked
    force = "--force" in flags or "f" in short
    hits = []
    for spec in specs:
        kind = reader.classify(spec, cwd)
        if kind == UNDER:
            hits.append((spec, REASON_ADD_FORCED if force else REASON_ADD_PLAIN))
        elif kind == BROAD and force and not excludes_working(specs, cwd, reader):
            hits.append((spec, REASON_ADD_BROAD))
    if force and ("--all" in flags or "A" in short) and not hits and not excludes_working(specs, cwd, reader):
        kind = reader.classify(".", cwd)  # `git add -fA` takes the whole tree below the current directory
        if kind is not None:
            hits.append(("(whole tree)", REASON_ADD_BROAD if kind == BROAD else REASON_ADD_FORCED))
    return hits


def update_index_hits(args, cwd, reader):
    flags, pos, after = split_args(args)
    if "--add" not in flags and "--cacheinfo" not in flags:
        return []
    words = [piece for w in pos + after for piece in w.split(",")]  # --cacheinfo mode,sha,path
    spec = under_any(words, cwd, reader)
    return [(spec, REASON_UPDATE_INDEX)] if spec else []


def mv_hits(args, cwd, reader):
    flags, pos, after = split_args(args)
    words = pos + after
    if "--dry-run" in flags or "n" in short_flags(flags) or len(words) < 2:
        return []
    return [(words[-1], REASON_MV)] if reader.classify(words[-1], cwd) == UNDER else []


def checkout_hits(args, cwd, reader):
    flags, pos, after = split_args(args, ("-b", "-B", "--orphan"))
    if "-b" in flags or "-B" in flags or "--orphan" in flags:
        return []  # a new branch, not a path checkout
    if after:
        rev, paths = (pos[0] if pos else None), after
    else:
        rev, paths = (pos[0] if len(pos) >= 2 else None), pos[1:]
    spec = under_any(paths, cwd, reader) if rev else None
    return [(spec, REASON_CHECKOUT)] if spec else []


def restore_hits(args, cwd, reader):
    flags, pos, after = split_args(args, ("-s", "--source"))
    staged = "--staged" in flags or "S" in short_flags(flags)
    sourced = "-s" in flags or any(f.startswith("--source") for f in flags)
    spec = under_any(pos + after, cwd, reader) if staged and sourced else None
    return [(spec, REASON_RESTORE)] if spec else []


def reset_hits(args, cwd, reader):
    flags, pos, after = split_args(args)
    if after:
        rev, paths = (pos[0] if pos else None), after
    else:
        rev, paths = (pos[0] if len(pos) >= 2 else None), pos[1:]
    if rev is None or rev.lower() in SAME_REVISIONS:
        return []
    spec = under_any(paths, cwd, reader)
    return [(spec, REASON_RESET)] if spec else []


HANDLERS = {"add": add_hits, "update-index": update_index_hits, "mv": mv_hits, "checkout": checkout_hits,
            "restore": restore_hits, "reset": reset_hits}


def git_command(args, cwd, reader):
    """(subcommand, its arguments, the directory they read paths against) after git's global options."""
    i = 0
    while i < len(args):
        a = args[i]
        if a == "-C" and i + 1 < len(args):
            cwd = reader.resolve(args[i + 1], cwd)
            i += 2
        elif a in GLOBAL_VALUE_FLAGS:
            i += 2
        elif a.startswith("-"):
            i += 1
        else:
            return a, args[i + 1:], cwd
    return None, [], cwd


def find_g1_hits(cmd, event, powershell=False):
    """[(segment, git command, target, reason), ...] for every git command in cmd that stages working/."""
    if "git" not in cmd.lower() or len(cmd) > COMMAND_MAX_CHARS:
        return []
    root = project_root(event)
    if not root:
        return []
    reader = Reader(root)
    cwd = os.path.normpath(msys_to_windows(event.get("cwd") or "")) if event.get("cwd") else root
    out = []
    for seg in split_top_level(cmd):
        toks = shell_tokens(seg, powershell)
        if not toks:
            continue
        head = os.path.basename(toks[0].replace("\\", "/")).lower()
        if head in CD_VERBS:
            dest = next((t for t in toks[1:] if not t.startswith("-") and not VAR_OR_SUBST.search(t)), None)
            if dest:
                cwd = reader.resolve(dest, cwd)
            continue
        if head not in GIT_NAMES:
            continue
        sub, args, git_cwd = git_command(toks[1:], cwd, reader)
        handler = HANDLERS.get(sub)
        if handler is None:
            continue
        for target, reason in handler(args, git_cwd, reader):
            out.append((seg.strip(), "git " + sub, target, reason))
    return out


def evaluate_shell(event):
    """[("G1", (segment, git command, target, reason)), ...] for a Bash/PowerShell event."""
    if (event.get("tool_name") or "") not in ("Bash", "PowerShell"):
        return []
    cmd = (event.get("tool_input") or {}).get("command") or ""
    if not isinstance(cmd, str) or not cmd:
        return []
    powershell = event.get("tool_name") == "PowerShell"
    return [("G1", hit) for hit in find_g1_hits(cmd, event, powershell)]


def log_rows(event, tool_hits, shell_hits, ms):
    ts = time.strftime("%Y-%m-%dT%H:%M:%S%z")
    return [{
        "ts": ts, "mode": "enforce" if rid in ENFORCE else MODE, "rule": rid,
        "tool": event.get("tool_name"), "file": None, "whole": None, "n": 1,
        "lines": [], "sample": [excerpt("%s -> %s: %s" % (detail[1], detail[2], detail[3]))],
        "session": event.get("session_id"), "agent": event.get("agent_id"),
        "ms": ms, "msg": MSG.get(rid, ""),
    } for rid, detail in shell_hits]


def decide(event, tool_hits, shell_hits, enforce=None):
    """The PreToolUse deny once "G1" is enforced, or None. Never in the real ENFORCE."""
    enforce = ENFORCE if enforce is None else enforce
    reasons = ["G1: `%s` -> %s: %s - %s" % (excerpt(detail[0]), detail[2], detail[3], MSG.get(rid, ""))
               for rid, detail in shell_hits if rid in enforce]
    return deny(" | ".join(reasons)) if reasons else None


WORKING_ABS = FQP + "/working"
# G1 cases: (command, cwd relative to the root or "", must fire); tested through Bash unless PS_CASES
GIT_CASES = [
    # a forced add of a working/ path, every way of writing it
    ("git add -f working/foo.png", "", True),
    ("git add --force working/", "", True),
    ("git add -f -- working/a working/b", "", True),
    ("git add -f ./working/x", "", True),
    ("git add -f " + WORKING_ABS + "/x", "", True),                      # absolute, MSYS form
    ("git add -f working/.claude-working/pm/x.md", "", True),
    ("git add -f :/working/x", "", True),                                # root-relative pathspec
    ("git add -f ':(top)working/x'", "", True),
    ("git add -f work*", "", True),                                      # a glob that matches working
    ("git add -f w*", "", True),
    ("git add -f *", "", True),
    ("git add -f src working/x", "", True),                              # one of several
    ("git add working/x", "", True),                                     # plain: git refuses it, the attempt is flagged
    ("git add -A working", "", True),
    ("git add -f working/x && git commit -m x", "", True),               # later segments are not needed
    ("git -C " + FQP + " add -f working/x", "src", True),                # -C to the root
    ("git -c core.autocrlf=false add -f working/x", "", True),           # a global option first
    ("git --no-pager add -f working/x", "", True),
    ("cd working && git add -f x.png", "", True),                        # a cd moves the directory
    ("cd working/sub; git add -f x.png", "", True),
    ("git add -f x.png", "working/sub", True),                           # the session's own cwd is under working
    ("git add -f ../working/x", "src", True),
    # a forced add of something broader than working/: it takes the ignored working/ with it
    ("git add -f .", "", True),
    ("git add -f -- .", "", True),
    ("git add -f :/", "", True),
    ("git add -fA", "", True),
    ("git add -f -A", "", True),
    ("git add --force --all", "", True),
    ("git add -f ..", "src", True),
    ("git add -f " + FQP, "", True),
    # the other ways a path reaches the index
    ("git update-index --add working/x", "", True),
    ("git update-index --add --cacheinfo 100644,0123456789abcdef,working/x", "", True),
    ("git mv src/a.png working/a.png", "", True),
    ("git mv a.png b.png working/dir/", "", True),
    ("git checkout 9b246fa -- working/x", "", True),
    ("git checkout HEAD~3 -- working", "", True),
    ("git checkout 9b246fa working/x", "", True),
    ("git restore --source=HEAD~2 --staged working/x", "", True),
    ("git restore -s 9b246fa -S working/x", "", True),
    ("git reset 9b246fa -- working/x", "", True),
    ("git reset HEAD~1 -- working", "", True),
    # not a staging of working/
    ("git add -f build/foo.dll", "", False),                             # another ignored path
    ("git add -f src/client/x.cpp", "", False),
    ("git add .claude/hooks/x.py", "", False),
    ("git add -A", "", False),                                           # not forced: git skips ignored paths
    ("git add .", "", False),
    ("git add -u", "", False),
    ("git add -u working/", "", False),                                  # -u only updates tracked files
    ("git add -f -n working/x", "", False),                              # a dry run
    ("git add --dry-run -f working/x", "", False),
    ("git add -f working-notes.md", "", False),                          # a different name
    ("git add -f src/working/x.cpp", "", False),                         # working below another directory
    ("git add -f docs/working.md", "", False),
    ("git add -f :!working", "", False),                                 # an exclusion
    ("git add -f . ':!working'", "", False),                             # broad, but working/ is excluded
    ("git add -f . ':(exclude)working'", "", False),
    ("git add -f $f", "", False),                                        # not statically resolvable
    ("git add -f x.png", "src", False),                                  # cwd outside working
    ("cd src && git add -f x.png", "", False),
    ("cd working && cd .. && git add -f src/x.cpp", "", False),
    ("git -C /c/other-repo add -f working/x", "", False),                # another repository
    ("git rm --cached -r working", "", False),                           # removing from the index is the point
    ("git rm -r --cached working/x", "", False),
    ("git status working/", "", False),
    ("git diff --cached --name-only -- working", "", False),
    ("git ls-files working", "", False),
    ("git log --oneline -- working", "", False),
    ("git check-ignore -v working/x", "", False),
    ("git clean -n working", "", False),
    ("git commit -m \"git add -f working/x\"", "", False),               # only in a message
    ("echo \"git add -f working/x\"", "", False),
    ("grep -n 'git add -f working' notes.md", "", False),
    ("git checkout -- working/x", "", False),                            # from the index: no other revision
    ("git checkout -b feature working", "", False),
    ("git checkout master", "", False),
    ("git checkout HEAD -- src/x.cpp", "", False),
    ("git restore --staged working/x", "", False),                       # unstaging
    ("git restore --source=9b246fa working/x", "", False),              # the work tree only, never the index
    ("git reset HEAD working/x", "", False),                             # unstaging
    ("git reset -- working/x", "", False),
    ("git reset --soft HEAD~1", "", False),
    ("git mv src/a.png src/b.png", "", False),
    ("git mv working/a.png src/", "", False),                            # out of working
    ("git mv -n a.png working/a.png", "", False),
    ("git update-index --refresh", "", False),
    ("git update-index --assume-unchanged working/x", "", False),
    ("git update-index --force-remove working/x", "", False),
    ("", "", False),
]
PS_CASES = [
    ("& git add -f working\\x", "", True),
    ("git add -f 'working\\x'", "", True),
    ("git add -f " + FQW + "\\working\\x", "", True),
    ("Set-Location working; git add -f x.png", "", True),
    ("git -C " + FQW + " add --force working\\x", "src", True),
    ("git add -f src\\x.cpp", "", False),
    ("git status working\\", "", False),
    ("Write-Host 'git add -f working\\x'", "", False),
]


def run_cases(cases, tool, failures):
    for cmd, cwd_rel, want in cases:
        cwd = FQW + ("\\" + cwd_rel.replace("/", "\\") if cwd_rel else "")
        ev = {"tool_name": tool, "project_dir": FQW, "cwd": cwd, "tool_input": {"command": cmd}}
        got = bool(evaluate_shell(ev))
        if got != want:
            failures.append("G1 (%s, cwd=%s) must %s: %r" % (tool, cwd_rel or ".", "fire" if want else "not fire", cmd[:90]))


# parse timing: each hostile shape must finish under PERF_LIMIT_S, or the hook stalls every git call. A `cd` chain
# grows the directory it builds, and thousands of pathspecs cost one path read each: both are bounded by MAX_PATHSPECS.
PERF_LIMIT_S = 0.5
PERF_CASES = [
    "git add -f " + "working/x.png " * 20000,
    "git add -f " + "src/x.png " * 20000,
    "git add -f working/x; " * 11000,
    "git add -f working/x; " * 60000,  # past COMMAND_MAX_CHARS: skipped, not segmented
    "cd working; " * 20000 + "git add -f x",
    "git " + "-C a " * 20000 + "add -f working/x",
    "git add -f " + "w*/ " * 20000,
]


def run_self_test():
    """(case count, [failure, ...]) for G1."""
    failures = []
    if "G1" not in MSG:
        failures.append("G1 has no message")
    for cmd in PERF_CASES:
        ev = {"tool_name": "Bash", "project_dir": FQW, "cwd": FQW, "tool_input": {"command": cmd}}
        started = time.perf_counter()
        evaluate_shell(ev)
        took = time.perf_counter() - started
        if took > PERF_LIMIT_S:
            failures.append("G1 took %.2fs (limit %.1fs) on %r" % (took, PERF_LIMIT_S, cmd[:30]))
    run_cases(GIT_CASES, "Bash", failures)
    run_cases(PS_CASES, "PowerShell", failures)
    for cases in (GIT_CASES, PS_CASES):
        if not any(c[2] for c in cases) or not any(not c[2] for c in cases):
            failures.append("G1 lacks a must-fire or must-not-fire case")
    count = len(GIT_CASES) + len(PS_CASES) + len(PERF_CASES)
    # a non-shell tool is never judged, a malformed event never raises
    count += 1
    if evaluate_shell({"tool_name": "Write", "project_dir": FQW, "tool_input": {"command": "git add -f working/x"}}):
        failures.append("G1 judged a non-shell tool")
    for bad in ({}, {"tool_name": "Bash"}, {"tool_name": "Bash", "tool_input": None},
                {"tool_name": "Bash", "tool_input": {"command": 5}}, {"tool_name": "Bash", "tool_input": {"command": "git"}}):
        count += 1
        try:
            evaluate_shell(bad)
        except Exception as exc:
            failures.append("G1 raised on a malformed event %r: %r" % (bad, exc))
    # the root also comes from CLAUDE_PROJECT_DIR / cwd when no project_dir is given (as W3's does)
    count += 1
    ev_cwd = {"tool_name": "Bash", "cwd": FQW, "tool_input": {"command": "git add -f working/x"}}
    saved = os.environ.pop("CLAUDE_PROJECT_DIR", None)
    try:
        if not evaluate_shell(ev_cwd):
            failures.append("G1 did not fall back to the event cwd as the root")
    finally:
        if saved is not None:
            os.environ["CLAUDE_PROJECT_DIR"] = saved
    # log-only: a hit is logged, it never denies unless "G1" is passed in enforce
    count += 4
    ev = {"tool_name": "Bash", "session_id": "s1", "project_dir": FQW, "cwd": FQW,
          "tool_input": {"command": "git add -f working/x"}}
    hits = evaluate_shell(ev)
    if not hits:
        failures.append("G1 hit missing for the log test")
    else:
        rows = log_rows(ev, [], hits, 1)
        if len(rows) != 1 or rows[0]["rule"] != "G1" or rows[0]["mode"] != MODE:
            failures.append("G1 log row is wrong: %r" % (rows,))
        if decide(ev, [], hits) is not None:
            failures.append("G1 denied while log-only (not in ENFORCE)")
        verdict = decide(ev, [], hits, enforce=frozenset({"G1"}))
        out = (verdict or {}).get("hookSpecificOutput", {})
        if out.get("permissionDecision") != "deny" or "G1" not in out.get("permissionDecisionReason", ""):
            failures.append("G1 did not deny when enforced")
        elif not out["permissionDecisionReason"].isascii():
            failures.append("G1 deny output is not ASCII")
    if "G1" in ENFORCE:
        failures.append("G1 is in ENFORCE; it ships log-only")
    return count, failures
