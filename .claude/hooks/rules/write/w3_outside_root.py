"""W3 - every write stays inside the project root (RULES.md sect. 25). In ENFORCE (the user's call,
2026-09-28); W3-unresolved (a target this parser cannot resolve) is logged and never denies.

    evaluate_tool(event)   Write/Edit/MultiEdit/NotebookEdit -> [(raw_target, resolved_bad_path), ...]
    evaluate_shell(event)  Bash/PowerShell -> [("W3", (segment, verb, raw, bad)), ...]
                           plus [("W3-unresolved", (segment, verb, raw)), ...]

The root, the allow-list and path resolution live in hooklib.paths; command segmentation,
tokenizing and every delete's raw targets (a delete is a write too) in hooklib.shell."""
import os
import re
import time

from hooklib.fixtures import FQW
from hooklib.output import combine_deny, deny, excerpt
from hooklib.paths import resolve_real_prefix, w3_allowed_roots, w3_is_inside, w3_resolve
from hooklib.nested import head_command, scan_cached
from hooklib.policy import ENFORCE, MODE
from hooklib.shell import (CMD_FLAG, DELETE_VERBS, MAX_COMMAND_CHARS, VAR_OR_SUBST, brace_expand, collapse_here_strings,
                           command_word, delete_verb_targets, mask_quotes, shell_tokens, split_top_level)

MSG = {
    "W3": "Write outside the project root (user rule 2026-09-28, environment.md sect. 1.2: \"any write "
          "outside of the [project directory] is rejected\", \"Or in our case, the working directory "
          "claude has referenced\"). Rewrite the target as a path under the project root, e.g. "
          "working/.claude-working/<role>/... - or under C:\\Users\\<you>\\.claude\\ (memory, "
          "config), the one exempt location outside the root.",
    "W3-unresolved": "Write target not statically resolvable ($variable, a substitution) - W3 cannot "
          "prove it is inside or outside the project root, so it is logged, never rejected here "
          "(user rule 2026-09-28, environment.md sect. 1.2). Prefer a literal path when you can.",
}

# "copy"/"move"/"ren" added here for cmd.exe's own builtins (positional-only, no -Destination
# concept) - a segment actually typed in PowerShell never reaches this set at all, since
# verb_write_targets checks PS_WRITE_CMDLETS (which has its OWN, flag-aware "copy"/"move"/"ren"
# aliases below) FIRST whenever `powershell` is True (2026-09-28 audit fix).
WRITE_VERBS_ALL_POS = {"mkdir", "touch"}
WRITE_VERBS_LAST_POS = {"cp", "mv", "install", "ln", "copy", "move", "ren"}
TARGET_DIR_VERBS = {"cp", "mv", "install", "ln"}  # the coreutils ones, which take -t DIR (target_directory)
TARGET_DIR_LONG = "--target-directory"
TARGET_DIR_PREFIX_MIN = len("--t")  # the shortest prefix GNU getopt accepts: no other cp/mv/install/ln option starts --t
MAX_REASONS = 20  # hits a deny message spells out; the rest are counted (P5)
EXCERPT_CHARS = 200  # characters of an unparsed command quoted in its hit
# pos_greedy: whether every positional from pos_index to the end belongs to the destination
# (True), or only the single token at pos_index (False). Set-Content/Add-Content's positional
# after the path is -Value (content, not a second destination) and Out-File's is an encoding name
# - collecting "idx to end" for those three treats content that looks like a path as an extra
# write target (2026-09-28 review: `Set-Content notes.txt 'C:\...\other-repo\notes.txt'` gave a
# false-positive hit, 1 staged vs 0 live). Accepted narrower coverage: a positional comma-array AT
# the destination slot itself is read as only its first element for these three - named
# -Path/-FilePath still gets full array coverage via the "named" branch.
PS_WRITE_CMDLETS = {
    "new-item": {"dest_flags": ("-path",), "pos_index": 0, "pos_greedy": True},
    "set-content": {"dest_flags": ("-path", "-filepath"), "pos_index": 0, "pos_greedy": False},
    "add-content": {"dest_flags": ("-path", "-filepath"), "pos_index": 0, "pos_greedy": False},
    "out-file": {"dest_flags": ("-filepath", "-path"), "pos_index": 0, "pos_greedy": False},
    "copy-item": {"dest_flags": ("-destination",), "pos_index": 1, "pos_greedy": True},
    "move-item": {"dest_flags": ("-destination",), "pos_index": 1, "pos_greedy": True},
    "rename-item": {"dest_flags": ("-newname",), "pos_index": 1, "pos_greedy": True},
    "expand-archive": {"dest_flags": ("-destinationpath",), "pos_index": 1, "pos_greedy": True},
    # 2026-09-28 PowerShell write-surface audit (reviewer finding: Tee-Object, the CMDLET name, not
    # its "tee" alias, was missing entirely - `... | Tee-Object -FilePath 'C:\outside\evil.txt'`
    # gave 0 W3 hits, ENFORCED live, and could forge W4's witness store the same way). Added while
    # auditing the rest of the surface - see PS_ALIASES below for the alias names routed to these
    # same specs; New-Item -ItemType Directory, Set-Content -Stream, and cmd.exe `type/echo > f`
    # were already covered (a flag / an existing redirect) and needed no change.
    "tee-object": {"dest_flags": ("-filepath", "-literalpath"), "pos_index": 0, "pos_greedy": True},
    "export-csv": {"dest_flags": ("-path", "-literalpath"), "pos_index": 0, "pos_greedy": True},
    "export-clixml": {"dest_flags": ("-path", "-literalpath"), "pos_index": 0, "pos_greedy": True},
    "compress-archive": {"dest_flags": ("-destinationpath",), "pos_index": 1, "pos_greedy": True},
    "start-transcript": {"dest_flags": ("-path",), "pos_index": 0, "pos_greedy": True},
}
# Real PowerShell aliases/functions for several of the cmdlets above - each shares its canonical
# cmdlet's EXACT spec (same dict object, not a copy). "tee" maps to Tee-Object (single -FilePath,
# no array) here - NOT the same shape as a genuine Bash/cmd `tee`, which can duplicate output to
# several files; that stays the separate, simpler branch in verb_write_targets, reached only when
# `powershell` is False. [IO.File]::WriteAllText(...) and any other [Type]::Method(...) .NET call,
# and `cmd /c copy ...` as a WRAPPING sub-command, are deliberately left out - unbounded surface for
# a static parser, and a nested shell invocation this hook does not unwrap, respectively.
PS_ALIASES = {
    "ni": "new-item", "mkdir": "new-item", "md": "new-item",
    "sc": "set-content",
    "ac": "add-content",
    "cpi": "copy-item", "copy": "copy-item",
    "mi": "move-item", "move": "move-item",
    "ren": "rename-item", "rni": "rename-item",
    "tee": "tee-object",
}
for _alias, _canonical in PS_ALIASES.items():
    PS_WRITE_CMDLETS[_alias] = PS_WRITE_CMDLETS[_canonical]
del _alias, _canonical
# the commands whose untokenizable segment W3 denies (find_write_targets), and the marker for that target
UNREADABLE_WRITE_HEADS = frozenset(WRITE_VERBS_ALL_POS | WRITE_VERBS_LAST_POS | set(PS_WRITE_CMDLETS) | DELETE_VERBS
                                   | {"tee"})
UNREADABLE_TARGET = object()
# anything that may write: a redirection, or a write or delete verb as a word of its own (the unparsed fallbacks above)
WRITE_SIGNAL = re.compile(r">|(?<![\w.-])(?:%s)(?![\w.-])" % "|".join(
    sorted({re.escape(v) for v in (WRITE_VERBS_ALL_POS | WRITE_VERBS_LAST_POS | set(PS_WRITE_CMDLETS) | DELETE_VERBS
                                    | {"tee", "git"})}, key=len, reverse=True)), re.I)
