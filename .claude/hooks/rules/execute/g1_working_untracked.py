"""G1 - nothing under working/ is ever tracked by git (RULES.md sect. 31). Log-only: never in ENFORCE.

    evaluate_shell(event)  Bash/PowerShell -> [("G1", (segment, git command, target, reason)), ...] for a typed
                           git command that would put a path under working/ into the index: a forced `git add`
                           of working/ (or of a pathspec that includes it), an explicit `git add working/...`,
                           `git update-index --add`, `git mv` into working/, and a checkout / restore --staged /
                           reset from another revision of a working/ path, of the whole tree (`REV -- .`) or of a glob
                           that can reach working/.

A command text can only be judged where it names the path. What the index holds after a merge, a revert, a
GUI client or a plain `git reset --hard <old commit>` is not in the text: that is the git pre-commit check
described in RULES.md sect. 31, not this rule. The root is the event's `project_dir` (a test / replay stand-in),
else CLAUDE_PROJECT_DIR, else the event's `cwd` (hooklib.paths.w3_root); a `cd` earlier in the same command and
`git -C <dir>` move the directory a relative path is read against."""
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
# a glob whose first part does not name working but that can still match a path under it: git's default pathspec
# globbing lets `*`, `?` and `[...]` match `/` too, so `*.png` from the root reaches working/x.png (HB-0372)
GLOB = "glob"
GLOB_CHARS = frozenset("*?[")
REASON_ADD_FORCED = "a forced add of a working/ path"
REASON_ADD_PLAIN = "an add of a working/ path (git refuses an ignored path without -f; the attempt is flagged)"
REASON_ADD_BROAD = "a forced add of a pathspec that includes the ignored working/"
REASON_ADD_GLOB = "a forced add of a glob that can match under working/ (a git glob crosses /)"
REASON_UPDATE_INDEX = "update-index --add of a working/ path (it does not honour .gitignore)"
REASON_MV = "a git mv into working/ (the moved file stays tracked there)"
REASON_CHECKOUT = "a checkout from another revision of a working/ path (it stages the old file)"
REASON_RESTORE = "a restore --staged from another revision of a working/ path"
REASON_RESET = "a reset to another revision of a working/ path (it stages the old file)"
SAME_REVISIONS = frozenset({"head", "@"})  # `git reset HEAD <path>` only unstages
# a command past this is skipped: its segmenting is a per-character loop. 100,000 (HB-0372; was 300,000, where one
# 290 KB word cost about 3.9 s per shell mode before the tokenizer went linear)
COMMAND_MAX_CHARS = 100_000
REVIEWED_CAP_CHARS = 100_000  # self-test: the cap the round-3 review asked for; raising it is a reviewed change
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
    """(path, from the root, is an exclusion, is literal) for a git pathspec: `:/x`, `:!x`, `:^x`,
    `:(top,exclude)x`, `:(literal)x` (no globbing)."""
    if spec.startswith(":("):
        close = spec.find(")")
        if close > 0:
            magic = spec[2:close].split(",")
            return spec[close + 1:], "top" in magic, "exclude" in magic, "literal" in magic
    if spec.startswith(":"):
        i = 1
        while i < len(spec) and spec[i] in "/!^":
            i += 1
        marks = spec[1:i]
        return spec[i:], "/" in marks, "!" in marks or "^" in marks, False
    return spec, False, False, False


def glob_class_end(pattern, i):
    """The index of the `]` closing the class that opens at pattern[i] (fnmatch rules: a `]` first is literal), or -1."""
    j = i + 1
    if j < len(pattern) and pattern[j] in "!^":
        j += 1
    if j < len(pattern) and pattern[j] == "]":
        j += 1
    return pattern.find("]", j)


def class_matches(ch, body):
    """Whether ch is in a glob class `[body]` (git's wildmatch: a leading `!` or `^` negates, `a-z` is a range, a `-`
    first or last is literal). One pass over body: no regex is built (fnmatch's translate is quadratic on `[`)."""
    negate = body[:1] in ("!", "^")
    i = 1 if negate else 0
    found = False
    n = len(body)
    while i < n and not found:
        if i + 2 < n and body[i + 1] == "-":
            found = body[i] <= ch <= body[i + 2]
            i += 3
        else:
            found = body[i] == ch
            i += 1
    return found != negate


