"""F1f F1p F1s F1r F1u F1e F1d - the Visual Studio filter layout (user rules 2026-10-07: "I want that to be a
requirement for subfamilies"; "I don't want filters for no reason"; "the main.cpp can live outside of the filter ...
as well as the specific application class entry point"; project-organization.md sect. 16; RULES.md sect. 32).
Log-only: never in ENFORCE.

A family is the UNITS (a .cpp and its .h are one unit: the same stem) of one top-level filter (helbreath / engine /
window / application) that share
  F1f  a physical sub-folder (the Include path's directory: `util\\a.h`, `util\\b.cpp`): two or more units,
  F1p  a name prefix (the first one or two `_` words of the stem: `world`, `world_runtime`): two or more distinct
       stems sit flat, the bare prefix word counting (`sprite` + `sprite_collection`), or
  F1s  a name suffix (`*_service`, `*_dialog`, `*_settings`): three or more distinct stems sit flat (the "same
       purpose" the name shows; the bar is higher than for a prefix because a suffix is a weaker sign).
A prefix or suffix is a family only while it names ONE purpose: its already-filed members span at most one sub-filter,
and either two (three) stems sit flat or one does and that sub-filter is named for the word (`dialog` / `dialogs`).
Members spread over two or more sub-filters mean the word is not a purpose (`world_*` over fifteen sub-filters) and
nothing is reported. A folder family has no such test: a physical folder is a purpose by itself.
A family member whose `<Filter>` is a top-level filter itself (no `\\`) sits flat; the rule wants it in a sub-filter.
The layout rules beside it (whole-file only, so not in an Edit snippet or a shell command):
  F1r  the entry points (`main`, `app`, `helbreath_game`) have NO filter and every other item has one,
  F1u  a sub-filter whose files (itself and below) are a single unit,
  F1e  a declared filter that holds no file (itself or below),
  F1d  two sub-filters of one top-level filter named alike (`dialog` / `dialogs`, same last segment): one purpose twice.
Not checkable from the text: whether a filter's NAME says what its files do, and whether two differently named
sub-filters share a purpose.

    evaluate_tool(event, offline=False)  Write/Edit/MultiEdit of src/**/*.vcxproj.filters
                                         -> [(rel, rule id, [(line index, excerpt), ...], whole), ...]
    evaluate_shell(event)                Bash/PowerShell whose text names a .vcxproj.filters and spells out
                                         `<ClCompile|ClInclude Include="x"> <Filter>y</Filter>` blocks
                                         -> [(rule id, excerpt), ...]   (best effort: see below)

A write is judged on what it CHANGES: the file after the write is read for its families, and only a flat member whose
filter this write adds or changes is reported (a family already flat and untouched stays quiet). A shell command is
judged the same way against the project's filters file on disk, with the blocks the command spells out laid over it;
a script that computes its text (a generator, a loop over names) is invisible, and so is a command that edits the
file with sed. The whole-file invariant is `--audit` below, meant for a verify script or a git pre-commit hook.

    python -I -S .claude/hooks/audit_filters.py [project root]

(the thin CLI over `audit()` below) prints every finding in every src/**/*.vcxproj.filters (and every vcxproj item the
filters file does not list), and exits 1 when it found any, 2 when it could not judge a file (unreadable, over the size
cap, no filters file found). Waiver: a `<!-- family-ok: <why> -->` comment on the item's line or the line above it."""
import os
import re
import time
from collections import namedtuple

from hooklib.cpp_source import FILE_MAX_BYTES, SKIP_SEGMENTS, apply_edits, edits_of, read_file
from hooklib.fixtures import FQW
from hooklib.output import SAMPLE_MAX, excerpt
from hooklib.paths import msys_to_windows, w3_root
from hooklib.policy import ENFORCE, MODE

MSG = {
    "F1f": "A file sits flat in a top-level filter while others of its folder do. Every sub-family needs its own "
           "sub-filter under helbreath / engine / window / application (user rule 2026-10-07: \"I want that to be a "
           "requirement for subfamilies\", project-organization.md sect. 16): files that share a physical sub-folder "
           "go in one sub-filter named for it, e.g. `engine\\util`. Declare it in the .vcxproj.filters "
           "(<Filter Include=\"engine\\util\"> with a <UniqueIdentifier> GUID) and give each member "
           "<Filter>engine\\util</Filter>. A file with no family stays in its top-level filter; a deliberate exception "
           "takes a `<!-- family-ok: <why> -->` comment on or above the item.",
    "F1p": "A file sits flat in a top-level filter while others share its name prefix. Every sub-family needs its own "
           "sub-filter under helbreath / engine / window / application (user rule 2026-10-07: \"I want that to be a "
           "requirement for subfamilies\", project-organization.md sect. 16): files named `world_*` or `tile_*` go in "
           "one sub-filter named for the family, e.g. `helbreath\\world`. Declare it in the .vcxproj.filters "
           "(<Filter Include=\"helbreath\\world\"> with a <UniqueIdentifier> GUID) and give each member "
           "<Filter>helbreath\\world</Filter>. A class and its .h are one file, and a lone helper beside its class is "
           "not a family; a deliberate exception takes a `<!-- family-ok: <why> -->` comment on or above the item.",
    "F1s": "A file sits flat in a top-level filter while others share its purpose suffix (`*_service`, `*_dialog`, "
           "`*_settings`). Every sub-family needs its own sub-filter under helbreath / engine / window / application "
           "(user rule 2026-10-07: \"I want that to be a requirement for subfamilies\", project-organization.md sect. "
           "16): the services go in one sub-filter named for the purpose, e.g. `helbreath\\services`. Declare it in "
           "the .vcxproj.filters (<Filter Include=\"helbreath\\services\"> with a <UniqueIdentifier> GUID) and give "
           "each member <Filter>helbreath\\services</Filter>. A deliberate exception takes a "
           "`<!-- family-ok: <why> -->` comment on or above the item.",
    "F1r": "An item is in the wrong place against the filter root. Only the entry points - main.cpp and the project's "
           "application class (the servers' app.cpp/.h, the client's helbreath_game.cpp/.h) - stay unfiltered at the "
           "project root; every other file sits in a filter, and an entry point is never filed in one (user rule "
           "2026-10-07: \"the main.cpp can live outside of the filter, since that's the entry point. As well as the "
           "specific application class entry point\", project-organization.md sect. 16). Give the file a "
           "<Filter> under helbreath / engine / window / application, or take the entry point's <Filter> off.",
    "F1u": "A sub-filter that holds a single unit (one .cpp/.h pair or one file). A family is two or more units; a unit "
           "with no family stays in its top-level filter (user rules 2026-10-07: \"I want that to be a requirement for "
           "subfamilies\", \"I don't want filters for no reason\", project-organization.md sect. 16). Move the file up "
           "to the top-level filter and delete the sub-filter's <Filter Include> declaration, or file its siblings "
           "into it.",
    "F1e": "A filter that is declared and holds no file. No filter without a reason (user rule 2026-10-07: \"I don't "
           "want filters for no reason\", project-organization.md sect. 16): delete its <Filter Include> declaration, "
           "or file the files that belong to it.",
    "F1d": "Two sub-filters of one top-level filter named for the same thing (`dialog` and `dialogs`, or one name under "
           "two parents). No two sub-filters for one purpose (user rule 2026-10-07: \"I don't want filters for no "
           "reason\", project-organization.md sect. 16): merge them into one and delete the other's <Filter Include> "
           "declaration. Whether two DIFFERENTLY named sub-filters share a purpose is a review question, not checked.",
}

FILTERS_SUFFIX = ".vcxproj.filters"
PROJECT_SUFFIX = ".vcxproj"
FILTER_SEPARATOR = "\\"
# the files left unfiltered at the project root: main.cpp and the application class (the servers' app, the client's
# helbreath_game); user, 2026-10-07
ENTRY_STEMS = frozenset({"main", "app", "helbreath_game"})
STEM_SEPARATOR = "_"
EXTERNAL_MARK = "$("  # an Include through an MSBuild property is third-party code built in place
FOLDER_MIN_UNITS = 2
PREFIX_MIN_UNITS = 2
SUFFIX_MIN_UNITS = 3
PREFIX_DEEP_WORDS = 2  # a prefix is tried at one word (`world`) and at two (`world_runtime`)
PLURAL_SUFFIX = "s"
WAIVER = re.compile(r"<!--\s*family-ok:\s*\S")
TEXT_MAX_CHARS = 1_000_000  # a text past this is skipped, so a hostile file cannot outrun the hook timeout
SHELL_MAX_CHARS = 100_000
SHELL_GAP_CHARS = 48  # between an item's opening tag and its <Filter> in a command: \r\n, indent, `" + $nl + "`
FOLDER, PREFIX, SUFFIX = "folder", "prefix", "suffix"
RULE_OF_KIND = {FOLDER: "F1f", PREFIX: "F1p", SUFFIX: "F1s"}
KIND_ORDER = (FOLDER, PREFIX, SUFFIX)  # one member in two families is reported once, under the most specific

