"""The set of string ids in lang.json, read from the staged general.hba through hbacli (hba-lib's CLI), cached by the
archive's size and mtime in build/hooks/lang_keys.json. lang.json is an entry INSIDE the archive, so a write hook cannot
read it as a file. Every failure (no archive, no hbacli, a timeout, bad JSON) yields None and the rule stays silent."""
import json
import os
import re
import shutil
import subprocess

from hooklib import output

ARCHIVE_REL = ("stage", "client", "data", "general.hba")
ENTRY = "data/lang.json"
HBACLI_REL = ("..", "hba-lib", "build", "bin", "x64", "release", "hbacli.exe")
HBACLI_ENV = "HB_HBACLI"
EXTRACT_TIMEOUT_S = 5  # one extract of lang.json measured 0.07 s; the hook timeout is 10 s
CACHE_REL = ("build", "hooks", "lang_keys.json")
WHOLE_LINE_COMMENT = re.compile(r"^[ \t]*//[^\n]*$", re.M)  # lang.json carries section-heading comment lines

MSG = {}  # no rule ids of its own; the collector's message loop wants the attribute
_memo = {}


def project_root():
    return os.environ.get("CLAUDE_PROJECT_DIR") or output.REPO


def parse_keys(text):
    """The set of top-level string ids of a lang.json text, or None when it does not parse."""
    try:
        data = json.loads(WHOLE_LINE_COMMENT.sub("", text))
    except ValueError:
        return None
    return frozenset(data) if isinstance(data, dict) and data else None  # an empty set is a failed read


def extract(archive, hbacli, work_dir):
    """lang.json text from a COPY of the archive (a staged archive is never opened in place), or None."""
    copy = os.path.join(work_dir, "lang_keys_%d_general.hba" % os.getpid())
    out = os.path.join(work_dir, "lang_keys_%d_lang.json" % os.getpid())
    try:
        shutil.copyfile(archive, copy)
        done = subprocess.run([hbacli, "extract", copy, ENTRY, out], capture_output=True,
                              timeout=EXTRACT_TIMEOUT_S)
        if done.returncode != 0:
            return None
        with open(out, "r", encoding="utf-8") as fh:
            return fh.read()
    except (OSError, subprocess.SubprocessError):
        return None
    finally:
        for leftover in (copy, out):  # the 38 MB copy is not kept
            try:
                os.remove(leftover)
            except OSError:
                pass


def get():
    """frozenset of lang ids, or None when they cannot be read. Cached per process and on disk."""
    root = project_root()
    archive = os.path.join(root, *ARCHIVE_REL)
    try:
        st = os.stat(archive)
    except OSError:
        return None
    stamp = [st.st_size, int(st.st_mtime)]
    if _memo.get("stamp") == stamp:
        return _memo.get("keys")
    cache = os.path.join(output.REPO, *CACHE_REL)
    keys = None
    try:
        with open(cache, "r", encoding="ascii") as fh:
            held = json.load(fh)
        if held.get("stamp") == stamp and isinstance(held.get("keys"), list) and held["keys"]:
            keys = frozenset(held["keys"])
    except (OSError, ValueError):
        pass
    if keys is None:
        hbacli = os.environ.get(HBACLI_ENV) or os.path.normpath(os.path.join(root, *HBACLI_REL))
        if not os.path.isfile(hbacli):
            return None
        work = os.path.dirname(cache)
        try:
            os.makedirs(work, exist_ok=True)
        except OSError:
            return None
        text = extract(archive, hbacli, work)
        keys = parse_keys(text) if text is not None else None
        if keys is None:
            return None
        try:
            part = "%s.%d.tmp" % (cache, os.getpid())
            with open(part, "w", encoding="ascii") as fh:
                json.dump({"stamp": stamp, "keys": sorted(keys)}, fh)
            os.replace(part, cache)  # atomic: a reader never sees half a file
        except (OSError, UnicodeEncodeError):
            pass
    _memo["stamp"] = stamp
    _memo["keys"] = keys
    return keys


def prefixes(keys):
    """The first dotted segment of every id: the namespaces a key-shaped literal is judged against."""
    return frozenset(k.split(".", 1)[0] for k in keys if "." in k)


def run_self_test():
    failures = []
    count = 5
    text = '{\n// section\n  "a.b": { "enUS": "x" },\n\t// more\n  "c": { "enUS": "y" }\n}\n'
    if parse_keys(text) != frozenset({"a.b", "c"}):
        failures.append("lang_keys.parse_keys did not read a commented lang.json")
    if parse_keys("{bad") is not None or parse_keys("[1]") is not None:
        failures.append("lang_keys.parse_keys accepted a malformed or non-object text")
    if parse_keys("{}") is not None:
        failures.append("lang_keys.parse_keys accepted an empty lang.json")
    if prefixes(frozenset({"a.b", "a.c.d", "e"})) != frozenset({"a"}):
        failures.append("lang_keys.prefixes is wrong")
    if extract(os.path.join(output.REPO, "no", "such.hba"), "no-such-hbacli", output.REPO) is not None:
        failures.append("lang_keys.extract must fail open on a missing archive")
    return count, failures