def glob_matches(pattern, name):
    """Whether a glob (`*`, `?`, `[...]`, git's default reading) matches all of name. It keeps the set of name offsets
    reachable so far (at most len(name) + 1), so the cost is linear in the pattern for a short name; fnmatch built a
    regex whose translation is quadratic on an unclosed `[` (round-4 review N3: 25,000 of them outran the hook timeout)."""
    states = {0}
    i = 0
    n = len(pattern)
    while i < n and states:
        p = pattern[i]
        if p == "*":
            states = set(range(min(states), len(name) + 1))
            i += 1
            continue
        if p == "[":
            close = glob_class_end(pattern, i)
            if close > 0:
                body = pattern[i + 1:close]
                states = {k + 1 for k in states if k < len(name) and class_matches(name[k], body)}
                i = close + 1
                continue
        states = {k + 1 for k in states if k < len(name) and (p == "?" or name[k] == p)}
        i += 1
    return len(name) in states


def glob_reaches(pattern, name):
    """Whether a git glob (`*`, `?`, `[...]` all match `/`; the pattern relative to the root, `/`-separated) matches
    `name` itself or a path under `name/`. Read against `name/` one character at a time: a `*` before its end can absorb
    the rest; a pattern that reads all of `name/` matches whatever follows it."""
    target = name + "/"
    i = 0
    for k, ch in enumerate(target):
        if i >= len(pattern):
            return k == len(name)
        p = pattern[i]
        if p == "*":
            return True
        if p == "[":
            close = glob_class_end(pattern, i)
            if close > 0:
                if not class_matches(ch, pattern[i + 1:close]):
                    return False
                i = close + 1
                continue
        if p != "?" and p != ch:
            return False
        i += 1
    return True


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
        """UNDER, BROAD, GLOB or None for one pathspec, read against cwd."""
        if self.left <= 0 or VAR_OR_SUBST.search(spec):
            return None  # spent, or not statically resolvable: not judged
        path, top, exclude, literal = parse_magic(spec)
        if exclude:
            return None
        target = self.resolve(path, self.root if top else cwd) if path else (self.root if top else cwd)
        target_n = os.path.normcase(target)
        root_n = os.path.normcase(self.root)
        if w3_is_inside(root_n, target_n):
            rel = target_n[len(root_n):].lstrip("\\")
            first = rel.split("\\", 1)[0]
            if not first:
                return BROAD
            if literal:
                return UNDER if first == WORKING_DIR else None
            if glob_matches(first, WORKING_DIR):
                return UNDER
            if GLOB_CHARS.intersection(rel) and glob_reaches(rel.replace("\\", "/"), WORKING_DIR):
                return GLOB
            return None
        if w3_is_inside(target_n, root_n):
            return BROAD  # an ancestor of the project root
        return None

    def names_working(self, path, base):
        """Whether path (read against base) is working/ itself or an ancestor of it inside the root: the only exclusion
        that keeps all of working/ out (`:!working`, `:!.` at the root). A subpath (`:!working/x.png`) leaves the rest of
        working/ in; a glob is not read (an over-report, never a miss)."""
        if self.left <= 0 or not path or VAR_OR_SUBST.search(path) or GLOB_CHARS.intersection(path):
            return False
        target_n = os.path.normcase(self.resolve(path, base))
        root_n = os.path.normcase(self.root)
        return target_n == os.path.join(root_n, WORKING_DIR) or target_n == root_n


def excludes_working(specs, cwd, reader):
    """Whether a pathspec in specs EXCLUDES all of working/ (`:!working`), which keeps a broad forced add, a glob or a
    whole-tree checkout out of it. It must name working/ itself (Reader.names_working, HB-0372): `:!working/x.png`
    excluded only that file and used to count."""
    for spec in specs:
        path, top, exclude, _literal = parse_magic(spec)
        if exclude and reader.names_working(path, reader.root if top else cwd):
            return True
    return False


def lazy_excludes(specs, cwd, reader):
    """A no-argument callable giving excludes_working(specs, cwd, reader), computed at most once per command: asked per
    pathspec it was quadratic (round-4 review N3: `git add -f . . . ...` at 99,000 characters took 4.8 s)."""
    cache = []

    def excluded():
        if not cache:
            cache.append(excludes_working(specs, cwd, reader))
        return cache[0]
    return excluded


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