Item = namedtuple("Item", "line include filter")
Flag = namedtuple("Flag", "kind label size")

ITEM = re.compile(r'<(ClCompile|ClInclude)\s+Include="([^"]*)"\s*(?:/>|>\s*(?:<Filter>([^<]*)</Filter>\s*)?</\1\s*>)')
SHELL_ITEM = re.compile(r'<(?:ClCompile|ClInclude)\s+Include=[`\\]*"([^"<>]+?)[`\\]*"\s*>'
                        r'[^<]{0,%d}<Filter>([^<]*)</Filter>' % SHELL_GAP_CHARS)
REAL_NAME = re.compile(r"^[\w.\\/+-]+$")
DECLARATION = re.compile(r'<Filter\s+Include="([^"]*)"')
PROJECT_NAME = re.compile(r"([\w.-]+)\.vcxproj\.filters")
BACKSLASH_RUN = re.compile(r"\\+")
SLASH_RUN = re.compile(r"/+")
SRC_FILTERS = re.compile(r"(?:^|/)(src/.+\.vcxproj\.filters)$", re.I)


def mask_comments(text):
    """text with every XML comment blanked (newlines kept), so a commented-out item is not parsed. Linear."""
    if "<!--" not in text:
        return text
    out = []
    pos = 0
    while True:
        start = text.find("<!--", pos)
        if start < 0:
            out.append(text[pos:])
            break
        end = text.find("-->", start + 4)
        out.append(text[pos:start])
        if end < 0:
            out.append(re.sub(r"[^\n]", " ", text[start:]))  # an unclosed comment runs to the end
            break
        out.append(re.sub(r"[^\n]", " ", text[start:end + 3]))
        pos = end + 3
    return "".join(out)


def parse_items(text):
    """[Item(line index, Include, Filter or None), ...] for every ClCompile / ClInclude of a .vcxproj.filters text."""
    masked = mask_comments(text)
    items = []
    line = 0
    last = 0
    for m in ITEM.finditer(masked):
        line += masked.count("\n", last, m.start())
        last = m.start()
        items.append(Item(line, m.group(2), normalize_filter(m.group(3)) if m.group(3) is not None else None))
    return items


def normalize_filter(name):
    """A filter name with `/` read as `\\`, runs of `\\` collapsed, and the ends trimmed."""
    return collapse_backslashes(name.replace("/", FILTER_SEPARATOR)).strip(FILTER_SEPARATOR + " ")


def collapse_backslashes(name):
    """name with every run of backslashes replaced by one (a Python string spells a backslash as two)."""
    return BACKSLASH_RUN.sub(lambda _match: FILTER_SEPARATOR, name)


def top_level(filter_name):
    return filter_name.split(FILTER_SEPARATOR, 1)[0]


def is_flat(filter_name):
    return FILTER_SEPARATOR not in filter_name


def path_parts(include):
    """(directory, stem) of an Include path, `/` and `\\` read alike."""
    path = SLASH_RUN.sub("/", include.replace("\\", "/"))
    directory, _sep, base = path.rpartition("/")
    return directory, base.rsplit(".", 1)[0]


def unit_rows(items):
    """[(Item, top-level filter, directory, stem), ...] for every filed item that is neither external nor an entry
    point: the items the family and layout rules count."""
    rows = []
    for it in items:
        if it.filter is None or EXTERNAL_MARK in it.include:
            continue
        directory, stem = path_parts(it.include)
        if stem in ENTRY_STEMS:
            continue
        rows.append((it, top_level(it.filter), directory, stem))
    return rows


def key_names(word):
    """The sub-filter names (alike_key form) that are named for a prefix / suffix word: the word and its last part."""
    return {alike_key(word), alike_key(word.rsplit(STEM_SEPARATOR, 1)[-1])}


def family_label(text, members):
    """`prefix world_* (2 flat, 3 filed in 1 sub-filter)`: how a family's members are filed now."""
    flat = {m[3] for m in members if is_flat(m[0].filter)}
    filed = [m for m in members if not is_flat(m[0].filter)]
    return "%s (%d flat, %d filed in %d sub-filters)" % (text, len(flat), len({m[3] for m in filed}),
                                                        len({m[0].filter for m in filed}))


def word_is_purpose(members, word, min_flat):
    """True when a prefix / suffix word names one purpose: its filed members span at most one sub-filter, and
    min_flat stems sit flat, or fewer sit flat but the one sub-filter is named for the word."""
    flat = {m[3] for m in members if is_flat(m[0].filter)}
    filed = {m[0].filter for m in members if not is_flat(m[0].filter)}
    if not flat or len(filed) > 1:
        return False
    if len(flat) >= min_flat:
        return True
    return bool(filed) and alike_key(next(iter(filed))) in key_names(word)


def family_flags(items):
    """{Include: Flag(kind, label, size)} for every flat member of a family (items with a filter, none external)."""
    rows = unit_rows(items)
    folders, prefixes, suffixes = {}, {}, {}
    for row in rows:
        _it, top, directory, stem = row
        words = stem.split(STEM_SEPARATOR)
        if directory:
            folders.setdefault((top, directory), []).append(row)
        prefixes.setdefault((top, words[0]), []).append(row)
        if len(words) >= 2:
            prefixes.setdefault((top, STEM_SEPARATOR.join(words[:PREFIX_DEEP_WORDS])), []).append(row)
            suffixes.setdefault((top, words[-1]), []).append(row)
    found = {FOLDER: [], PREFIX: [], SUFFIX: []}
    for (_top, directory), members in folders.items():
        if len({m[3] for m in members}) >= FOLDER_MIN_UNITS:
            found[FOLDER].append((members, family_label("folder %s" % directory, members)))
    for (_top, word), members in sorted(prefixes.items(), key=lambda kv: -kv[0][1].count(STEM_SEPARATOR)):
        if word_is_purpose(members, word, PREFIX_MIN_UNITS):
            found[PREFIX].append((members, family_label("prefix %s_*" % word, members)))
    for (_top, word), members in suffixes.items():
        if word_is_purpose(members, word, SUFFIX_MIN_UNITS):
            found[SUFFIX].append((members, family_label("suffix *_%s" % word, members)))
    flags = {}
    for kind in KIND_ORDER:
        for members, label in found[kind]:
            for it, _top, _directory, _stem in members:
                if is_flat(it.filter) and it.include not in flags:
                    flags[it.include] = Flag(kind, label, len(members))
    return flags


def describe(item_include, filter_name, flag):
    return "%s sits flat in '%s': %s" % (item_include, filter_name, flag.label)


def declarations(text):
    """{filter name: line index} for every `<Filter Include="...">` declaration of a filters text."""
    masked = mask_comments(text)
    out = {}
    line = 0
    last = 0
    for m in DECLARATION.finditer(masked):
        line += masked.count("\n", last, m.start())
        last = m.start()
        out.setdefault(normalize_filter(m.group(1)), line)
    return out


def ancestors(filter_name):
    """The filter and every filter above it: `a\\b\\c` -> a\\b\\c, a\\b, a."""
    parts = filter_name.split(FILTER_SEPARATOR)
    return [FILTER_SEPARATOR.join(parts[:n]) for n in range(len(parts), 0, -1)]


def filter_units(items):
    """{filter name: set of (directory, stem)} for the files in each filter and below it (an entry point or an
    external file is no unit)."""
    out = {}
    for it, _top, directory, stem in unit_rows(items):
        for name in ancestors(it.filter):
            out.setdefault(name, set()).add((directory, stem))
    return out


def alike_key(name):
    """A sub-filter's last segment, lower case, a plural `s` dropped: `dialogs` and `Dialog` are one purpose."""
    last = name.rsplit(FILTER_SEPARATOR, 1)[-1].lower()
    return last[:-len(PLURAL_SUFFIX)] if last.endswith(PLURAL_SUFFIX) and len(last) > 3 else last