REDIRECT_RE = re.compile(r"(\d*)(>>|>)\s*('[^']*'|\"[^\"]*\"|\S+)")
NULL_TARGETS = {"/dev/null", "nul", "$null"}


def w3_violation(raw_target, event):
    """The resolved path if `raw_target` (as typed) falls outside every allowed root, else None.
    Reads the filesystem (stat calls only, via expand_short_names/resolve_real_prefix - never a
    write) to resolve short names and any junction/symlink reparse point; never touches the
    network."""
    if not raw_target:
        return None
    roots = w3_allowed_roots(event)
    if not roots:
        return None
    target = w3_resolve(raw_target, event)
    if any(w3_is_inside(r, target) or os.path.normcase(target) == os.path.normcase(r) for r in roots):
        return None
    return target


def w3_tool_targets(tool, ti):
    if tool == "NotebookEdit":
        p = ti.get("notebook_path")
        return [p] if p else []
    if tool in ("Write", "Edit", "MultiEdit"):
        p = ti.get("file_path")
        return [p] if p else []
    return []


def evaluate_tool(event):
    """[(raw_target, resolved_bad_path), ...] - W3 over a Write/Edit/MultiEdit/NotebookEdit event."""
    tool = event.get("tool_name") or ""
    out = []
    for t in w3_tool_targets(tool, event.get("tool_input") or {}):
        bad = w3_violation(t, event)
        if bad is not None:
            out.append((t, bad))
    return out


def log_write_path_rows(event, hits, ms):
    ts = time.strftime("%Y-%m-%dT%H:%M:%S%z")
    return [{
        "ts": ts, "mode": "enforce" if "W3" in ENFORCE else MODE, "rule": "W3",
        "tool": event.get("tool_name"), "file": None, "whole": None, "n": 1,
        "lines": [], "sample": [excerpt("%s -> %s" % (raw, bad))],
        "session": event.get("session_id"), "agent": event.get("agent_id"),
        "ms": ms, "msg": MSG.get("W3", ""),
    } for raw, bad in hits]


def decide_write_path(event, hits, enforce=None):
    enforce = ENFORCE if enforce is None else enforce
    if "W3" not in enforce or not hits:
        return None
    reasons = ["W3: `%s` -> %s - %s" % (excerpt(raw), bad, MSG.get("W3", "")) for raw, bad in hits]
    return {"hookSpecificOutput": {"hookEventName": "PreToolUse", "permissionDecision": "deny",
                                   "permissionDecisionReason": " | ".join(reasons)}}


# PowerShell switch parameters (take no value) seen on the cmdlets in PS_WRITE_CMDLETS. Any OTHER
# "-Flag" is assumed to consume the next token as ITS value (the common case for a PS parameter,
# e.g. `-ItemType Directory`) so that value is never mistaken for a positional destination.
PS_SWITCH_FLAGS = {"-force", "-recurse", "-whatif", "-confirm", "-verbose", "-passthru",
                    "-noclobber", "-append", "-nonewline", "-directory", "-file"}

# 2026-09-28 PowerShell write-surface audit (reviewer-requested, after the Tee-Object gap):
# ALREADY COVERED, no change: `New-Item -ItemType Directory` (a flag on New-Item, already listed);
#   `Set-Content -Stream <name>` (an ADS of an already-checked path, not a second path); cmd.exe
#   `type f > out` / `echo x > out` (a real redirect regardless of verb, find_redirects catches it).
# ADDED: Tee-Object (priority fix) + Export-Csv, Export-Clixml, Compress-Archive -DestinationPath,
#   Start-Transcript -Path, plus PS_ALIASES (ni/mkdir/md, sc, ac, cpi/copy, mi/move, ren/rni, tee) -
#   these used to fall through to the cruder "last positional is the destination" branches, or (for
#   `cp`/`mv` used as a PS alias with a NAMED -Destination) never reached the flag-aware parsing at
#   all.
# LEFT OUT: `[IO.File]::WriteAllText(...)` and any other [Type]::Method(...) .NET call - unbounded
#   surface for a static parser, effectively arbitrary code execution, same stance as an
#   unresolvable $variable target; `cmd /c copy ...` as a WRAPPING sub-command - not unwrapped and
#   re-parsed (a general nested-shell limitation, not specific to copy/move/ren).


def ps_write_targets(toks):
    """[dest_token, ...] for a PowerShell write cmdlet invocation - possibly several: a dest flag's
    value is PowerShell array-typed (`-Path 'a','b'`), so once shell_tokens has comma-split it into
    consecutive tokens, EVERY one up to the next flag belongs to it, not just the first (security
    fix, 2026-09-28 review: returning only the first silently dropped later array elements from
    W3's own root check - `New-Item -Path '<in-root>\\a','C:\\x\\b'` gave 0 hits). Named
    -Path/-Destination/... wins; else the cmdlet's own positional destination slot (see
    PS_WRITE_CMDLETS).

    Second security fix, 2026-09-28 re-review: the COLON form (`-Path:'a','b'`, no space before the
    first value) only ever added that one `m.group(2)` value and never ran the "collect every
    following non-flag token" loop the space form uses - so `New-Item -Path:'<in-root>\\a',
    'C:\\x\\evil.txt'` still gave 0 hits even after the first fix above. Fixed by running the SAME
    collect-loop after a colon match too, seeded with its captured (quote-stripped) value first.

    Third security fix, 2026-09-28 re-review (hotfix2 review): `-Path:@(...)`, an @()-wrapped array
    attached directly to the colon, evades both fixes above. expand_ps_commas turns "@(" into spaces
    before tokenizing, so the token that reaches here is a BARE `-Path:` with nothing after the
    colon - matching neither the colon-value regex nor a plain "-path", so it fell into the
    "unrecognized flag, discard its value" branch, silently eating the first array element.  Fixed
    by also recognizing a bare trailing-colon token and mapping it to the same flag name; once
    `base_flag` reads "-path" either way, the existing dest_flags branch and its collect-loop
    (already fixed above) handle it identically to every other form."""
    spec = PS_WRITE_CMDLETS.get(toks[0].lower())
    if spec is None:
        return []
    named = []
    positionals = []
    i = 1
    while i < len(toks):
        t = toks[i]
        tl = t.lower()
        m = re.match(r"^(-[a-z]+):(.+)$", t, re.I)
        bare_colon = re.match(r"^(-[a-z]+):$", t, re.I)
        base_flag = (m.group(1).lower() if m else
                     (bare_colon.group(1).lower() if bare_colon else
                      (tl if tl.startswith("-") else None)))
        if base_flag:
            if base_flag in spec["dest_flags"]:
                if m:
                    value = m.group(2)
                    if len(value) >= 2 and value[0] == value[-1] and value[0] in ("'", '"'):
                        value = value[1:-1]
                    named.append(value)
                j = i + 1
                while j < len(toks) and not toks[j].startswith("-"):
                    named.append(toks[j])
                    j += 1
                i = j - 1
            elif not m and base_flag not in PS_SWITCH_FLAGS and i + 1 < len(toks) \
                    and not toks[i + 1].startswith("-"):
                i += 1  # an unrecognized flag's own value - skip it too, not a positional
            i += 1
            continue
        positionals.append(t)
        i += 1
    if named:
        return named
    idx = spec["pos_index"]
    # Fourth security fix (hotfix2's final review, 2026-09-28, pre-existing - identical in the live
    # hook this was copied from): a POSITIONAL comma-array (no flag at all), e.g.
    # `New-Item 'C:\a','C:\x\evil'` or `Copy-Item x 'C:\a','C:\x\evil'`, checked only
    # positionals[idx] - the single element AT the destination's slot - never the rest of the array
    # sitting right after it in the SAME positionals list (every comma-split element that is not
    # itself a flag's value already lands in `positionals`, in order). Fixed by returning every
    # positional from `idx` to the end - but ONLY for cmdlets where nothing else ever follows the
    # destination positionally (see pos_greedy below).
    #
    # Fifth security fix, correcting the fourth (2026-09-28 re-review, false positive): Set-Content
    # and Add-Content DO place something after their destination positional - -Value, arbitrary
    # content, not a second destination - and Out-File's is an encoding name. The fourth fix's
    # blanket "idx to end" wrongly treated that content as an extra destination, e.g.
    # `Set-Content notes.txt 'C:\...\other-repo\notes.txt'` fired a hit with nothing live. Fixed
    # with the pos_greedy flag on PS_WRITE_CMDLETS: greedy (idx-to-end) only where nothing follows
    # the destination positionally; the other three read just the single token at idx.
    if idx >= len(positionals):
        return []
    if spec.get("pos_greedy", True):
        return positionals[idx:]
    return [positionals[idx]]


