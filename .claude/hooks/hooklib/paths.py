"""Where a path really lands: the project root and the allow-list (W3), MSYS and 8.3 short-name
normalization, and junction/symlink resolution. Reads the filesystem (stat calls only), never
writes, never touches the network."""
import ctypes
import os
import re
from functools import lru_cache
from pathlib import Path

# "any write outside of the C:\...\Helbreath is rejected" ... "Or in our case, the working directory
# claude has referenced" (user, 2026-09-28, environment.md sect. 1 / CLAUDE.md). Generalized so it is
# a straight copy, not a rewrite, if this ever becomes a global hook (see RULES.md sect. 25): the
# root is read from the environment/hook input, never hard-coded to Helbreath, and the allow-list
# (user, same day: "Memory folders should be allowed by default", "C:\Users\ShadowEvil\.claude this
# entire folder should be allowed") is derived from Path.home(), not spelled out either.
MSYS_DRIVE = re.compile(r"^/([A-Za-z])(/.*)?$")
SHORT83_SEG = re.compile(r"^[^\\/]{1,8}~\d[^\\/]*$")
# A plausible ABSOLUTE Windows path shape: drive-letter (C:\...) or UNC (\\server\share...) - ported
# verbatim from the global hook's hooklib/paths.py, same 2026-09-28 hotfix. Used only to sanity-check
# os.path.realpath()'s OWN output inside resolve_real_prefix below, never a raw un-resolved target.
PLAUSIBLE_ABS_WINDOWS_PATH = re.compile(r"^(?:[A-Za-z]:\\|\\\\)")


def w3_root(event):
    """The project root: CLAUDE_PROJECT_DIR from the hook environment, else the hook input's own
    `cwd`. Never hard-coded - this is what makes W3 a copy-paste, not a rewrite, for another project
    or a global hook.

    Short-name-expanded AND real-path-resolved (2026-09-28 fixes, both ported from the global hook's
    hooklib/paths.py, and both previously missing here even though w3_resolve() already applied them
    to the TARGET side of the same comparison): a root reported in 8.3 form (CLAUDE_PROJECT_DIR or
    `cwd` from a shell that resolves it that way) never prefix-matched its own correctly-expanded
    targets, so every write looked like it fell outside the root; and an NTFS junction (`mklink /J`,
    no admin needed) makes a path that LOOKS like it is under this root actually land somewhere
    else, or vice versa - resolve_real_prefix closes that the same way it does on the global side."""
    root = os.environ.get("CLAUDE_PROJECT_DIR") or event.get("cwd") or ""
    return resolve_real_prefix(expand_short_names(os.path.normpath(root))) if root else None


@lru_cache(maxsize=128)
def resolve_real_prefix(path):
    """`path` with any NTFS junction or symlink reparse point along its EXISTING prefix resolved to
    its real target, via os.path.realpath - ported verbatim from the global hook's
    hooklib/paths.py.resolve_real_prefix (2026-09-28 junction/symlink review). Probed there:
    Windows' realpath (Python 3.8+) resolves a real junction correctly, leaves a not-yet-created
    tail appended unresolved, is a safe no-op on an ordinary path or one with no real ancestor at
    all, and costs ~0.03-0.06ms per call even on a nonexistent path. Fails open (returns `path`
    unchanged) on any error.

    Result-shape guard (2026-09-28 hotfix, ported from the same global fix): realpath does not raise
    on a garbage "target" mis-extracted by the shell parser (a nested-quote nightmare inside a
    `python -c` heredoc, misread as a redirect - see find_redirects/mask_quotes); it can hand back a
    nonsense string that no longer looks like an absolute Windows path at all, which then fails
    every prefix check and gets treated as "outside" instead of the harmless non-path text it
    actually was. realpath's output is trusted only when still drive-letter or UNC shaped; anything
    else falls back to the pre-realpath value.

    Memoized (2026-09-28 latency hotfix, lru_cache(maxsize=128), same reasoning as the global hook):
    w3_root() and w3_resolve() each call this independently over the same handful of distinct
    strings per event; safe because every hook invocation is a fresh, short-lived process."""
    if not path:
        return path
    try:
        resolved = os.path.realpath(path)
    except Exception:
        return path
    if PLAUSIBLE_ABS_WINDOWS_PATH.match(resolved):
        return resolved
    return path