def layout_rows(items, decls):
    """[(rule id, filter name or None, Include or None, excerpt), ...] for the layout rules over one whole file:
    F1r (entry points and filed items), F1u / F1e (filters with one unit or none), F1d (alike sub-filters)."""
    out = []
    for it in items:
        if EXTERNAL_MARK in it.include:
            continue
        stem = path_parts(it.include)[1]
        if it.filter is None and stem not in ENTRY_STEMS:
            out.append(("F1r", None, it.include,
                        "%s has no filter (only main / app / helbreath_game stay at the root)" % it.include))
        elif it.filter is not None and stem in ENTRY_STEMS:
            out.append(("F1r", None, it.include, "%s is an entry point filed in '%s'; it stays at the root"
                        % (it.include, it.filter)))
    units = filter_units(items)
    names = set(decls) | {a for it in items if it.filter for a in ancestors(it.filter)}
    for name in sorted(names):
        held = units.get(name, set())
        if not held and name in decls:
            out.append(("F1e", name, None, "filter '%s' is declared and holds no file" % name))
        elif len(held) == 1 and FILTER_SEPARATOR in name:
            out.append(("F1u", name, None, "sub-filter '%s' holds one unit (%s)" % (name, sorted(held)[0][1])))
    by_purpose = {}
    for name in sorted(names):
        if FILTER_SEPARATOR in name:
            by_purpose.setdefault((top_level(name), alike_key(name)), []).append(name)
    for (_top, _key), group in sorted(by_purpose.items()):
        if len(group) >= 2:
            text = "sub-filters %s name one purpose" % " and ".join("'%s'" % g for g in group)
            out.extend(("F1d", member, None, text) for member in group)  # one row per member: the changed one reports
    return out


def waived(lines, line):
    """True when the item's line, or the line above it, carries a `<!-- family-ok: <why> -->` comment."""
    return any(0 <= i < len(lines) and WAIVER.search(lines[i]) for i in (line, line - 1))


def judge(new_text, old_text, whole=True):
    """[(rule id, line index, excerpt), ...] for what `new_text` adds or re-files relative to `old_text` (None: a new
    file, everything counts). Families and F1r are judged on the items; F1u / F1e / F1d only for a whole file. A
    layout finding counts when its filter or item changed. Sorted by rule id, then line."""
    if len(new_text) > TEXT_MAX_CHARS:
        return []
    items = parse_items(new_text)
    flags = family_flags(items)
    old_items = parse_items(old_text) if old_text is not None else []
    before = {it.include: it.filter for it in old_items}
    lines = new_text.split("\n")
    line_of = {it.include: it.line for it in items}
    out = []
    for it in items:
        flag = flags.get(it.include)
        if flag is None or before.get(it.include) == it.filter or waived(lines, it.line):
            continue
        out.append((RULE_OF_KIND[flag.kind], it.line, excerpt(describe(it.include, it.filter, flag))))
    decls = declarations(new_text) if whole else {}
    old_decls = declarations(old_text) if old_text is not None and whole else {}
    old_units = filter_units(old_items)
    new_units = filter_units(items)
    now = {it.include: it.filter for it in items}
    seen = set()
    for rid, name, include, text in layout_rows(items, decls):
        if include is not None:
            if include in before and before[include] == now[include]:
                continue
            line = line_of.get(include, 0)
        else:
            if not whole:
                continue
            line = decls.get(name, 0)
            existed = name in old_decls or name in old_units
            if (old_text is not None and existed and old_units.get(name) == new_units.get(name)
                    and (name in old_decls) == (name in decls)):
                continue
        if (rid, text) in seen or waived(lines, line):
            continue
        seen.add((rid, text))
        out.append((rid, line, excerpt(text)))
    return sorted(out, key=lambda row: (row[0], row[1]))


def group_by_rule(rows):
    """[(rule id, [(line index, excerpt), ...]), ...] for the rows judge() returned."""
    grouped = {}
    for rid, line, text in rows:
        grouped.setdefault(rid, []).append((line, text))
    return sorted(grouped.items())


def filters_rel(path):
    """The src/-relative path of a project's filters file we police, or None."""
    if not isinstance(path, str) or not path.lower().endswith(FILTERS_SUFFIX):
        return None
    p = path.replace("\\", "/")
    low = "/" + p.lower()  # a relative path has no leading slash for the segment test
    if any(seg in low for seg in SKIP_SEGMENTS):
        return None
    m = SRC_FILTERS.search(p)
    return m.group(1) if m else None


def evaluate_tool(event, offline=False):
    """[(rel, rule id, [(line index, excerpt), ...], whole), ...] for a Write/Edit/MultiEdit of a filters file."""
    tool = event.get("tool_name") or ""
    ti = event.get("tool_input")
    if tool not in ("Write", "Edit", "MultiEdit") or not isinstance(ti, dict):
        return []
    path = ti.get("file_path")
    rel = filters_rel(path)
    if rel is None:
        return []
    disk = None if offline else read_file(path)
    if tool == "Write":
        content = ti.get("content")
        if not isinstance(content, str):
            return []
        new_text, old_text, whole = content, disk, True
    else:
        edits = edits_of(tool, ti)
        if not edits or not all(isinstance(e[0], str) and isinstance(e[1], str) for e in edits):
            return []
        if disk is not None:
            new_text = apply_edits(disk, edits)
            if new_text is None:
                return []
            old_text, whole = disk, True
        else:  # a snippet: the new text alone, against the text it replaces
            new_text = "\n".join(e[1] for e in edits)
            old_text, whole = "\n".join(e[0] for e in edits), False
    new_text = new_text.replace("\r\n", "\n")
    return [(rel, rid, found, whole) for rid, found in group_by_rule(judge(new_text, old_text, whole))]


def command_items(cmd):
    """{Include: Filter} for every item block a command spells out (quotes may be escaped with `\\` or a backtick,
    the filter's `\\` doubled for a Python string; the gap between the tag and its filter may be \\r\\n, indent or
    a string join)."""
    out = {}
    for m in SHELL_ITEM.finditer(cmd):
        include = collapse_backslashes(m.group(1))
        if REAL_NAME.match(include):  # a template hole (`scripts\{c}`) or a variable is not a file name
            out[include] = normalize_filter(m.group(2))
    return out


def project_filters_text(event, cmd):
    """The on-disk text of the one project's filters file a command names, or None (none, several or unreadable)."""
    names = sorted(set(PROJECT_NAME.findall(cmd)))
    if len(names) != 1:
        return None
    name = names[0]
    snapshot = event.get("filters_snapshot_dir")
    if snapshot:
        return read_file(os.path.join(snapshot, name + FILTERS_SUFFIX))
    root = event.get("project_dir") or w3_root(event)
    if not root:
        return None
    root = os.path.normpath(msys_to_windows(root))
    for sub in (("src", name), ("src", "tools", name)):
        text = read_file(os.path.join(root, *sub, name + FILTERS_SUFFIX))
        if text is not None:
            return text
    return None


def evaluate_shell(event):
    """[(rule id, excerpt), ...] for a command that files a family member flat in a filters file."""
    tool = event.get("tool_name") or ""
    ti = event.get("tool_input")
    if tool not in ("Bash", "PowerShell") or not isinstance(ti, dict):
        return []
    cmd = ti.get("command")
    if not isinstance(cmd, str) or FILTERS_SUFFIX not in cmd or "<Filter>" not in cmd or len(cmd) > SHELL_MAX_CHARS:
        return []
    added = command_items(cmd)
    if not added:
        return []
    disk = project_filters_text(event, cmd)
    on_disk = {it.include: it.filter for it in parse_items(disk)} if disk is not None else {}
    merged = dict(on_disk)
    merged.update(added)
    flags = family_flags([Item(0, include, filt) for include, filt in merged.items()])
    out = []
    for include, filt in sorted(added.items()):
        flag = flags.get(include)
        if flag is not None and on_disk.get(include) != filt:
            out.append((RULE_OF_KIND[flag.kind], excerpt(describe(include, filt, flag))))
    return sorted(out)


def log_rows(event, tool_hits, shell_hits, ms):
    ts = time.strftime("%Y-%m-%dT%H:%M:%S%z")
    rows = [{
        "ts": ts, "mode": "enforce" if rid in ENFORCE else MODE, "rule": rid,
        "tool": event.get("tool_name"), "file": rel, "whole": whole, "n": len(found),
        "lines": [ln + 1 for ln, _ in found[:SAMPLE_MAX]], "sample": [t for _, t in found[:SAMPLE_MAX]],
        "session": event.get("session_id"), "agent": event.get("agent_id"),
        "ms": ms, "msg": MSG.get(rid, ""),
    } for rel, rid, found, whole in tool_hits]
    for rid in sorted({rid for rid, _text in shell_hits}):
        texts = [text for r, text in shell_hits if r == rid]
        rows.append({
            "ts": ts, "mode": "enforce" if rid in ENFORCE else MODE, "rule": rid,
            "tool": event.get("tool_name"), "file": None, "whole": None, "n": len(texts),
            "lines": [], "sample": texts[:SAMPLE_MAX],
            "session": event.get("session_id"), "agent": event.get("agent_id"),
            "ms": ms, "msg": MSG.get(rid, ""),
        })
    return rows