def find_redirects(seg):
    """[(op, target), ...] for every real, UNQUOTED file redirect in `seg` - `2>&1` fd dups, null
    targets (/dev/null, NUL, $null), and a `>` that only appears inside a quoted string (an argument
    to `echo`, say) are all excluded."""
    out = []
    masked = mask_quotes(seg)
    for m in REDIRECT_RE.finditer(masked):
        op = (m.group(1) or "") + m.group(2)
        raw = seg[m.start(3):m.end(3)]  # the REAL text at this span, not the masked placeholder
        if re.match(r"^&\d+$", raw):
            continue
        quoted = len(raw) >= 2 and raw[0] == raw[-1] and raw[0] in ("'", '"')
        t = raw[1:-1] if quoted else raw.rstrip(")]};,")  # an unquoted target's trailing shell
        # punctuation - `2>/dev/null)` closing a subshell - is never part of the actual filename
        if t.lower() in NULL_TARGETS:
            continue
        out.append((op, t))
    return out


def target_directory(toks):
    """The directory of a coreutils target-directory option (cp, mv, install, ln), or None (item 7: the last positional is
    a source then, and the real destination went unjudged). A short-option cluster holding `t` takes DIR as the rest of
    the word or the next word (`-t DIR`, `-tDIR`, `-rt DIR`, `-vt/c/x`); a long option is any prefix of
    `--target-directory` from TARGET_DIR_PREFIX_MIN characters (`--targ`, `--target-dir=DIR`)."""
    for k in range(1, len(toks)):
        t = toks[k]
        if t == "--":
            return None
        if t.startswith("--"):
            name, eq, value = t.partition("=")
            if len(name) >= TARGET_DIR_PREFIX_MIN and TARGET_DIR_LONG.startswith(name):
                if eq:
                    return value
                return toks[k + 1] if k + 1 < len(toks) else None
            continue
        if len(t) > 1 and t[0] == "-" and "t" in t:
            rest = t[t.index("t") + 1:]
            if rest:
                return rest
            return toks[k + 1] if k + 1 < len(toks) else None
    return None


def verb_write_targets(seg, powershell=False):
    """[(verb, target), ...] for mkdir/touch/cp/mv/install/ln/tee (incl. aliases - PS_ALIASES), git
    worktree add, git clone with an explicit destination, and the PowerShell write cmdlets - every
    OTHER statically-visible write destination besides a redirect or a delete (find_delete_hits
    already covers those). `powershell` passes straight through to shell_tokens (see its docstring)
    AND, since 2026-09-28, gates which branch several overloaded verb names resolve to:
    `copy`/`move`/`ren`/`tee` are real PowerShell aliases (Copy-Item/Move-Item/Rename-Item/
    Tee-Object, each flag-aware - e.g. -Destination) as well as separate cmd.exe builtins or a
    genuine Bash/coreutils tool (positional-only, and for `tee`, able to write several files at
    once) - so PS_WRITE_CMDLETS is checked FIRST whenever `powershell` is True, before any of these
    names could instead match the cruder positional-only branches below. Security note, 2026-09-28
    review: a PowerShell comma-array write target (e.g. `New-Item -Path 'a','b'`) MUST be split here
    too, or its second element bypasses W3's root check entirely - this was live for one review
    cycle."""
    toks = shell_tokens(seg, powershell)
    if not toks:
        return []
    head_l = command_word(toks[0], powershell)  # `/bin/cp`, `\cp` and `c"p"` are cp (P4)
    if powershell and head_l in PS_WRITE_CMDLETS:
        return [(toks[0], t) for t in ps_write_targets(toks)]
    positionals = [t for t in toks[1:] if not t.startswith("-") and not CMD_FLAG.match(t)]
    out = []
    if head_l in WRITE_VERBS_ALL_POS:
        out.extend((toks[0], p) for p in positionals)
    elif head_l in WRITE_VERBS_LAST_POS:
        directory = target_directory(toks) if head_l in TARGET_DIR_VERBS else None
        if directory is not None:
            out.append((toks[0], directory))  # `cp -t DIR a b`: DIR is the destination, every positional a source
        elif positionals:
            out.append((toks[0], positionals[-1]))
    elif head_l == "tee":
        out.extend((toks[0], p) for p in positionals)
    elif head_l == "git":
        if len(toks) >= 3 and toks[1].lower() == "worktree" and toks[2].lower() == "add":
            args = [t for t in toks[3:] if not t.startswith("-")]
            if args:
                out.append(("git worktree add", args[0]))
        elif len(toks) >= 2 and toks[1].lower() == "clone":
            args = [t for t in toks[2:] if not t.startswith("-")]
            if len(args) >= 2:
                out.append(("git clone", args[1]))
    elif head_l in PS_WRITE_CMDLETS:
        for t in ps_write_targets(toks):
            out.append((toks[0], t))
    return out


def find_write_targets(cmd, powershell=False):
    """[(segment, verb, raw_target), ...] for every statically-visible write destination in `cmd`:
    redirects, tee, cp/mv/install/ln/mkdir/touch, the PowerShell write cmdlets, `git worktree add`,
    `git clone` with an explicit destination, and every delete target - ALL of them, via
    delete_verb_targets, not just find_delete_hits' W2 VIOLATIONS, since a delete W2 considers fully
    qualified can still resolve outside the project root (a delete is a write too - W2 covers HOW it
    must be written; W3 covers WHERE). Not covered: files a program writes on its own (MSBuild temp
    files, pip, git internals) and a write inside `python -c "..."` - see RULES.md. `powershell`
    (from the event's own tool_name) is passed to BOTH delete_verb_targets and verb_write_targets -
    a live W3 bypass, 2026-09-28 review: a comma-array's later elements (`Remove-Item -LiteralPath
    'in-root\\a','C:\\Windows\\System32\\evil.dll'`, `New-Item -Path 'in-root\\a','C:\\x\\b'`) went
    unchecked when only find_delete_hits (W2) had powershell threaded through, since W3 walks the
    SAME command through its own, separate calls to these two functions."""
    out = []
    for seg in split_top_level(cmd, powershell=powershell):
        shown = seg.strip()  # once per segment: per hit it was quadratic in the target count
        d = delete_verb_targets(seg, powershell)
        if d is not None:
            verb, targets, _is_recursive = d
            for t in targets:
                out.append((shown, verb, t))
        for op, tgt in find_redirects(seg):
            out.append((shown, op, tgt))
        writes = verb_write_targets(seg, powershell)
        for verb, tgt in writes:
            out.append((shown, verb, tgt))
        if d is None and not writes and shell_tokens(seg, powershell) is None:
            collapsed = collapse_here_strings(seg) if powershell else seg
            if collapsed != seg and shell_tokens(collapsed, powershell) is not None:
                # a here-string's quotes were the only trouble: judge the segment with its body as one argument
                out.extend((shown, verb, tgt) for verb, tgt in verb_write_targets(collapsed, powershell))
                d2 = delete_verb_targets(collapsed, powershell)
                out.extend((shown, d2[0], t) for t in (d2[1] if d2 else []))
                continue
            head = head_command(seg, powershell)
            if head in UNREADABLE_WRITE_HEADS:
                # a write whose words this parser cannot read (`cp a /c/outside/a" "b`): its target cannot be judged,
                # so it is denied, as W2 denies an unreadable delete (round-5 re-review item 2)
                out.append((shown, head, UNREADABLE_TARGET))
    return out