def staged_from_revision(specs, cwd, reader):
    """The first pathspec a checkout / reset / restore --staged from another revision would stage working/ through:
    one under it, or (unless an exclusion keeps working/ out) the whole tree (`REV -- .`, HB-0372) or a glob that
    reaches it. A revision older than commit 8707e28 still holds working/."""
    excluded = lazy_excludes(specs, cwd, reader)
    for spec in specs:
        kind = reader.classify(spec, cwd)
        if kind == UNDER or (kind in (BROAD, GLOB) and not excluded()):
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
    excluded = lazy_excludes(specs, cwd, reader)
    for spec in specs:
        kind = reader.classify(spec, cwd)
        if kind == UNDER:
            hits.append((spec, REASON_ADD_FORCED if force else REASON_ADD_PLAIN))
        elif kind in (BROAD, GLOB) and force and not excluded():
            hits.append((spec, REASON_ADD_BROAD if kind == BROAD else REASON_ADD_GLOB))
    if force and ("--all" in flags or "A" in short) and not hits and not excluded():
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
    spec = staged_from_revision(paths, cwd, reader) if rev else None
    return [(spec, REASON_CHECKOUT)] if spec else []


def restore_hits(args, cwd, reader):
    flags, pos, after = split_args(args, ("-s", "--source"))
    staged = "--staged" in flags or "S" in short_flags(flags)
    sourced = "-s" in flags or any(f.startswith("--source") for f in flags)
    spec = staged_from_revision(pos + after, cwd, reader) if staged and sourced else None
    return [(spec, REASON_RESTORE)] if spec else []


def reset_hits(args, cwd, reader):
    flags, pos, after = split_args(args)
    if after:
        rev, paths = (pos[0] if pos else None), after
    else:
        rev, paths = (pos[0] if len(pos) >= 2 else None), pos[1:]
    if rev is None or rev.lower() in SAME_REVISIONS:
        return []
    spec = staged_from_revision(paths, cwd, reader)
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
    # HB-0372: a forced glob that can match under working/ (git globs cross /)
    ("git add -f '*.png'", "", True),
    ("git add -f *.png", "", True),
    ("git add -f '*/x.png'", "", True),
    ("git add -f '?orking/x'", "", True),
    ("git add -f '[a-z]*.md'", "", True),
    ("git add -f '*.png'", "working/sub", True),                         # from inside working
    ("git add -f '../*.png'", "src", True),                              # back up to the root
    ("git add -f ':(top)*.png'", "src", True),
    # HB-0372: an exclusion keeps working/ out only when it names working itself
    ("git add -f . ':!working/x.png'", "", True),                        # the rest of working/ goes in
    ("git add -f -A ':!working/.claude-working'", "", True),
    ("git add -f '*.png' ':!working/a.png'", "", True),
    ("git add -f . ':!work*'", "", True),                                # a glob exclusion is not read: over-report
    # HB-0372: the whole tree, or a glob, from another revision stages working/ when that revision held it
    ("git checkout 9b246fa -- .", "", True),
    ("git checkout 9b246fa .", "", True),
    ("git checkout HEAD~3 -- :/", "src", True),
    ("git reset 9b246fa -- .", "", True),
    ("git reset HEAD~1 .", "", True),
    ("git restore -s 9b246fa -S .", "", True),
    ("git restore --source=HEAD~2 --staged --worktree .", "", True),
    ("git checkout 9b246fa -- '*.png'", "", True),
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
    ("git add -f . ':!working/'", "", False),                            # a trailing slash still names working
    ("git add -f . ':(exclude,top)working'", "src", False),
    ("git add -f '*.png' ':!working'", "", False),                       # a glob, working/ excluded
    ("git add -f 'src/*.png'", "", False),                               # a glob that cannot reach working/
    ("git add -f 's*'", "", False),
    ("git add -f '?/x.png'", "", False),
    ("git add -f '*.png'", "src", False),                                # from src: src/*.png only
    ("git add -f ':(literal)*.png'", "", False),                         # literal magic: no globbing
    ("git add '*.png'", "", False),                                      # not forced: git skips the ignored ones
    ("git add -u '*.png'", "", False),
    ("git checkout -- .", "", False),                                    # from the index
    ("git checkout .", "", False),
    ("git checkout 9b246fa -- src", "", False),                          # not the whole tree
    ("git checkout 9b246fa -- .", "src", False),                         # the whole of src only
    ("git checkout 9b246fa -- . ':!working'", "", False),                # working/ excluded
    ("git reset HEAD -- .", "", False),                                  # unstaging
    ("git reset -- .", "", False),
    ("git restore --staged .", "", False),                               # no --source: unstaging
    ("git restore -s 9b246fa .", "", False),                             # work tree only
    ("git checkout 9b246fa -- 'src/*.cpp'", "", False),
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
    ("git add -f '*.png'", "", True),                                    # HB-0372: a glob, PowerShell
    ("git checkout 9b246fa -- .", "", True),
    ("git add -f . ':!working\\x.png'", "", True),
    ("git add -f . ':!working'", "", False),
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