def decide(event, tool_hits, shell_hits, enforce=None):
    """The PreToolUse deny for the hits whose id is enforced, or None. Never in the real ENFORCE."""
    enforce = ENFORCE if enforce is None else enforce
    reasons = ["%s: %s:%d `%s` - %s" % (rid, rel, found[0][0] + 1, found[0][1], MSG.get(rid, ""))
               for rel, rid, found, _whole in tool_hits if rid in enforce]
    reasons += ["%s: `%s` - %s" % (rid, text, MSG.get(rid, "")) for rid, text in shell_hits if rid in enforce]
    if not reasons:
        return None
    return {"hookSpecificOutput": {"hookEventName": "PreToolUse", "permissionDecision": "deny",
                                   "permissionDecisionReason": " | ".join(reasons)}}


# ---- audit: the whole-file invariant, for a verify script or a git pre-commit hook -------------------------------
AUDIT_SKIP_DIRS = frozenset({"obj", "__pycache__", ".git", "node_modules"})
VCXPROJ_ITEM = re.compile(r'<(?:ClCompile|ClInclude)\s+Include="([^"]*)"')


def audit_project(filters_path):
    """([(rule id, line index, excerpt), ...] every finding of the whole file, [Include, ...] items of the sibling
    .vcxproj that the filters file does not list at all, [error text, ...] for a file that could not be judged)."""
    text = read_file(filters_path)
    if text is None:
        return [], [], ["unreadable or over %d bytes: not judged" % FILE_MAX_BYTES]
    if len(text) > TEXT_MAX_CHARS:
        return [], [], ["over %d characters: not judged" % TEXT_MAX_CHARS]
    findings = judge(text, None)
    project_path = filters_path[:-len(FILTERS_SUFFIX)] + PROJECT_SUFFIX
    project_text = read_file(project_path)
    errors = []
    if project_text is None and os.path.exists(project_path):
        errors.append("the project file is unreadable or over %d bytes: its items were not compared" % FILE_MAX_BYTES)
    listed = {it.include for it in parse_items(text)}
    missing = []
    if project_text is not None:
        for include in VCXPROJ_ITEM.findall(mask_comments(project_text)):
            if include not in listed and EXTERNAL_MARK not in include:
                missing.append(include)
    return findings, sorted(set(missing)), errors


def ascii_line(text):
    """text with every non-ASCII character escaped, so a cp1252 console cannot raise on it."""
    return text.encode("ascii", "backslashreplace").decode("ascii")


def audit(root):
    """Print every finding under root/src; return (violations, errors). An error is a file that could not be judged,
    or no filters file at all: the caller must not read it as a pass."""
    violations = 0
    errors = 0
    files_seen = 0
    for dirpath, dirs, files in os.walk(os.path.join(root, "src")):
        dirs[:] = sorted(d for d in dirs if d not in AUDIT_SKIP_DIRS)
        for name in sorted(files):
            if not name.endswith(FILTERS_SUFFIX):
                continue
            files_seen += 1
            path = os.path.join(dirpath, name)
            findings, missing, problems = audit_project(path)
            rel = os.path.relpath(path, root).replace("\\", "/")
            for rid, line, text in findings:
                print(ascii_line("%s %s:%d %s" % (rid, rel, line + 1, text)))
            for include in missing:
                print(ascii_line("F1r %s: %s is in the project and not in the filters file" % (rel, include)))
            for problem in problems:
                print(ascii_line("F1-error %s: %s" % (rel, problem)))
            violations += len(findings) + len(missing)
            errors += len(problems)
    if files_seen == 0:
        print(ascii_line("F1-error %s: no .vcxproj.filters found under src/" % root))
        errors += 1
    print("filters audit: %d violation(s), %d error(s)" % (violations, errors))
    return violations, errors


# ---- self-test -------------------------------------------------------------------------------------
PERF_ITEMS = 20_000  # a project of this many files: the largest real one has about 280
PERF_SECONDS = 1.0  # what it may take; the hook timeout is 10 s
FIXTURE_PATH = "src/server/server.vcxproj.filters"


def entry(include, filt, kind=None):
    tag = kind or ("ClInclude" if include.endswith(".h") else "ClCompile")
    if filt is None:
        return '    <%s Include="%s" />\n' % (tag, include)
    return '    <%s Include="%s">\n      <Filter>%s</Filter>\n    </%s>\n' % (tag, include, filt, tag)


def doc(*entries, declare=(), declared_used=True):
    """A filters file: one item group of (include, filter) pairs, with its filter declarations (and any extra); with
    declared_used False only the extra ones are declared, so a filter exists only through its items."""
    declared = sorted(({f for _i, f in entries if f} if declared_used else set()) | set(declare))
    decl = "".join('    <Filter Include="%s">\n      <UniqueIdentifier>{0}</UniqueIdentifier>\n    </Filter>\n' % f
                   for f in declared)
    return ('<?xml version="1.0" encoding="utf-8"?>\n<Project ToolsVersion="4.0" '
            'xmlns="http://schemas.microsoft.com/developer/msbuild/2003">\n  <ItemGroup>\n' + decl +
            '  </ItemGroup>\n  <ItemGroup>\n' + "".join(entry(i, f) for i, f in entries) + '  </ItemGroup>\n</Project>\n')


def waive(text, *includes):
    """text with a family-ok comment on the line above each named item."""
    for include in includes:
        marker = '    <%s Include="%s">' % ("ClInclude" if include.endswith(".h") else "ClCompile", include)
        text = text.replace(marker, "    <!-- family-ok: kept together on purpose -->\n" + marker, 1)
    return text


WORLD = [("world_config.cpp", "helbreath"), ("world_config.h", "helbreath"), ("world_runtime.cpp", "helbreath"),
         ("world_runtime_chat.cpp", "helbreath")]
WORLD_SUB = [(i, "helbreath\\world") for i, _f in WORLD]