def evaluate_shell(event):
    """[(rule_id, detail), ...]: 'W3' (detail is (segment, verb, raw_target, resolved_bad_path)) for
    a statically-resolvable target outside every allowed root, 'W3-unresolved' (detail is (segment,
    verb, raw_target), always log-only, NEVER a candidate for ENFORCE regardless of its contents) for
    a target this parser cannot resolve ($var, a substitution) - W2 already handles an unresolvable
    delete target, and blocking every $var redirect would be worse than missing some."""
    hits = []
    tool = event.get("tool_name") or ""
    if tool not in ("Bash", "PowerShell"):
        return hits
    cmd = (event.get("tool_input") or {}).get("command") or ""
    if not cmd:
        return hits
    powershell = tool == "PowerShell"
    if len(cmd) > MAX_COMMAND_CHARS:
        # past this the parse could outrun the hook timeout, which allows the call (round-5 review item 5)
        if WRITE_SIGNAL.search(cmd):
            hits.append(("W3", (cmd[:EXCERPT_CHARS], "(oversized)", "(not judged)",
                                "a write in a command over %d characters, too long to judge" % MAX_COMMAND_CHARS)))
        return hits
    judge_writes(cmd, powershell, event, hits)  # the typed command first: a fault in the nested reader cannot lose it
    try:
        for code in scan_cached(cmd, powershell).codes:  # then each piece of literal code nested in it (round 4)
            judge_writes(code.text, code.powershell, event, hits)
    except Exception:
        # item 5: the nested reader or a nested judgement failed; the typed command was judged already, and any write
        # in the text denies (round-5 review item 6, re-review item 3: the nested loop sits inside the try, as in W2)
        if not any(r == "W3" for r, _ in hits) and WRITE_SIGNAL.search(cmd):
            hits.append(("W3", (cmd[:EXCERPT_CHARS], "(nested)", "(not judged)",
                                "a write in a command whose nested code could not be read")))
    return hits


def judge_writes(text, powershell, event, hits):
    """Append the W3 / W3-unresolved hits of one command string to hits. A Bash target is judged in each of its brace
    expansions (`/c/root/{a,../../x}` writes /c/x too: P1)."""
    for seg, verb, written in find_write_targets(text, powershell):
        if written is UNREADABLE_TARGET:
            hits.append(("W3", (seg, verb, "(not judged)", "a write in a segment this parser cannot tokenize")))
            continue
        for raw in ([written] if powershell else brace_expand(written)):
            if VAR_OR_SUBST.search(raw):
                hits.append(("W3-unresolved", (seg, verb, raw)))
                continue
            bad = w3_violation(raw, event)
            if bad is not None:
                hits.append(("W3", (seg, verb, raw, bad)))


def log_shell_rows(event, hits, ms):
    ts = time.strftime("%Y-%m-%dT%H:%M:%S%z")
    rows = []
    for rid, detail in hits:
        if rid == "W3":
            seg, verb, raw, bad = detail
            sample = [excerpt("%s -> %s (resolves outside root: %s)" % (verb, raw, bad))]
        else:  # W3-unresolved
            seg, verb, raw = detail
            sample = [excerpt("%s -> %s (unresolvable, not judged)" % (verb, raw))]
        rows.append({
            "ts": ts, "mode": "enforce" if rid in ENFORCE else MODE, "rule": rid,
            "tool": event.get("tool_name"), "file": None, "whole": None, "n": 1,
            "lines": [], "sample": sample,
            "session": event.get("session_id"), "agent": event.get("agent_id"),
            "ms": ms, "msg": MSG.get(rid, ""),
        })
    return rows


def decide_shell(event, hits, enforce=None):
    """The PreToolUse deny for the shell hits once "W3" is enforced, or None. W3-unresolved NEVER
    denies, even if ENFORCE somehow contained that exact string - it is excluded unconditionally,
    not just by ENFORCE's current contents."""
    enforce = ENFORCE if enforce is None else enforce
    denied = [(rid, detail) for rid, detail in hits if rid in enforce and rid != "W3-unresolved"]
    if not denied:
        return None
    reasons = []
    for rid, detail in denied[:MAX_REASONS]:
        seg, _verb, raw, bad = detail
        reasons.append("W3: `%s` -> %s (resolves to %s, outside the allowed roots)" % (excerpt(seg), raw, bad))
    if len(denied) > MAX_REASONS:
        reasons.append("... and %d more" % (len(denied) - MAX_REASONS))
    return deny(" | ".join(reasons) + " - " + MSG["W3"])  # the message once, not per hit (P5)


def log_rows(event, tool_hits, shell_hits, ms):
    return log_write_path_rows(event, tool_hits, ms) + log_shell_rows(event, shell_hits, ms)


def decide(event, tool_hits, shell_hits, enforce=None):
    """One deny for this call: the tool side and the shell side (a call only ever has one)."""
    return combine_deny(decide_write_path(event, tool_hits, enforce) if tool_hits else None,
                        decide_shell(event, shell_hits, enforce) if shell_hits else None)


W3_ROOT = FQW  # C:\Users\ShadowEvil\source\Helbreath-SDL\Helbreath
W3_ROOT_POSIX = W3_ROOT.replace("C:\\", "/c/").replace("\\", "/")

# W3 tool cases: (tool, tool_input, must fire)
W3_TOOL_CASES = [
    ("Write", {"file_path": W3_ROOT + "\\working\\.claude-working\\pm\\x.md"}, False),
    ("Edit", {"file_path": W3_ROOT + "\\CLAUDE.md"}, False),
    ("Write", {"file_path": "C:\\snap-f1\\x.md"}, True),
    ("Write", {"file_path": "C:\\Users\\SHADOW~1\\AppData\\Local\\Temp\\x.md"}, True),
    ("NotebookEdit", {"notebook_path": "C:\\Users\\ShadowEvil\\.claude\\projects\\foo\\memory\\x.ipynb"}, False),
    ("NotebookEdit", {"notebook_path": "C:\\Users\\ShadowEvil\\.claude\\hooks\\x.ipynb"}, False),  # whole .claude/
    ("MultiEdit", {"file_path": W3_ROOT + "\\src\\shared\\x.h"}, False),
    ("Write", {"file_path": "src\\client\\x.cpp"}, False),  # relative, resolves under cwd==root
]