def msys_to_windows(p):
    """An MSYS/Git-Bash path (`/c/Users/...`) as `C:\\Users\\...`; any other path just gets its
    slashes normalized to backslashes."""
    if not p:
        return p
    p = p.strip()
    m = MSYS_DRIVE.match(p)
    if m:
        rest = (m.group(2) or "").lstrip("/")
        return m.group(1).upper() + ":\\" + rest.replace("/", "\\")
    return p.replace("/", "\\")


def expand_short_names(path):
    """path with any existing-ancestor Windows 8.3 short-name segment (SHADOW~1, ...) expanded to
    its long form via the OS. Only queries the filesystem when a segment looks 8.3-shaped, and only
    down to the first ancestor that does not exist - nothing not yet on disk can have a short-name
    alias, so a freshly-typed new file/dir tail is left exactly as written. Fails open per segment:
    any OS error just keeps that segment as typed."""
    if not re.match(r"^[A-Za-z]:\\", path):
        return path
    parts = [p for p in path[3:].split("\\") if p]
    if not any(SHORT83_SEG.match(p) for p in parts):
        return path
    drive = path[:3]
    resolved = drive
    out = []
    existing = True
    for part in parts:
        candidate = resolved + part
        if existing and os.path.exists(candidate):
            try:
                buf = ctypes.create_unicode_buffer(4096)
                n = ctypes.windll.kernel32.GetLongPathNameW(candidate, buf, 4096)
                if n and n < 4096:
                    candidate = buf.value
                    part = candidate.rsplit("\\", 1)[-1]
            except Exception:
                pass
            resolved = candidate + "\\"
        else:
            existing = False
            resolved = candidate + "\\"
        out.append(part)
    return drive + "\\".join(out)


def w3_allowed_roots(event):
    """[project root, home()/.claude] - the two directories a write may land under. Either may be
    None/unavailable; callers only need at least one to check against.

    home()/.claude is also short-name-expanded and real-path-resolved (2026-09-28 fixes) - the same
    8.3 and junction/symlink gaps apply to it as to the project root above."""
    roots = []
    root = w3_root(event)
    if root:
        roots.append(os.path.normpath(msys_to_windows(root)))
    try:
        home_claude = resolve_real_prefix(expand_short_names(str(Path.home() / ".claude")))
        roots.append(os.path.normpath(home_claude))
    except Exception:
        pass
    return roots


def w3_is_inside(root, target):
    root_n = os.path.normcase(root.rstrip("\\")) + "\\"
    target_n = os.path.normcase(target.rstrip("\\")) + "\\"
    return target_n.startswith(root_n)


def w3_resolve(raw_target, event):
    """raw_target resolved to an absolute, short-name-expanded Windows path: MSYS-mapped, joined
    against the hook input's cwd if relative (also MSYS-mapped), `..` collapsed lexically by
    os.path.normpath (never touching the filesystem), short names expanded, then any junction/
    symlink reparse point along its EXISTING prefix resolved to its real target (resolve_real_prefix,
    2026-09-28 fix)."""
    target = msys_to_windows(raw_target.strip().strip('"').strip("'"))
    if not re.match(r"^[A-Za-z]:\\", target) and not target.startswith("\\\\"):
        base = msys_to_windows(event.get("cwd") or "")
        target = os.path.normpath(os.path.join(base, target)) if base else os.path.normpath(target)
    else:
        target = os.path.normpath(target)
    return resolve_real_prefix(expand_short_names(target))