# (rule, new text, old text or None, must fire). The rule must hit (or not) among the ids the write reports.
CASES = [
    # F1p: a name-prefix family sitting flat
    ("F1p", doc(*WORLD), None, True),
    ("F1p", doc(("account_screen.cpp", "helbreath"), ("account_form.cpp", "helbreath")), None, True),
    ("F1p", doc(*WORLD[:3], ("world_runtime_hook_points.cpp", "helbreath")), doc(*WORLD[:3]), True),
    # the new file joins a family whose other members are already in the sub-filter
    ("F1p", doc(*WORLD_SUB, ("world_runtime_hook_points.cpp", "helbreath")), doc(*WORLD_SUB), True),
    ("F1p", doc(("light_source.h", "engine"), ("light_field.h", "engine\\ui"), ("light_shaders.h", "engine")), None, True),
    # a file moved OUT of its sub-filter is re-filed flat
    ("F1p", doc(*WORLD_SUB[:3], ("world_runtime_chat.cpp", "helbreath")), doc(*WORLD_SUB), True),
    ("F1p", doc(("tile_atlas.cpp", "engine"), ("tile_variant.cpp", "engine")).replace("\n", "\r\n").replace("\r\n", "\n"),
     None, True),
    ("F1p", doc(("a_one.cpp", "window"), ("a_two.cpp", "window")), doc(("a_one.cpp", "window")), True),
    # the user's own example
    ("F1p", doc(("world_runtime_self_test.cpp", "helbreath"), ("world_runtime_self_test_groundwork_b.cpp", "helbreath")),
     None, True),
    # F1p must not fire
    ("F1p", doc(*WORLD_SUB), None, False),  # already in its sub-filter
    ("F1p", doc(("tile_atlas.cpp", "engine"), ("tile_atlas.h", "engine")), None, False),  # one stem: a class and its header
    ("F1p", doc(("sprite.cpp", "engine"), ("sprite.h", "engine"), ("sprite_collection.cpp", "engine")), None, True),
    ("F1p", doc(("app.cpp", None), ("app.h", None), ("app_config.cpp", "application")), None, False),  # entry point
    ("F1p", doc(("tile_atlas.cpp", "engine"), ("light_field.cpp", "engine")), None, False),  # different prefixes
    ("F1p", doc(("tile_atlas.cpp", "engine"), ("tile_variant.cpp", "helbreath")), None, False),  # one stem per top-level
    ("F1p", doc(*WORLD), doc(*WORLD), False),  # an old violation the write does not touch
    ("F1p", doc(*WORLD, ("zeta.cpp", "helbreath")), doc(*WORLD), False),  # touching an unrelated item
    ("F1p", doc(("main.cpp", None), ("main_menu.cpp", "helbreath"), ("main_loop.cpp", "helbreath")), doc(), True),
    ("F1p", doc(("main.cpp", None), ("main_menu.cpp", "helbreath")), None, False),
    ("F1p", doc(("world_a.cpp", None), ("world_b.cpp", None)), None, False),  # no filter at all: not this rule
    ("F1p", doc(("$(SolutionDir)external\\stb_a.c", "engine"), ("$(SolutionDir)external\\stb_b.c", "engine")), None, False),
    ("F1p", doc(*WORLD).replace("<ItemGroup>\n    <ClCompile Include=\"world_config.cpp\">",
                                 "<ItemGroup>\n    <!-- family-ok: kept together on purpose -->\n"
                                 "    <ClCompile Include=\"world_config.cpp\">", 1), None, True),  # the others still fire
    # F1f: a physical folder
    ("F1f", doc(("util\\ascii.h", "engine"), ("util\\config.cpp", "engine")), None, True),
    ("F1f", doc(("util\\ascii.h", "engine"), ("util\\config.cpp", "engine\\util"), ("util\\log.h", "engine\\util")),
     None, True),
    ("F1f", doc(("scripts/entity/a.cpp", "helbreath"), ("scripts/entity/b.cpp", "helbreath")), None, True),
    ("F1f", doc(("util\\a.h", "engine"), ("util\\b.h", "engine"), ("util\\c.h", "engine")), doc(("util\\a.h", "engine")), True),
    ("F1f", doc(("util\\ascii.h", "engine\\util"), ("util\\config.cpp", "engine\\util")), None, False),  # sub-filtered
    ("F1f", doc(("util\\ascii.h", "engine")), None, False),  # one file in its folder
    ("F1f", doc(("util\\ascii.h", "engine"), ("game\\config.h", "engine")), None, False),  # different folders
    ("F1f", doc(("util\\ascii.h", "engine"), ("util\\config.h", "helbreath")), None, False),  # one file per top-level
    ("F1f", doc(("util\\ascii.h", "engine"), ("util\\config.h", "engine")), doc(("util\\ascii.h", "engine"),
                                                                                  ("util\\config.h", "engine")), False),
    # F1s: a purpose suffix
    ("F1s", doc(("spell_service.cpp", "helbreath"), ("item_service.cpp", "helbreath"), ("map_service.cpp", "helbreath")),
     None, True),
    ("F1s", doc(("a_dialog.cpp", "helbreath\\dialogs"), ("b_dialog.cpp", "helbreath\\dialogs"),
                ("c_dialog.cpp", "helbreath\\dialogs"), ("d_dialog.cpp", "helbreath")), doc(), True),
    ("F1s", doc(("spell_service.cpp", "helbreath"), ("item_service.cpp", "helbreath")), None, False),  # two stems only
    ("F1s", doc(("spell_service.cpp", "helbreath"), ("spell_service.h", "helbreath"), ("item_service.h", "helbreath")),
     None, False),
    ("F1s", doc(("a_service.cpp", "helbreath\\services"), ("b_service.cpp", "helbreath\\services"),
                ("c_service.cpp", "helbreath\\services")), None, False),
    ("F1s", doc(("a_service.cpp", "helbreath"), ("b_service.cpp", "engine"), ("c_service.cpp", "window")), None, False),
    ("F1s", doc(("service.cpp", "helbreath"), ("item.cpp", "helbreath"), ("map.cpp", "helbreath")), None, False),
    ("F1p", doc(("world_a.cpp", "helbreath")).replace("</ItemGroup>\n</Project>", "<!-- <ClCompile Include=\"world_b.cpp\">"
     "<Filter>helbreath</Filter></ClCompile> --></ItemGroup>\n</Project>"), None, False),  # a commented-out item
    ("F1f", doc(("$(SolutionDir)external\\a.c", "engine"), ("$(SolutionDir)external\\b.c", "engine")), None, False),
    # F1f: a .cpp and its .h are one unit
    ("F1f", doc(("util\\a.cpp", "engine"), ("util\\a.h", "engine")), None, False),
    ("F1f", doc(("util\\a.cpp", "engine"), ("util\\a.h", "engine"), ("util\\b.h", "engine")), None, True),
    # F1r: only main / app / helbreath_game stay unfiltered, and they stay unfiltered
    ("F1r", doc(("a.cpp", None)), None, True),
    ("F1r", doc(("app.cpp", "application")), None, True),
    ("F1r", doc(("helbreath_game.h", "helbreath")), None, True),
    ("F1r", doc(("main.cpp", None), ("app.cpp", None), ("app.h", None), ("helbreath_game.cpp", None), ("b.cpp", "engine")),
     None, False),
    ("F1r", doc(("$(SolutionDir)external\\x.c", None)), None, False),
    ("F1r", doc(("a.cpp", None)), doc(("a.cpp", None)), False),  # an old violation the write does not touch
    ("F1r", doc(("a.cpp", None), ("b.cpp", None)), doc(("a.cpp", None)), True),
    # F1u: no single-unit sub-filter
    ("F1u", doc(("a.cpp", "engine\\ui")), None, True),
    ("F1u", doc(("a.cpp", "engine\\ui"), ("a.h", "engine\\ui")), None, True),  # a pair is one unit
    ("F1u", doc(("a.cpp", "engine\\ui\\x"), ("b.cpp", "engine\\ui\\y")), None, True),  # each leaf holds one unit
    ("F1u", doc(("a.cpp", "engine\\ui"), ("b.cpp", "engine\\ui")), None, False),
    ("F1u", doc(("a.cpp", "engine")), None, False),  # a top-level filter may hold one unit
    ("F1u", doc(("a.cpp", "engine\\ui")), doc(("a.cpp", "engine\\ui")), False),  # unchanged
    ("F1u", doc(("main.cpp", None), ("a.cpp", "engine\\ui"), ("b.cpp", "engine\\ui")), None, False),
    ("F1u", doc(("app.cpp", None), ("a.cpp", "engine\\ui")).replace("    <Filter Include", "    <!-- family-ok: x -->\n    <Filter Include"),
     None, False),
    # F1e: no empty filter
    ("F1e", doc(("a.cpp", "engine"), declare=("window",)), None, True),
    ("F1e", doc(("a.cpp", "engine"), declare=("helbreath\\old",)), None, True),
    ("F1e", doc(("a.cpp", "engine")), None, False),
    ("F1e", doc(("a.cpp", "engine\\x\\y"), ("b.cpp", "engine\\x\\y"), declare=("engine\\x",)), None, False),  # holds files below
    ("F1e", doc(("a.cpp", "engine"), declare=("window",)), doc(("a.cpp", "engine"), declare=("window",)), False),
    ("F1e", doc(("a.cpp", "engine\\y"), ("b.cpp", "engine\\y"), declare=("engine",)), doc(("a.cpp", "engine"),
                                                                                            ("b.cpp", "engine")), False),
    # F1d: no two sub-filters for one purpose
    ("F1d", doc(("a.cpp", "helbreath\\dialog"), ("b.cpp", "helbreath\\dialog"), ("c.cpp", "helbreath\\dialogs"),
                ("d.cpp", "helbreath\\dialogs")), None, True),
    ("F1d", doc(("a.cpp", "engine\\x\\ui"), ("b.cpp", "engine\\x\\ui"), ("c.cpp", "engine\\ui"), ("d.cpp", "engine\\ui")),
     None, True),
    ("F1d", doc(("a.cpp", "helbreath\\dialogs"), ("b.cpp", "helbreath\\dialogs"), ("c.cpp", "engine\\dialogs"),
                ("d.cpp", "engine\\dialogs")), None, False),  # different top-level filters
    ("F1d", doc(("a.cpp", "helbreath\\items"), ("b.cpp", "helbreath\\items"), ("c.cpp", "helbreath\\spells"),
                ("d.cpp", "helbreath\\spells")), None, False),
    ("F1d", doc(("a.cpp", "helbreath\\status"), ("b.cpp", "helbreath\\status"), ("c.cpp", "helbreath\\statu"),
                ("d.cpp", "helbreath\\statu")), None, True),
    # F1d: reported at the member that changed, so a new sub-filter beside an old one fires
    ("F1d", doc(("a.cpp", "helbreath\\dialogs"), ("b.cpp", "helbreath\\dialogs"), ("c.cpp", "helbreath\\dialog"),
                ("d.cpp", "helbreath\\dialog")), doc(("a.cpp", "helbreath\\dialogs"), ("b.cpp", "helbreath\\dialogs")), True),
    ("F1d", doc(("a.cpp", "helbreath\\dialogs"), ("b.cpp", "helbreath\\dialogs"), ("c.cpp", "helbreath\\dialog"),
                ("d.cpp", "helbreath\\dialog")), doc(("a.cpp", "helbreath\\dialogs"), ("b.cpp", "helbreath\\dialogs"),
                                                     ("c.cpp", "helbreath\\dialog"), ("d.cpp", "helbreath\\dialog")), False),
    ("F1d", doc(("a.cpp", "helbreath\\dialogs"), ("b.cpp", "helbreath\\dialogs"), ("e.cpp", "helbreath\\dialogs"),
                ("c.cpp", "helbreath\\dialog"), ("d.cpp", "helbreath\\dialog")),
     doc(("a.cpp", "helbreath\\dialogs"), ("b.cpp", "helbreath\\dialogs"), ("c.cpp", "helbreath\\dialog"),
         ("d.cpp", "helbreath\\dialog")), True),  # touching either side of an existing pair reports it
    # a filter that exists only through its items (never declared) is still the same filter before and after
    ("F1u", doc(("a.cpp", "engine\\ui"), ("z.cpp", "engine"), declared_used=False),
     doc(("a.cpp", "engine\\ui"), ("y.cpp", "engine"), declared_used=False), False),
    ("F1u", doc(("a.cpp", "engine\\ui"), ("z.cpp", "engine"), declared_used=False), None, True),
    # F1p / F1s: a word spread over two or more sub-filters is not a purpose
    ("F1p", doc(("world_a.cpp", "helbreath\\a"), ("world_b.cpp", "helbreath\\b"), ("world_c.cpp", "helbreath"),
                ("world_d.cpp", "helbreath")), None, False),
    ("F1p", doc(("game.h", "application"), ("game_settings.cpp", "application\\settings"),
                ("sound_settings.cpp", "application\\settings")), None, False),  # one flat stem, sub-filter not named game
    ("F1p", doc(("tile_a.cpp", "engine\\gfx"), ("tile_b.cpp", "engine\\gfx"), ("tile_c.cpp", "engine")), None, False),
    ("F1p", doc(("tile_a.cpp", "engine\\tile"), ("tile_b.cpp", "engine\\tile"), ("tile_c.cpp", "engine")), None, True),
    ("F1p", doc(("tile_a.cpp", "engine\\tiles"), ("tile_b.cpp", "engine\\tiles"), ("tile_c.cpp", "engine")), None, True),
    ("F1p", doc(("tile_a.cpp", "engine\\gfx"), ("tile_c.cpp", "engine"), ("tile_d.cpp", "engine")), None, True),  # two flat
    ("F1p", doc(("tile_a.cpp", "engine\\gfx"), ("tile_c.cpp", "engine\\gfx"), ("tile_d.cpp", "engine")), None, False),
    ("F1p", doc(("tile_a.cpp", "engine\\gfx"), ("tile_b.cpp", "engine\\ui")), None, False),
    ("F1p", doc(("ui_a.cpp", "engine\\ui"), ("ui_b.cpp", "engine\\ui"), ("ui_frame.cpp", "engine")), None, True),
    ("F1p", doc(("world_runtime.cpp", "helbreath"), ("world_runtime_chat.cpp", "helbreath"),
                ("world_config.cpp", "helbreath\\a"), ("world_map.cpp", "helbreath\\b")), None, True),  # the two-word prefix
    ("F1p", doc(("world_runtime.cpp", "helbreath"), ("world_config.cpp", "helbreath\\a"),
                ("world_map.cpp", "helbreath\\b"), ("world_x.cpp", "helbreath\\c")), None, False),
    ("F1s", doc(("a_service.cpp", "helbreath"), ("b_service.cpp", "helbreath"), ("c_service.cpp", "helbreath\\x"),
                ("d_service.cpp", "helbreath\\y")), None, False),
    ("F1s", doc(("a_service.cpp", "helbreath"), ("b_service.cpp", "helbreath"), ("c_service.cpp", "helbreath"),
                ("d_service.cpp", "helbreath\\x")), None, True),
    ("F1s", doc(("a_service.cpp", "helbreath"), ("b_service.cpp", "helbreath"), ("c_service.cpp", "helbreath\\services")),
     None, True),  # the sub-filter is named for the word: two stray services fire even below the bar of three
]