# W3 shell cases: (command, must fire)
W3_SHELL_CASES = [
    ("mkdir " + W3_ROOT + "\\working\\newdir", False),          # under working/, absolute
    ("mkdir working\\newdir", False),                            # under working/, relative to cwd==root
    ("mkdir /c/SHADOW~1", True),
    ("echo x > C:\\x.txt", True),
    # round 4: literal shell code nested in a command is judged like a typed one (hooklib.nested)
    ("bash -c 'echo x > C:\\x.txt'", True),
    ("eval 'echo x > C:\\x.txt'", True),
    ("printf 'echo x > C:\\\\x.txt\\n' | bash", True),
    ("sudo mkdir /c/SHADOW~1", True),
    ("bash -c 'echo x > " + W3_ROOT + "\\working\\x.txt'", False),
    ("bash -c 'echo hi'", False),
    ("printf 'echo x > C:\\\\x.txt\\n'", False),                # nothing reads it as code
    ("echo x > /dev/null", False),                              # (was glued into the comment above: never ran)
    ("echo x 2>$null", False),
    ("echo x 2>&1", False),
    ("(echo x) 2>/dev/null)", False),  # audit finding, 2026-09-28: a subshell's trailing ) is not part of the target
    ('echo "> C:\\x" > ' + W3_ROOT + '\\working\\.claude-working\\pm\\safe.txt', False),
    ("cp " + W3_ROOT + "\\working\\a C:\\tmp\\b", True),
    ("cp C:\\tmp\\a " + W3_ROOT + "\\working\\.claude-working\\pm\\b", False),  # INTO the root
    ("New-Item -ItemType Directory C:\\foo", True),
    ("Copy-Item x -Destination D:\\y", True),
    ("Out-File -FilePath ..\\..\\x.txt", True),                  # climbs above the root
    ("git worktree add .claude/worktrees/x", False),
    ("git worktree add ../outside", True),
    ("rm -rf /c/snap-f1", True),                                 # a fully-qualified (W2-clean) delete, outside root
    ("rm -rf " + W3_ROOT.replace("C:\\", "/c/").replace("\\", "/") + "/working/.claude-working/pm/x", False),
    ("cat C:\\x", False),
    ("Get-Content C:\\x", False),
    ("powershell -File src/tools/scripts/backup.ps1 purge -Set all", False),
    ("& \"C:\\Program Files\\Microsoft Visual Studio\\18\\Community\\MSBuild\\Current\\Bin\\MSBuild.exe\" "
     "helbreath.slnx /p:Configuration=Debug", False),
    ("Write-Host \"writing to $env:TEMP\\x.txt now\" > " + W3_ROOT + "\\working\\.claude-working\\pm\\log.txt",
     False),  # the redirect target is fine; the $env: text is just an echoed string, not a redirect
    # W2 hotfix, 2026-09-29 (shared parser): a write behind a compound-command keyword or after a
    # heredoc operator was never read; a heredoc body is still data
    ("for f in a b; do cp x C:\\outside\\y; done", True),                       # loop body
    ("if true; then rm -f C:/outside/y; fi", True),                             # then body
    ("cat <<'EOF' | tee C:\\outside\\y.txt\nbody\nEOF", True),                  # rest of the opener's line
    ('grep -n "<<EOF" f.txt\ncp x C:\\outside\\y', True),                        # a quoted << is no heredoc
    ("cat > " + W3_ROOT + "\\working\\.claude-working\\pm\\x.sh <<'EOF'\ncp x C:\\outside\\y\n"
     "rm -f C:\\outside\\z\nEOF", False),                                       # writes only in the body
    ("for f in a b; do cp x " + W3_ROOT + "\\working\\y; done", False),         # loop body, in the root
    # round 5 (HB-0373): item 7, `-t DIR` is the destination of cp / mv / install / ln
    ("cp -t /c/outside a", True),
    ("cp -t/c/outside a b", True),
    ("mv --target-directory=/c/outside a b", True),
    ("mv --target-directory /c/outside a", True),
    ("install -t C:\\outside a", True),
    ("cp -t " + W3_ROOT + "\\working /c/outside", False),                        # the positional is a source
    ("mv -t " + W3_ROOT + "\\working\\x a b", False),
    # round-5 review item 1: a short-option cluster holding t, and any --target-directory prefix
    ("cp -rt /c/outside a", True),
    ("cp -vt/c/outside a", True),
    ("ln -st /c/outside a", True),
    ("cp --target-dir=/c/outside a", True),
    ("mv --targ /c/outside a", True),
    ("cp -rt " + W3_ROOT_POSIX + "/working /c/outside", False),
    ("cp --target-dir=" + W3_ROOT_POSIX + "/working /c/outside", False),
    ("cp -r a " + W3_ROOT_POSIX + "/working/b", False),                          # no t in the cluster: last positional
    # round-5 re-review item 2: a write segment that does not tokenize is denied (its target cannot be judged)
    ("cp a /c/outside/a\" \"b", True),
    ("mkdir /c/outside/a\" \"b", True),
    ("touch /c/outside/a\" \"b", True),
    ("sudo cp a /c/outside/a\" \"b", True),
    ("tee /c/outside/a\" \"b", True),
    ("echo a\" \"b", False),                                                     # no write verb
    ("ls /c/outside/a\" \"b", False),
    # round-5 review item 5: a command past MAX_COMMAND_CHARS is not parsed; a write signal in it denies
    ("echo " + "a" * MAX_COMMAND_CHARS + " > " + W3_ROOT_POSIX + "/working/x", True),
    ("echo " + "a" * MAX_COMMAND_CHARS, False),
    # P4: the command word as the shell finds it
    ("/bin/cp a /c/outside", True),
    ("\\cp a /c/outside", True),
    ("c\"p\" a /c/outside", True),
    ("/bin/cp /c/outside " + W3_ROOT + "\\working\\x", False),
    # P1: each brace expansion of a target is judged
    ("cp a " + W3_ROOT_POSIX + "/{x,../../../../outside}", True),
    ("echo x > " + W3_ROOT_POSIX + "/{x,../../../../outside}", True),
    ("cp a " + W3_ROOT_POSIX + "/working/{x,y}", False),
    # item 4: the wider wrapper list reaches W3 too
    ("setsid cp a /c/outside", True),
    ("su -c 'cp a /c/outside' root", True),
    ("setsid cp a " + W3_ROOT_POSIX + "/working/x", False),
]

