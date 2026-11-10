"""check_lang_keys.py - "no raw keys" (user rule 2026-10-17), run by every client build (client.vcxproj
CheckLangKeys; it replaced the LK1 hook on 2026-10-20). A raw key fails the build.

Reads every lang id src/client names and checks it exists in data/lang.json inside stage/client/data/general.hba (read
through hbacli on a copy; the archive is never opened in place). Exit 0 = every id resolves, 1 = a raw key would show,
2 = the check could not run (no archive or no hbacli).

Checked:
  1. the literal id of lang::get / lang::format / lang::localized
  2. any other key-shaped literal ("group.name") whose group is a lang.json group
Not checkable: an id built at run time (a prefix literal ending in `_` or `.` is reported as a count, not a failure).
A literal that is not a lang.json key takes a `// lang-ok: <why>` comment on or just above its line.

    python src/tools/scripts/check_lang_keys.py [--root <repo>] [--hbacli <path>]
"""
import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

ARCHIVE_REL = ("stage", "client", "data", "general.hba")
ENTRY = "data/lang.json"
HBACLI_REL = ("..", "hba-lib", "build", "bin", "x64", "release", "hbacli.exe")
SCRATCH_REL = (".claude", "scratch", "tools", "check_lang_keys")
SOURCE_DIR = ("src", "client")
SOURCE_EXT = (".cpp", ".h")
WAIVER = re.compile(r"//\s*lang-ok:\s*\S")
COMMENT_RUN_MAX = 3  # comment lines above a line that may carry its waiver
LANG_CALL = re.compile(r"\blang::(?:get|format|localized)\s*\(\s*\"(?P<key>[\w.]+)\"")
KEY_SHAPED = re.compile(r"\"(?P<key>[a-z][a-z0-9_]*(?:\.[a-z0-9_]+)+)\"")
WIDGET_ID = re.compile(r"\badd_widget\w*\(\s*\w+\s*,\s*\"(?P<key>[\w.]+)\"")  # agent-bridge widget ids, not lang ids
NOT_KEYS = (".h", ".hpp", ".cpp", ".json", ".hba", ".png", ".log", ".txt", ".ttf", ".wav", ".ogg", ".exe", ".dll")
WHOLE_LINE_COMMENT = re.compile(r"^[ \t]*//[^\n]*$", re.M)
EXTRACT_TIMEOUT_S = 30


def lang_ids(root, hbacli):
    archive = os.path.join(root, *ARCHIVE_REL)
    scratch = os.path.join(root, *SCRATCH_REL)  # never the system temp (user rule 2026-10-18)
    os.makedirs(scratch, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="check_lang_keys_", dir=scratch) as tmp:
        copy = os.path.join(tmp, "general.hba")  # tmp is per process
        out = os.path.join(tmp, "lang.json")
        shutil.copyfile(archive, copy)
        done = subprocess.run([hbacli, "extract", copy, ENTRY, out], capture_output=True, timeout=EXTRACT_TIMEOUT_S)
        if done.returncode != 0:
            raise RuntimeError("hbacli extract failed: %s" % done.stderr.decode("ascii", "replace").strip())
        with open(out, "r", encoding="utf-8") as fh:
            ids = frozenset(json.loads(WHOLE_LINE_COMMENT.sub("", fh.read())))
        if not ids:
            raise RuntimeError("lang.json holds no ids")
        return ids


def waived(lines, i):
    if WAIVER.search(lines[i]):
        return True
    j = i - 1
    while j >= 0 and i - j <= COMMENT_RUN_MAX and lines[j].lstrip().startswith("//"):
        if WAIVER.search(lines[j]):
            return True
        j -= 1
    return False


def scan(root, keys):
    """([(file, line, id, kind)] unresolved, prefix literal count)."""
    prefixes = {k.split(".", 1)[0] for k in keys if "." in k}
    bad = []
    prefix_literals = 0
    base = os.path.join(root, *SOURCE_DIR)
    for dirpath, _dirs, files in os.walk(base):
        for name in sorted(files):
            if not name.lower().endswith(SOURCE_EXT):
                continue
            path = os.path.join(dirpath, name)
            with open(path, "r", encoding="utf-8", errors="replace") as fh:
                lines = fh.read().split("\n")
            for i, line in enumerate(lines):
                stripped = line.lstrip()
                if stripped.startswith(("//", "#include")) or '"' not in line:
                    continue
                seen = {m.group("key") for m in WIDGET_ID.finditer(line)}
                for m in LANG_CALL.finditer(line):
                    seen.add(m.group("key"))
                    if m.group("key") not in keys and not waived(lines, i):
                        bad.append((os.path.relpath(path, root).replace("\\", "/"), i + 1, m.group("key"), "call"))
                for m in KEY_SHAPED.finditer(line):
                    k = m.group("key")
                    if k in seen or k in keys or k.endswith(NOT_KEYS) or k.split(".", 1)[0] not in prefixes:
                        continue
                    if k.endswith("_"):
                        prefix_literals += 1
                    elif not waived(lines, i):
                        bad.append((os.path.relpath(path, root).replace("\\", "/"), i + 1, k, "literal"))
    return bad, prefix_literals


def default_hbacli(root):
    """hbacli sits beside the main checkout; a worktree (build/worktrees/<task>) finds it through git's common dir."""
    beside = os.path.normpath(os.path.join(root, *HBACLI_REL))
    if os.path.isfile(beside):
        return beside
    try:
        common = subprocess.run(["git", "-C", root, "rev-parse", "--path-format=absolute", "--git-common-dir"],
                                capture_output=True, text=True, timeout=EXTRACT_TIMEOUT_S, check=True).stdout.strip()
    except (OSError, subprocess.SubprocessError):
        return beside
    return os.path.normpath(os.path.join(os.path.dirname(common), *HBACLI_REL))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", default=os.environ.get("CLAUDE_PROJECT_DIR")
                        or os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))))
    parser.add_argument("--hbacli", default=os.environ.get("HB_HBACLI"))
    args = parser.parse_args()
    root = os.path.abspath(args.root)
    hbacli = args.hbacli or default_hbacli(root)
    if not os.path.isfile(os.path.join(root, *ARCHIVE_REL)) or not os.path.isfile(hbacli):
        print("check_lang_keys: cannot run (archive or hbacli missing: %s)" % hbacli)
        return 2
    try:
        keys = lang_ids(root, hbacli)
    except (OSError, RuntimeError, ValueError, subprocess.SubprocessError) as exc:
        print("check_lang_keys: cannot read lang.json (%s)" % type(exc).__name__)
        return 2
    bad, prefix_literals = scan(root, keys)
    for f, ln, k, kind in bad:
        # MSBuild's canonical error form, so the client build lists each raw key as an error
        print("%s(%d): error RAWKEY: lang id '%s' (%s) is not in lang.json" % (os.path.join(root, f), ln, k, kind))
    print("check_lang_keys: %d lang ids, %d unresolved, %d prefix literals (built at run time, unchecked)"
          % (len(keys), len(bad), prefix_literals))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