# (rule, command, filters text on disk or None, must fire). Items spelled out in a command, laid over the disk file.
HEREDOC = ("python - <<'EOF'\np = \"src/server/server.vcxproj.filters\"\nt = open(p, encoding=\"utf-8\", newline=\"\").read()\n"
           "a = '    <ClCompile Include=\"world_runtime.cpp\">\\r\\n      <Filter>helbreath</Filter>\\r\\n    </ClCompile>\\r\\n'\n"
           "t = t.replace(a, a + '    <ClCompile Include=\"world_runtime_chat.cpp\">\\r\\n      <Filter>helbreath</Filter>\\r\\n"
           "    </ClCompile>\\r\\n', 1)\nopen(p, \"w\", encoding=\"utf-8\", newline=\"\").write(t)\nEOF\n")
POWERSHELL = ("$f = 'src\\shared\\shared.vcxproj.filters'; $u = [IO.File]::ReadAllText($f)\n"
              "$old = \"    <ClInclude Include=`\"game\\entity_registry.h`\">`r`n      <Filter>helbreath</Filter>`r`n    </ClInclude>\"\n"
              "$u = $u.Replace($old, $old + $nl + \"    <ClInclude Include=`\"game\\entity_action.h`\">\" + $nl + "
              "\"      <Filter>helbreath</Filter>\" + $nl + \"    </ClInclude>\")\n[IO.File]::WriteAllText($f, $u)\n")
BYTES = ("python - <<'EOF'\nold = b'    <ClInclude Include=\"a.h\">\\n      <Filter>helbreath\\\\dialogs</Filter>\\n    </ClInclude>'\n"
         "new = old + b'    <ClInclude Include=\"dialogs.h\">\\n      <Filter>helbreath\\\\dialogs</Filter>\\n    </ClInclude>'\n"
         "open('src/client/client.vcxproj.filters', 'wb').write(b)\nEOF\n")
TEMPLATE = ("python - <<'EOF'\np = 'src/shared/shared.vcxproj.filters'\nfor c in 'ch':\n"
            "    a = f'    <ClCompile Include=\"scripts\\\\{c}\">\\r\\n      <Filter>helbreath</Filter>\\r\\n    </ClCompile>'\n"
            "    b = f'    <ClCompile Include=\"scripts\\\\{c}2\">\\r\\n      <Filter>helbreath</Filter>\\r\\n    </ClCompile>'\nEOF\n")
SHELL_DISK = doc(("world_config.cpp", "helbreath"), ("world_runtime.cpp", "helbreath"), ("zeta.cpp", "helbreath"))
SHELL_CASES = [
    ("F1p", HEREDOC, SHELL_DISK, True),
    ("F1p", HEREDOC, None, True),  # no file on disk: the command's own two items make the family
    ("F1p", POWERSHELL.replace("game\\", "").replace("entity_action", "entity_x"),
     doc(("entity_registry.h", "helbreath"), ("entity_z.h", "helbreath")), True),
    ("F1f", POWERSHELL, doc(("game\\entity_registry.h", "helbreath"), ("game\\player.h", "helbreath")), True),
    ("F1p", BYTES.replace("dialogs.h", "dialog_x.h").replace("a.h", "dialog_y.h"), doc(), False),  # sub-filtered
    ("F1p", HEREDOC.replace("<Filter>helbreath</Filter>", "<Filter>helbreath\\\\world</Filter>"), SHELL_DISK, False),
    ("F1p", HEREDOC, doc(("world_config.cpp", "helbreath\\world"), ("world_runtime.cpp", "helbreath"),
                         ("world_runtime_chat.cpp", "helbreath")), False),  # the command changes nothing on disk
    ("F1p", HEREDOC.replace("world_runtime_chat", "tile_chat"), doc(("world_config.cpp", "helbreath"),
                                                                    ("world_runtime.cpp", "helbreath")), False),
    ("F1p", "grep -B1 -A1 \"world_runtime.cpp\" src/server/server.vcxproj.filters", SHELL_DISK, False),
    ("F1p", HEREDOC.replace("world_runtime.cpp", "zeta.cpp").replace("world_runtime_chat.cpp", "world_x.cpp"),
     doc(("world_config.cpp", "helbreath"), ("zeta.cpp", "helbreath")), True),  # the family partner is on disk only
    ("F1p", HEREDOC.replace("world_runtime.cpp", "zeta.cpp").replace("world_runtime_chat.cpp", "world_x.cpp"),
     doc(("zeta.cpp", "helbreath")), False),
    ("F1p", "grep -c \"<Filter>\" src/server/server.vcxproj.filters", SHELL_DISK, False),
    ("F1f", TEMPLATE, doc(), False),  # a template hole is no file
    ("F1p", "echo '<ClCompile Include=\"world_runtime_chat.cpp\"><Filter>helbreath</Filter></ClCompile>' > x.txt",
     SHELL_DISK, False),  # does not name a filters file
]