# PowerShell comma-array destinations, tested with tool_name=PowerShell. A MODULE-LEVEL counted
# list, not an inline tuple in self_test() - review finding, 2026-09-28: an inline case is invisible
# to this function's own printed self-test count. Covers both security fixes: the SPACE form
# regression pair, and the COLON form (`-Path:'a','b'`, no space before the first value) with the
# out-of-root element in first/middle/last array position, plus the must-NOT-fire controls (every
# element in-root; a `-Force:$true` boolean switch must never be mistaken for a target).
W3_PS_COMMA_CASES = [
    # space form (first fix, 2026-09-28 review)
    ("Remove-Item -LiteralPath '" + W3_ROOT + "\\working\\a.png','C:\\Windows\\System32\\evil.dll'", True),
    ("New-Item -Path '" + W3_ROOT + "\\working\\a','C:\\x\\b'", True),
    # colon form (second fix, 2026-09-28 re-review) - Remove-Item (shared delete_verb_targets)
    ("Remove-Item -LiteralPath:'C:\\x\\evil.txt','" + W3_ROOT + "\\a','" + W3_ROOT + "\\b'", True),  # evil FIRST
    ("Remove-Item -LiteralPath:'" + W3_ROOT + "\\a','C:\\x\\evil.txt','" + W3_ROOT + "\\b'", True),  # evil MIDDLE
    ("Remove-Item -LiteralPath:'" + W3_ROOT + "\\a','" + W3_ROOT + "\\b','C:\\x\\evil.txt'", True),  # evil LAST
    ("Remove-Item -LiteralPath:'" + W3_ROOT + "\\a','" + W3_ROOT + "\\b','" + W3_ROOT + "\\c'", False),  # all in-root
    ("Remove-Item -Force:$true -LiteralPath 'C:\\x\\evil.txt'", True),  # -Force:$true must not eat the real target
    # colon form - New-Item (ps_write_targets)
    ("New-Item -Path:'C:\\x\\evil.txt','" + W3_ROOT + "\\a','" + W3_ROOT + "\\b'", True),  # evil FIRST
    ("New-Item -Path:'" + W3_ROOT + "\\a','C:\\x\\evil.txt','" + W3_ROOT + "\\b'", True),  # evil MIDDLE
    ("New-Item -Path:'" + W3_ROOT + "\\a','" + W3_ROOT + "\\b','C:\\x\\evil.txt'", True),  # evil LAST
    ("New-Item -Path:'" + W3_ROOT + "\\a','" + W3_ROOT + "\\b','" + W3_ROOT + "\\c'", False),  # all in-root
    ("New-Item -Path 'C:\\x\\evil.txt' -Force:$true", True),  # trailing -Force:$true, still caught
    # @()-wrapped colon form (third fix, 2026-09-28 hotfix2 review): "@(" is stripped to spaces by
    # expand_ps_commas BEFORE tokenizing, so `-Path:@(...)` reaches this function as a bare `-Path:`
    # token with nothing after the colon.
    ("New-Item -Path:@('C:\\x\\evil.txt','" + W3_ROOT + "\\a')", True),                # evil FIRST, @(...)
    ("New-Item -Path:@('" + W3_ROOT + "\\a','C:\\x\\evil.txt')", True),                # evil LAST, @(...)
    ("New-Item -Path:@('" + W3_ROOT + "\\a','" + W3_ROOT + "\\b')", False),            # all in-root, @(...)
    ("Copy-Item x -Destination:@('C:\\x\\evil.txt','" + W3_ROOT + "\\a')", True),       # -Destination:@(...)
    ("Set-Content -FilePath:@('C:\\x\\evil.txt','" + W3_ROOT + "\\a')", True),          # -FilePath:@(...)
    ("New-Item -Path: 'C:\\x\\evil.txt','" + W3_ROOT + "\\a'", True),                  # colon, THEN a space
]

# Fourth fix's cases (hotfix2's final review, pre-existing bug, identical in the live hook): a
# POSITIONAL comma-array (no flag at all) checked only positionals[idx], the FIRST element, never
# the rest of the array. Generated for every pos_greedy=True PS_WRITE_CMDLETS entry - evil element
# first/middle/last in a 3-element array, plus an all-in-root control - appended onto
# W3_PS_COMMA_CASES.
_EVIL = "C:\\x\\evil.txt"
for _cmdlet in sorted(PS_WRITE_CMDLETS):
    if not PS_WRITE_CMDLETS[_cmdlet].get("pos_greedy", True):
        continue  # Set-Content/Add-Content/Out-File: see the pos_greedy=False cases below instead
    _prefix = "x " if PS_WRITE_CMDLETS[_cmdlet]["pos_index"] == 1 else ""
    for _evil_pos in (0, 1, 2):
        _elems = [W3_ROOT + "\\a", W3_ROOT + "\\b", W3_ROOT + "\\c"]
        _elems[_evil_pos] = _EVIL
        _arr = ",".join("'" + _e + "'" for _e in _elems)
        W3_PS_COMMA_CASES.append((_cmdlet + " " + _prefix + _arr, True))
    _elems_ok = [W3_ROOT + "\\a", W3_ROOT + "\\b", W3_ROOT + "\\c"]
    _arr_ok = ",".join("'" + _e + "'" for _e in _elems_ok)
    W3_PS_COMMA_CASES.append((_cmdlet + " " + _prefix + _arr_ok, False))  # all in-root, must not fire

# Fifth fix's cases (2026-09-28 re-review, false positive in the fourth fix): Set-Content,
# Add-Content and Out-File place something other than a destination right after their positional
# path - -Value content, or an encoding name - so a token there must NEVER be read as an extra
# write target even when it looks like an out-of-root path. Exact reported repro plus the
# coordinator's required permanent must-not-fire shapes.
W3_PS_COMMA_CASES.append(
    ("Set-Content notes.txt 'C:\\Users\\ShadowEvil\\other-repo\\notes.txt'", False)
)
W3_PS_COMMA_CASES.append(
    ("Set-Content " + W3_ROOT + "\\a.txt 'C:\\x\\outside-looking.txt'", False)
)
W3_PS_COMMA_CASES.append(
    ("Add-Content " + W3_ROOT + "\\a.txt 'C:\\x\\outside-looking.txt'", False)
)
W3_PS_COMMA_CASES.append(
    ("Out-File " + W3_ROOT + "\\a.txt utf8", False)
)
# sanity: the destination slot itself is still read for these three, single value (not an array)
W3_PS_COMMA_CASES.append(("Set-Content 'C:\\x\\evil.txt'", True))
W3_PS_COMMA_CASES.append(("Set-Content '" + W3_ROOT + "\\a.txt'", False))

# 2026-09-28 PowerShell write-surface audit: NAMED-flag and POSITIONAL must-fire cases, plus an
# in-root must-not-fire control, for every cmdlet/alias added this pass (the reviewer's own repro
# shape, e.g. `Tee-Object -FilePath 'C:\outside\evil.txt'`, ENFORCED live).
W3_PS_AUDIT_CASES = []
for _cmdlet in ("tee-object", "export-csv", "export-clixml", "compress-archive",
                 "start-transcript", "ni", "mkdir", "md", "sc", "ac", "cpi", "copy", "mi", "move",
                 "ren", "rni", "tee"):
    _spec = PS_WRITE_CMDLETS[_cmdlet]
    _flag = _spec["dest_flags"][0]
    _prefix = "x " if _spec["pos_index"] == 1 else ""
    W3_PS_AUDIT_CASES.append((_cmdlet + " " + _prefix + _flag + " 'C:\\x\\evil.txt'", True))
    W3_PS_AUDIT_CASES.append((_cmdlet + " " + _prefix + "'C:\\x\\evil.txt'", True))
    W3_PS_AUDIT_CASES.append((_cmdlet + " " + _prefix + "'" + W3_ROOT + "\\a.txt'", False))
del _cmdlet, _spec, _flag, _prefix
W3_PS_AUDIT_CASES.append(("Tee-Object -FilePath 'C:\\outside\\evil.txt'", True))
W3_PS_AUDIT_CASES.append(
    ("Tee-Object -FilePath '" + W3_ROOT + "\\.claude\\hooks\\review_stamps_witness.jsonl'", False)
)
# cmd.exe-style copy/move/ren (positional only, NOT PowerShell)
W3_CMD_EXE_CASES = [
    ("copy a.txt C:\\x\\evil.txt", True), ("copy a.txt " + W3_ROOT + "\\a.txt", False),
    ("move a.txt C:\\x\\evil.txt", True), ("move a.txt " + W3_ROOT + "\\a.txt", False),
    ("ren a.txt C:\\x\\evil.txt", True), ("ren a.txt " + W3_ROOT + "\\a.txt", False),
]