def near_cap(head, unit, tail=""):
    """head + unit repeated as often as fits under COMMAND_MAX_CHARS + tail: the largest command G1 still reads."""
    return head + unit * ((COMMAND_MAX_CHARS - len(head) - len(tail)) // len(unit)) + tail


PERF_CASES = [
    near_cap("git add -f ", "working/x.png "),
    near_cap("git add -f ", "src/x.png "),
    near_cap("", "git add -f working/x; "),
    "git add -f working/x; " * 60000,  # past COMMAND_MAX_CHARS: skipped, not segmented
    near_cap("", "cd working; ", "git add -f x"),
    near_cap("git ", "-C a ", "add -f working/x"),
    near_cap("git add -f ", "w*/ "),
    near_cap("git add -f ", "workin?x* "),  # globs that cannot reach working/, each read against `working/`
    near_cap("git add -f ", "a"),  # one word just under the cap (HB-0372: a 290 KB word took 3.9 s before)
    near_cap("git checkout 9b246fa -- ", ". "),
    # round-4 review N3: fnmatch's translate is quadratic on an unclosed `[` (25,000 of them ran past the hook timeout,
    # voiding the W2/W3 deny of the same call), and an exclusion asked per pathspec was quadratic (4.8 s at 99,000)
    "git add -f x" + "[" * 25000 + "; rm -rf $d",
    "git add -f " + "[" * 25000,
    "git add -f *" + "[" * 25000,
    near_cap("git add -f ", "[a"),
    near_cap("git add -f ", "*[a]"),
    near_cap("git add -f ", ". "),
    near_cap("git add -f ", ". ", " ':!working'"),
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
    # the cap itself: a command one character over COMMAND_MAX_CHARS is skipped, one at it is read
    count_cap = 3
    if COMMAND_MAX_CHARS > REVIEWED_CAP_CHARS:
        failures.append("G1 COMMAND_MAX_CHARS is %d, over the reviewed %d (HB-0372)" % (COMMAND_MAX_CHARS, REVIEWED_CAP_CHARS))
    at_cap = near_cap("git add -f working/x ", " ")
    if not evaluate_shell({"tool_name": "Bash", "project_dir": FQW, "cwd": FQW, "tool_input": {"command": at_cap}}):
        failures.append("G1 skipped a command at COMMAND_MAX_CHARS (%d chars)" % len(at_cap))
    if evaluate_shell({"tool_name": "Bash", "project_dir": FQW, "cwd": FQW, "tool_input": {"command": at_cap + " "}}):
        failures.append("G1 read a command over COMMAND_MAX_CHARS")
    # glob_reaches, directly
    glob_cases = [("*", True), ("*.png", True), ("w*", True), ("working", True), ("w?rking", True),
                  ("working/x", True), ("[vw]orking/*", True), ("[!w]*", False), ("s*", False), ("src/*", False),
                  ("work", False), ("workingx", False), ("?/x", False), ("[]w]orking", True), ("[w", False)]
    count_cap += len(glob_cases)
    for pattern, want in glob_cases:
        if glob_reaches(pattern, WORKING_DIR) != want:
            failures.append("glob_reaches(%r) must be %s" % (pattern, want))
    # glob_matches (the first path part against `working`, which fnmatch did), directly
    match_cases = [("working", True), ("work*", True), ("w*", True), ("*", True), ("w?rking", True), ("*ing", True),
                   ("[a-z]orking", True), ("[!a-v]orking", True), ("[^w]orking", False), ("[]w]orking", True),
                   ("w*x", False), ("work", False), ("workingx", False), ("[w", False), ("*[", False),
                   ("w[o-o]r*", True), ("**g", True), ("[x-]orking", False), ("[-w]orking", True)]
    count_cap += len(match_cases)
    for pattern, want in match_cases:
        if glob_matches(pattern, WORKING_DIR) != want:
            failures.append("glob_matches(%r) must be %s" % (pattern, want))
    run_cases(GIT_CASES, "Bash", failures)
    run_cases(PS_CASES, "PowerShell", failures)
    for cases in (GIT_CASES, PS_CASES):
        if not any(c[2] for c in cases) or not any(not c[2] for c in cases):
            failures.append("G1 lacks a must-fire or must-not-fire case")
    count = len(GIT_CASES) + len(PS_CASES) + len(PERF_CASES) + count_cap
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