def as_write(path, text):
    return {"tool_name": "Write", "tool_input": {"file_path": path, "content": text}}


def hit_ids(event, offline=True):
    return {rid for _rel, rid, _found, _whole in evaluate_tool(event, offline)}


def shell_event(cmd, snapshot_dir, tool="Bash"):
    ev = {"tool_name": tool, "tool_input": {"command": cmd}}
    if snapshot_dir:
        ev["filters_snapshot_dir"] = snapshot_dir
    return ev


def run_self_test():
    """(case count, [failure, ...]): the table, the disk path (Edit, MultiEdit, a snippet), the shell path, the log
    line, the deny path, and hostile input."""
    import json
    import tempfile
    failures = []
    count = len(CASES) + len(SHELL_CASES)
    for rid in MSG:
        if not any(c[0] == rid and c[3] for c in CASES) or not any(c[0] == rid and not c[3] for c in CASES):
            failures.append("%s lacks a must-fire or must-not-fire case" % rid)
        if not any(c[0] == rid and c[3] for c in SHELL_CASES) and rid in ("F1f", "F1p"):
            failures.append("%s lacks a must-fire shell case" % rid)
    for rid, new_text, old_text, want in CASES:
        got = rid in {r for r, _l, _t in judge(new_text, old_text)}
        if got != want:
            failures.append("%s must %s: %r (old: %s)" % (rid, "fire" if want else "not fire", new_text[:120],
                                                       "none" if old_text is None else "given"))
    with tempfile.TemporaryDirectory(prefix="f1_selftest_") as tmp:
        for number, (rid, cmd, disk, want) in enumerate(SHELL_CASES):
            names = PROJECT_NAME.findall(cmd)
            for tool in ("Bash", "PowerShell"):
                snap = os.path.join(tmp, "snap_%d_%s" % (number, tool))
                os.makedirs(snap)
                if disk is not None:
                    with open(os.path.join(snap, (names[0] if names else "server") + FILTERS_SUFFIX), "w",
                              encoding="ascii", newline="") as fh:
                        fh.write(disk)
                got = rid in {r for r, _t in evaluate_shell(shell_event(cmd, snap, tool))}
                if got != want:
                    failures.append("shell %s must %s (%s): %r" % (rid, "fire" if want else "not fire", tool, cmd[:100]))
        count += len(SHELL_CASES)  # each case runs under Bash and PowerShell
        # the real entry: a Write through evaluate_tool on a Windows path, offline
        count += 12
        bad = doc(*WORLD)
        if "F1p" not in hit_ids(as_write(FQW + "\\src\\server\\server.vcxproj.filters", bad)):
            failures.append("F1p must fire through evaluate_tool on a Windows path")
        if "F1p" not in hit_ids(as_write("/c/x/Helbreath/src/server/server.vcxproj.filters", bad)):
            failures.append("F1p must fire through evaluate_tool on an MSYS path")
        if evaluate_tool({"tool_name": "Read", "tool_input": {"file_path": FIXTURE_PATH}}):
            failures.append("evaluate_tool judged a Read")
        if evaluate_tool({"tool_name": "NotebookEdit", "tool_input": {"file_path": FIXTURE_PATH}}):
            failures.append("evaluate_tool judged a NotebookEdit")
        for quiet in ("src/server/server.vcxproj", "src/server/server.cpp", "docs/server.vcxproj.filters",
                      "working/.claude-working/x/src/server/server.vcxproj.filters",
                      "build/src/server/server.vcxproj.filters", "external/src/a/a.vcxproj.filters"):
            if evaluate_tool(as_write(quiet, bad), offline=True):
                failures.append("evaluate_tool judged %s" % quiet)
        count += 5
        for malformed in ({"tool_name": "Write"}, {"tool_name": "Write", "tool_input": "x"},
                          {"tool_name": "Write", "tool_input": {"file_path": None}},
                          {"tool_name": "Edit", "tool_input": {"file_path": FIXTURE_PATH}}, {}):
            if evaluate_tool(malformed, offline=True):
                failures.append("evaluate_tool judged a malformed event %r" % (malformed,))
        # on disk: an Edit applies to the file, a MultiEdit applies in order, an edit that does not apply is quiet
        count += 6
        src = os.path.join(tmp, "src", "server")
        os.makedirs(src)
        path = os.path.join(src, "server.vcxproj.filters")
        base = doc(*WORLD[:2], ("zeta.cpp", "helbreath"))
        with open(path, "w", encoding="ascii", newline="") as fh:
            fh.write(base.replace("\n", "\r\n"))
        add = entry("world_runtime.cpp", "helbreath")
        edit = {"tool_name": "Edit", "tool_input": {"file_path": path, "old_string": entry("zeta.cpp", "helbreath"),
                                                    "new_string": entry("zeta.cpp", "helbreath") + add}}
        if "F1p" not in hit_ids(edit, offline=False):
            failures.append("F1p did not fire on an Edit applied to the file on disk")
        unrelated = {"tool_name": "Edit", "tool_input": {"file_path": path, "old_string": "zeta.cpp\">",
                                                         "new_string": "zeta2.cpp\">", "replace_all": True}}
        if hit_ids(unrelated, offline=False):
            failures.append("F1p fired on an Edit of an unrelated item (the family was already flat)")
        multi = {"tool_name": "MultiEdit", "tool_input": {"file_path": path, "edits": [
            {"old_string": entry("zeta.cpp", "helbreath"), "new_string": entry("zeta.cpp", "helbreath") + add},
            {"old_string": add, "new_string": add.replace("helbreath", "helbreath\\world")}]}}
        if "F1p" in hit_ids(multi, offline=False):
            failures.append("F1p fired on a MultiEdit whose second edit moves the file into a sub-filter")
        if "F1u" not in hit_ids(multi, offline=False):
            failures.append("F1u did not fire on a MultiEdit that leaves a sub-filter with one unit")
        lone = {"tool_name": "Edit", "tool_input": {"file_path": FIXTURE_PATH, "old_string": "a",
                                                    "new_string": entry("a.cpp", "engine\\ui")}}
        if hit_ids(lone, offline=True) & {"F1u", "F1e", "F1d"}:
            failures.append("a snippet Edit was judged by a whole-file layout rule")
        count += 2
        nomatch = {"tool_name": "Edit", "tool_input": {"file_path": path, "old_string": "absent text",
                                                       "new_string": add}}
        if hit_ids(nomatch, offline=False):
            failures.append("an Edit that does not apply must stay quiet")
        snippet = {"tool_name": "Edit", "tool_input": {"file_path": FIXTURE_PATH, "old_string": "a",
                                                       "new_string": entry("world_a.cpp", "helbreath") +
                                                       entry("world_b.cpp", "helbreath")}}
        if "F1p" not in hit_ids(snippet, offline=True):
            failures.append("a snippet Edit with a flat family must fire offline")
        with open(path, "w", encoding="ascii", newline="") as fh:
            fh.write(doc(*WORLD).replace("\n", "\r\n"))
        same = {"tool_name": "Write", "tool_input": {"file_path": path, "content": doc(*WORLD)}}
        if hit_ids(same, offline=False):
            failures.append("a Write that leaves the flat family unchanged must stay quiet")
    # non-string input (the harness should never send it, but a rule must not raise on it)
    count += 6
    for bad_input in (123, None, ["x"], {"a": 1}):
        if evaluate_tool(as_write(FIXTURE_PATH, bad_input), offline=True):
            failures.append("evaluate_tool judged a non-string content %r" % (bad_input,))
    for old_new in ((5, "x"), ("x", None)):
        ev = {"tool_name": "Edit", "tool_input": {"file_path": FIXTURE_PATH, "old_string": old_new[0], "new_string": old_new[1]}}
        if evaluate_tool(ev, offline=True):
            failures.append("evaluate_tool judged a non-string edit %r" % (old_new,))
    flag_text = "".join(t for _rel, _rid, found, _w in evaluate_tool(as_write(FIXTURE_PATH, doc(*WORLD)), offline=True)
                        for _l, t in found)
    if "3 flat, 0 filed in 0 sub-filters" not in flag_text:
        failures.append("the family label does not say how the members are filed: %r" % flag_text[:120])
    count += 2
    filed_label = "".join(t for _rel, _rid, found, _w in evaluate_tool(as_write(FIXTURE_PATH, doc(
        ("ui_a.cpp", "engine\\ui"), ("ui_b.cpp", "engine\\ui"), ("ui_frame.cpp", "engine"))), offline=True) for _l, t in found)
    if "1 flat, 2 filed in 1 sub-filters" not in filed_label:
        failures.append("the family label miscounts the filed members: %r" % filed_label[:140])
    pair = doc(("a.cpp", "helbreath\\dialogs"), ("b.cpp", "helbreath\\dialogs"), ("c.cpp", "helbreath\\dialog"),
               ("d.cpp", "helbreath\\dialog"))
    if sum(1 for rid, _l, _t in judge(pair, None) if rid == "F1d") != 1:
        failures.append("one alike pair of sub-filters was reported more than once")
    # the audit: a file it cannot judge is an error (exit 2), never a clean pass
    count += 12
    import contextlib
    import io
    import audit_filters
    with tempfile.TemporaryDirectory(prefix="f1_audit_") as root:
        def run_audit(path):
            sink = io.StringIO()
            with contextlib.redirect_stdout(sink):
                return audit_filters.main(["audit_filters.py", path]), sink.getvalue()

        def put(name, text, binary=False):
            full = os.path.join(root, "src", name)
            os.makedirs(os.path.dirname(full), exist_ok=True)
            with open(full, "wb") as fh:
                fh.write(text if binary else text.encode("ascii"))
            return full
        if run_audit(root)[0] != 2:
            failures.append("an audit of a tree with no src/ did not exit 2")
        os.makedirs(os.path.join(root, "src"))
        if run_audit(root)[0] != 2:
            failures.append("an audit that found no filters file did not exit 2")
        put("a/a.vcxproj.filters", doc(("main.cpp", None), ("x.cpp", "engine")))
        put("a/a.vcxproj", '<Project><ItemGroup><ClCompile Include="main.cpp" /><ClCompile Include="x.cpp" />'
            '</ItemGroup></Project>')
        code, out = run_audit(root)
        if code != 0 or "0 violation(s), 0 error(s)" not in out:
            failures.append("a clean audit did not exit 0: %d %r" % (code, out[-80:]))
        put("a/a.vcxproj", '<Project><ItemGroup><ClCompile Include="x.cpp" /><ClCompile Include="y.cpp" />'
            '</ItemGroup></Project>')
        code, out = run_audit(root)
        if code != 1 or "y.cpp is in the project and not in the filters file" not in out:
            failures.append("an item missing from the filters file did not exit 1: %d %r" % (code, out[-120:]))
        put("b/b.vcxproj.filters", doc(*WORLD))
        code, out = run_audit(root)
        if code != 1 or "F1p src/b/b.vcxproj.filters" not in out:
            failures.append("a flat family did not exit 1 with its line: %d %r" % (code, out[-120:]))
        put("c/c.vcxproj.filters", b"x" * (FILE_MAX_BYTES + 100), binary=True)
        code, out = run_audit(root)
        if code != 2 or "F1-error src/c/c.vcxproj.filters" not in out:
            failures.append("an over-2-MB filters file was a silent pass: %d %r" % (code, out[-120:]))
        os.remove(os.path.join(root, "src", "c", "c.vcxproj.filters"))
        put("c/c.vcxproj.filters", b"x" * (TEXT_MAX_CHARS + 10), binary=True)
        code, out = run_audit(root)
        if code != 2 or "over %d characters" % TEXT_MAX_CHARS not in out:
            failures.append("a filters file over the character cap was a silent pass: %d %r" % (code, out[-120:]))
        os.remove(os.path.join(root, "src", "c", "c.vcxproj.filters"))
        put("c/c.vcxproj.filters", doc(("x.cpp", "engine")))
        put("c/c.vcxproj", b"y" * (FILE_MAX_BYTES + 100), binary=True)
        code, out = run_audit(root)
        if code != 2 or "the project file is unreadable" not in out:
            failures.append("an unreadable project file was a silent pass: %d %r" % (code, out[-120:]))
        put("\u00e9/d.vcxproj.filters", doc(*WORLD))
        code, out = run_audit(root)
        try:
            out.encode("ascii")
        except UnicodeEncodeError:
            failures.append("audit output is not ASCII for a non-ASCII path")
        if ascii_line("a\u00e9") != "a\\xe9":
            failures.append("ascii_line did not escape a non-ASCII character")
    # the log line and the deny path: a log-only id never denies, an ENFORCE id would
    count += 6
    hits = evaluate_tool(as_write(FIXTURE_PATH, doc(*WORLD)), offline=True)
    rows = log_rows({"tool_name": "Write"}, hits, [], 1)
    if not rows or rows[0]["rule"] != "F1p" or rows[0]["mode"] != MODE or not rows[0]["sample"] or rows[0]["n"] != 4:
        failures.append("log_rows did not record a log-only F1p row")
    else:
        try:
            json.dumps(rows, ensure_ascii=True).encode("ascii")
        except UnicodeEncodeError:
            failures.append("log row is not ASCII")
    shell_rows = log_rows({"tool_name": "Bash"}, [], [("F1p", "x sits flat")], 1)
    if not shell_rows or shell_rows[0]["file"] is not None or shell_rows[0]["sample"] != ["x sits flat"]:
        failures.append("log_rows did not record a shell F1p row")
    if decide({"tool_name": "Write"}, hits, []) is not None or decide({"tool_name": "Bash"}, [], [("F1p", "x")]) is not None:
        failures.append("a log-only F1 denied")
    if ENFORCE & set(MSG):
        failures.append("F1f/F1p/F1s are in the real ENFORCE set")
    verdict = decide({"tool_name": "Write"}, hits, [], enforce=frozenset({"F1p"}))
    reason = ((verdict or {}).get("hookSpecificOutput") or {}).get("permissionDecisionReason", "")
    if "F1p" not in reason:
        failures.append("an enforced F1p did not deny")
    # hostile: a huge project, unclosed tags and comments, an over-cap file and an over-cap command all stay fast
    count += 6
    many = doc(*[("f%d_x.cpp" % i, "engine") for i in range(PERF_ITEMS)])
    began = time.perf_counter()
    judge(many, None)
    took = time.perf_counter() - began
    if took > PERF_SECONDS:
        failures.append("%d items took %.2f s (budget %.1f s)" % (PERF_ITEMS, took, PERF_SECONDS))
    began = time.perf_counter()
    judge('<ClCompile Include="' * 50_000, None)
    judge("<!-- " * 50_000, None)
    judge('<ClCompile Include="a">' * 40_000, None)
    if time.perf_counter() - began > PERF_SECONDS:
        failures.append("unclosed tags and comments took over %.1f s" % PERF_SECONDS)
    if judge(many + "x" * TEXT_MAX_CHARS, None):
        failures.append("an over-cap file was judged")
    long_cmd = "x " + FILTERS_SUFFIX + " <Filter>" + HEREDOC * 600
    began = time.perf_counter()
    evaluate_shell(shell_event(long_cmd[:SHELL_MAX_CHARS], None))
    evaluate_shell(shell_event('<ClCompile Include="' * 4000 + FILTERS_SUFFIX + "<Filter>", None))
    if time.perf_counter() - began > PERF_SECONDS:
        failures.append("a long command took over %.1f s" % PERF_SECONDS)
    if evaluate_shell(shell_event(HEREDOC + "x" * SHELL_MAX_CHARS, None)):
        failures.append("an over-cap command was judged")
    if evaluate_shell({"tool_name": "Bash", "tool_input": {"command": None}}) or evaluate_shell({"tool_name": "Read"}):
        failures.append("evaluate_shell judged a malformed event")
    return count, failures