def run_self_test():
    """(case count, [failure, ...]) for W3."""
    import subprocess
    failures = []
    # W3: writes/deletes stay inside the project root (cwd stands in for CLAUDE_PROJECT_DIR here)
    if "W3" not in MSG or "W3-unresolved" not in MSG:
        failures.append("W3 missing a message")
    for tool, ti, want in W3_TOOL_CASES:
        ev4 = {"tool_name": tool, "cwd": W3_ROOT, "tool_input": ti}
        got = bool(evaluate_tool(ev4))
        if got != want:
            failures.append("W3 (tool) must %s: %s %r" % ("fire" if want else "not fire", tool, ti))
    if not any(c[2] for c in W3_TOOL_CASES) or not any(not c[2] for c in W3_TOOL_CASES):
        failures.append("W3 (tool) lacks a must-fire or must-not-fire case")
    for cmd, want in W3_SHELL_CASES:
        ev5 = {"tool_name": "Bash", "cwd": W3_ROOT, "tool_input": {"command": cmd}}
        got = any(r == "W3" for r, _ in evaluate_shell(ev5))
        if got != want:
            failures.append("W3 (shell) must %s: %r" % ("fire" if want else "not fire", cmd[:90]))
    if not any(c[1] for c in W3_SHELL_CASES) or not any(not c[1] for c in W3_SHELL_CASES):
        failures.append("W3 (shell) lacks a must-fire or must-not-fire case")
    for cmd, want in W3_PS_HERE_STRING_CASES:
        ev = {"tool_name": "PowerShell", "cwd": W3_ROOT, "tool_input": {"command": cmd}}
        if any(r == "W3" for r, _ in evaluate_shell(ev)) != want:
            failures.append("W3 (PowerShell here-string) must %s: %r" % ("fire" if want else "not fire", cmd[:90]))
    failures.extend(fail_open_failures())
    failures.extend(deny_size_failures())
    # round 4: a wrapper's / xargs's nested code stops before the outer command's redirections
    ev_xargs = {"tool_name": "Bash", "cwd": W3_ROOT, "tool_input": {"command": "ls | xargs md5sum 2>&1 | sort"}}
    if any(r == "W3-unresolved" for r, _ in evaluate_shell(ev_xargs)):
        failures.append("W3: xargs's nested code took the outer `2>` (W3-unresolved on $XARGS_INPUT)")
    # security fix, 2026-09-28 review (+ colon-form re-review, same date): a PowerShell comma-array's
    # OTHER elements must not bypass W3's root check, in either the space form or the colon form.
    # Cases live in the counted W3_PS_COMMA_CASES list above. tool_name=PowerShell is what actually
    # gates the split.
    for cmd, want in W3_PS_COMMA_CASES:
        ev_bypass = {"tool_name": "PowerShell", "cwd": W3_ROOT, "tool_input": {"command": cmd}}
        hits_bypass = evaluate_shell(ev_bypass)
        got = any(r == "W3" for r, _ in hits_bypass)
        if got != want:
            failures.append("W3 (PS array bypass) must %s: %r" % ("fire" if want else "not fire", cmd[:90]))
        # END TO END: the REAL ENFORCE (no override passed) is {"W2", "W3"} live, so this
        # genuine bypass case must actually deny right now, not just register a hit
        if want:
            verdict_bypass_live = decide_shell(ev_bypass, hits_bypass)
            out_bypass_live = (verdict_bypass_live or {}).get("hookSpecificOutput", {})
            if out_bypass_live.get("permissionDecision") != "deny" \
                    or "W3" not in out_bypass_live.get("permissionDecisionReason", ""):
                failures.append(
                    "W3 (PS array bypass) did not deny end-to-end under the REAL ENFORCE: %r" % cmd[:90])
    if not any(c[1] for c in W3_PS_COMMA_CASES) or not any(not c[1] for c in W3_PS_COMMA_CASES):
        failures.append("W3_PS_COMMA_CASES lacks a must-fire or must-not-fire case")

    # 2026-09-28 PowerShell write-surface audit: Tee-Object (the priority fix, ENFORCED live) and
    # every other cmdlet/alias added this pass - named-flag and positional forms.
    for cmd, want in W3_PS_AUDIT_CASES:
        ev_audit = {"tool_name": "PowerShell", "cwd": W3_ROOT, "tool_input": {"command": cmd}}
        got = any(r == "W3" for r, _ in evaluate_shell(ev_audit))
        if got != want:
            failures.append("W3 (PS audit) must %s: %r" % ("fire" if want else "not fire", cmd[:90]))
    if not any(c[1] for c in W3_PS_AUDIT_CASES) or not any(not c[1] for c in W3_PS_AUDIT_CASES):
        failures.append("W3_PS_AUDIT_CASES lacks a must-fire or must-not-fire case")

    # same audit's cmd.exe-side cases (tool_name=Bash - proves the dispatch fix routes plain
    # copy/move/ren to WRITE_VERBS_LAST_POS, not PS_WRITE_CMDLETS, when NOT actually PowerShell)
    for cmd, want in W3_CMD_EXE_CASES:
        ev_cmdexe = {"tool_name": "Bash", "cwd": W3_ROOT, "tool_input": {"command": cmd}}
        got = any(r == "W3" for r, _ in evaluate_shell(ev_cmdexe))
        if got != want:
            failures.append("W3 (cmd.exe) must %s: %r" % ("fire" if want else "not fire", cmd[:90]))
    if not any(c[1] for c in W3_CMD_EXE_CASES) or not any(not c[1] for c in W3_CMD_EXE_CASES):
        failures.append("W3_CMD_EXE_CASES lacks a must-fire or must-not-fire case")

    # 2026-09-28 junction/symlink review (ported from the global hook's own self-test): an NTFS
    # junction (mklink /J, no admin needed) inside the root that points OUTSIDE it must still be
    # caught as escaping - resolve_real_prefix, applied to both w3_root and w3_resolve, is what
    # closes this. Counted as +1 case below (not list-driven - one fixture, one assertion).
    import tempfile as _tempfile
    with _tempfile.TemporaryDirectory(prefix="w3_junction_root_") as _jroot, \
            _tempfile.TemporaryDirectory(prefix="w3_junction_outside_") as _joutside:
        _junction_dir = os.path.join(_jroot, "looks_in_root")
        _mk = subprocess.run(["cmd", "/c", "mklink", "/J", _junction_dir, _joutside],
                              capture_output=True, text=True)
        if _mk.returncode == 0:
            _ev_j = {"tool_name": "Write", "cwd": _jroot,
                     "tool_input": {"file_path": os.path.join(_junction_dir, "escaped.txt")}}
            if not evaluate_tool(_ev_j):
                failures.append(
                    "W3: a write through an in-root junction that escapes outside must fire (junction not resolved?)")

    # garbage-realpath-shape fix (2026-09-28 hotfix, ported from the global hook's own self-test): a
    # mis-extracted shell "target" (a nested-quote nightmare inside a `python -c` heredoc, misread as
    # a redirect by find_redirects - real transcript, helbreath_war session 01eefde5...) does not
    # make os.path.realpath raise; it can hand back a nonsense string sharing no prefix with any real
    # root, turning a harmless extraction into a false W3 hit. resolve_real_prefix must trust
    # realpath's own output only when it is still drive-letter or UNC shaped, else fall back to the
    # pre-realpath value. Counted as +2 below (not list-driven - two fixtures, two assertions).
    _real_realpath = os.path.realpath
    resolve_real_prefix.cache_clear()
    try:
        os.path.realpath = lambda p: "enUS\": \"{} -> {}\"}'"  # the exact garbage shape observed
        _fallback_target = os.path.join(W3_ROOT, "still_in_root.txt")
        _got = resolve_real_prefix(_fallback_target)
        if _got != _fallback_target:
            failures.append(
                "W3: resolve_real_prefix must fall back to the pre-realpath value when realpath's "
                "own output is not a plausible absolute Windows path (got %r)" % (_got,))
    finally:
        os.path.realpath = _real_realpath
        resolve_real_prefix.cache_clear()
    # must-not-fire: with realpath behaving normally, a genuinely in-root write must still not fire
    _ev_normal = {"tool_name": "Write", "cwd": W3_ROOT,
                  "tool_input": {"file_path": os.path.join(W3_ROOT, "ordinary.txt")}}
    if evaluate_tool(_ev_normal):
        failures.append("W3: an ordinary in-root write must not fire (realpath-shape guard false positive?)")

    # a $variable target is logged as W3-unresolved, never as a W3 violation, never enforceable
    ev6 = {"tool_name": "Bash", "cwd": W3_ROOT, "tool_input": {"command": "echo x > $DEST/out.txt"}}
    hits6 = evaluate_shell(ev6)
    if not any(r == "W3-unresolved" for r, _ in hits6) or any(r == "W3" for r, _ in hits6):
        failures.append("W3: a $variable target was not logged as W3-unresolved")
    if decide_shell(ev6, hits6, enforce=frozenset({"W3-unresolved", "W3"})) is not None:
        failures.append("W3-unresolved denied even though it must never be enforceable")
    # W3 (shell)'s structure: same generic pass/no-pass mechanism as W2 above
    ev7 = {"tool_name": "Bash", "cwd": W3_ROOT, "tool_input": {"command": "echo x > C:\\x.txt"}}
    hits7 = evaluate_shell(ev7)
    verdict7 = decide_shell(ev7, hits7, enforce=frozenset({"W3"}))
    out7 = (verdict7 or {}).get("hookSpecificOutput", {})
    if out7.get("permissionDecision") != "deny" or "W3" not in out7.get("permissionDecisionReason", ""):
        failures.append("W3 (shell) did not deny when enforced")
    if decide_shell(ev7, hits7, enforce=frozenset()) is not None:
        failures.append("W3 (shell) denied while log-only (not in ENFORCE)")
    # W3 (shell) END TO END: the REAL ENFORCE denies a genuine violation right now, live
    verdict7_live = decide_shell(ev7, hits7)
    out7_live = (verdict7_live or {}).get("hookSpecificOutput", {})
    if out7_live.get("permissionDecision") != "deny" or "W3" not in out7_live.get("permissionDecisionReason", ""):
        failures.append("W3 (shell) did not deny end-to-end under the REAL ENFORCE (expected {W2, W3})")
    # W3 (tool)'s structure, and combine_deny merges it with a std-rules deny on the SAME
    # Write/Edit/MultiEdit/NotebookEdit call rather than one silently overwriting the other
    ev8 = {"tool_name": "Write", "cwd": W3_ROOT, "tool_input": {"file_path": "C:\\snap-f1\\x.md"}}
    w3_hits8 = evaluate_tool(ev8)
    verdict8 = decide_write_path(ev8, w3_hits8, enforce=frozenset({"W3"}))
    out8 = (verdict8 or {}).get("hookSpecificOutput", {})
    if out8.get("permissionDecision") != "deny" or "W3" not in out8.get("permissionDecisionReason", ""):
        failures.append("W3 (tool) did not deny when enforced")
    # W3 (tool) END TO END: the REAL ENFORCE denies a genuine violation right now, live
    verdict8_live = decide_write_path(ev8, w3_hits8)
    out8_live = (verdict8_live or {}).get("hookSpecificOutput", {})
    if out8_live.get("permissionDecision") != "deny" or "W3" not in out8_live.get("permissionDecisionReason", ""):
        failures.append("W3 (tool) did not deny end-to-end under the REAL ENFORCE (expected {W2, W3})")
    return (len(W3_TOOL_CASES) + len(W3_SHELL_CASES) + len(W3_PS_COMMA_CASES) + len(W3_PS_AUDIT_CASES) +
            len(W3_CMD_EXE_CASES) + 4 + len(W3_FAIL_OPEN_CASES) + 1 + 2 + len(W3_PS_HERE_STRING_CASES)), failures  # +1 junction, +2 realpath-shape,
    # +1 nested redirect, +1 deny size


# re-review: a here-string whose body holds a stray quote no longer makes its write unreadable (the replay's two false
# positives, reduced), and one aimed outside the root is still judged. (PowerShell command, must fire)
W3_PS_HERE_STRING_CASES = [
    ("Add-Content -Encoding utf8 working\\.claude-working\\pm\\x.md @\"\n\n- it's a shop's rate\n\"@", False),
    ("$r='" + W3_ROOT + "'; Set-Content -Encoding ascii \"$r\\working\\x.cmd\" -Value @'\n@echo off\ncall \"a\" >nul\n'@",
     False),
    ("Add-Content C:\\outside\\x.md @\"\n- it's\n\"@", True),
    ("Add-Content C:\\outside\\x.md \"a\" \"it's", True),                    # unreadable, no here-string: denied
]


# item 5: the nested reader raising must not lose the typed command. (command, must fire)
W3_FAIL_OPEN_CASES = [("cp a /c/outside", True),
                      ("bash -c 'cp a /c/outside'", True),   # review item 6: any write denies while the reader is down
                      ("cp a " + W3_ROOT, True),
                      ("ls " + W3_ROOT, False)]
P5_TARGETS = 5_000  # out-of-root targets in the P5 shape
P5_MESSAGE_MAX = 20_000  # characters the deny message for it may hold


def fail_open_failures():
    """Failures of evaluate_shell with the nested reader made to raise (item 5)."""
    def broken(*_args):
        raise RuntimeError("nested reader fault (self-test)")
    failures = []
    saved = globals()["scan_cached"]
    globals()["scan_cached"] = broken
    try:
        for cmd, want in W3_FAIL_OPEN_CASES:
            ev = {"tool_name": "Bash", "cwd": W3_ROOT, "tool_input": {"command": cmd}}
            if any(r == "W3" for r, _ in evaluate_shell(ev)) != want:
                failures.append("W3 with a failing nested reader must %s: %r" % ("fire" if want else "not fire", cmd))
    finally:
        globals()["scan_cached"] = saved
    # re-review item 3: a nested judgement that raises (not only the scan) is caught too, and a write in the text denies
    class BrokenScan:
        codes = [None]  # judge_writes on None raises AttributeError inside the loop

    globals()["scan_cached"] = lambda *_args: BrokenScan()
    try:
        ev = {"tool_name": "Bash", "cwd": W3_ROOT, "tool_input": {"command": "bash -c 'cp a /c/outside'"}}
        if not any(r == "W3" for r, _ in evaluate_shell(ev)):
            failures.append("W3 with a failing nested judgement must fire")
        ev = {"tool_name": "Bash", "cwd": W3_ROOT, "tool_input": {"command": "ls " + W3_ROOT}}
        if any(r == "W3" for r, _ in evaluate_shell(ev)):
            failures.append("W3 with a failing nested judgement must not fire on a command with no write")
    except Exception as e:
        failures.append("W3 with a failing nested judgement raised %s" % type(e).__name__)
    finally:
        globals()["scan_cached"] = saved
    return failures


def deny_size_failures():
    """Failures of the P5 cap: one deny for P5_TARGETS out-of-root targets stays under P5_MESSAGE_MAX characters."""
    ev = {"tool_name": "Bash", "cwd": W3_ROOT, "tool_input": {"command": "mkdir " + "/c/outside/a " * P5_TARGETS}}
    verdict = decide_shell(ev, evaluate_shell(ev), enforce=frozenset({"W3"}))
    reason = (verdict or {}).get("hookSpecificOutput", {}).get("permissionDecisionReason", "")
    if not reason:
        return ["W3 P5: no deny for %d out-of-root targets" % P5_TARGETS]
    if len(reason) > P5_MESSAGE_MAX:
        return ["W3 P5: the deny message is %d characters (limit %d)" % (len(reason), P5_MESSAGE_MAX)]
    return []
