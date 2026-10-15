"""WK1e, WK1l, WK1c - every database magic value goes to the wiki (user rule 2026-10-06, RULES.md sect. 33, CLAUDE.md
"Every database magic value goes to the wiki").

The rule is a duty to SEND a meaning to the hb-wiki-documentation session; a hook cannot see a message sent to another
session, so this is a trigger only: it fires when a write introduces or changes a coded value, and the message is the
reminder. Never a deny.

WK1e: a changed enumerator WITH an explicit value (`name = 3,`) in a `.h` under src/shared/game/. Every coded enum there
  carries explicit values; the three that do not (direction, creature_action, entity_action) are runtime-only.
WK1l: a changed line of a numbered migration (stage/server/db/{world,player,gamedata}/NNNN_*.sql) whose SQL comment
  documents a code: `0 = traveler`, `kind 6 = apply_status`.
WK1c: a changed line of such a migration that declares an INTEGER column with a code-shaped name (faction, *_type,
  *_kind, *_policy, ...), in a CREATE TABLE or an ALTER TABLE ... ADD COLUMN.

A rule reports only the lines the write changes, like the C++ rules. Waiver: a real `// wiki-ok: <why>` comment (C++,
hooklib/waiver.py) or `-- wiki-ok: <why>` (SQL) on the line or in the unbroken run of up to WAIVER_COMMENT_LINES comment
lines above it, for an enum or column that is not a stored value (wire-only, runtime-only).
Log-only: never in ENFORCE."""
import re
import time

from hooklib.cpp_source import apply_edits, build_source, changed_lines, edits_of, read_file
from hooklib.output import SAMPLE_MAX, excerpt
from hooklib.policy import ENFORCE, MODE
from hooklib import waiver

WIKI_TAIL = ("Every database magic value goes to the wiki (user rule 2026-10-06, CLAUDE.md 'Every database magic value "
             "goes to the wiki'): the PM sends its meaning (table and column, value -> meaning, defining file) to the "
             "hb-wiki-documentation session in the same wave, and an agent reports the new value to the PM with its "
             "changelog bullets. ")
MSG = {
    "WK1e": "An enumerator with an explicit value was added or changed in a shared game enum. " + WIKI_TAIL +
            "An enum that is not a stored or wire code takes a `// wiki-ok: <why>` comment on or just above the line.",
    "WK1l": "A migration comment documents a coded value (N = meaning). " + WIKI_TAIL +
            "A legend that is not a stored value takes a `-- wiki-ok: <why>` comment on or just above the line.",
    "WK1c": "A migration declares an integer column with a code-shaped name (a type, kind, faction, flag, policy). " +
            WIKI_TAIL + "A column that is not a coded value takes a `-- wiki-ok: <why>` comment on or just above the line.",
}

GAME_PREFIX = "src/shared/game/"
WAIVER = "wiki-ok"
TEXT_MAX_CHARS = 1_000_000  # a text past this is skipped, so a hostile file cannot outrun the hook timeout

ENUM_HEAD = re.compile(r"\benum\s+(?:class|struct)\s+\w+")
NOT_STORED = re.compile(r"never (?:stored|persisted|in a file)|runtime[- ]only", re.I)  # the headers' own convention
HEAD_COMMENT_LINES = 8  # the unbroken run of `//` lines above an enum head that may say it is never stored
ENUMERATOR = re.compile(r"^\s*[A-Za-z_]\w*\s*=\s*[^,;{}]+,?\s*$")  # `name = 3,` : the explicit value is the point
MIGRATION_PATH = re.compile(r"(?:^|/)stage/server/db/(?:world|player|gamedata)/\d{4}_[^/]*\.sql$")
SQL_COMMENT = re.compile(r"--(?P<text>.*)$")
LEGEND = re.compile(r"(?<![\w.<>!=])-?\d+\s*=\s*(?:[A-Za-z]|\()")  # `0 = traveler`, not `>= 3` or `2.0 = double`
COLUMN = re.compile(r"^\s*(?:ALTER\s+TABLE\s+\w+\s+ADD\s+COLUMN\s+)?(?P<name>[a-z_]\w*)\s+INTEGER\b", re.I)
CODED_NAME = re.compile(
    r"^(?:faction|engagement|kind|category|behaviour|target|element|action|sex|pool|location|status|state|mode|type|"
    r"class|flags?|trigger|policy|shape|reason|result)$"
    r"|_(?:type|kind|category|behaviour|policy|shape|state|mode|flags?|class|element|position|location|status|target|"
    r"stat|pool|trigger|reason|result|code)$")


def sql_comment_text(line):
    """The text of a `--` comment on the line that sits outside a string literal, or None."""
    m = SQL_COMMENT.search(line)
    while m is not None:
        if line[:m.start()].count("'") % 2 == 0:
            return m.group("text")
        m = SQL_COMMENT.search(line, m.start() + 1)
    return None


def sql_code_text(line):
    """The line without its `--` comment."""
    text = sql_comment_text(line)
    return line if text is None else line[:len(line) - len(text) - 2]


def sql_waived(lines, i, name=WAIVER):
    """A `-- <name>: <why>` comment (wiki-ok by default; PT1 passes its own) on line i, or in the unbroken run of
    comment-only lines directly above it."""
    marker = re.compile(r"(?:^|--)\s*%s:\s*\S" % re.escape(name))
    for j in range(i, max(i - waiver.WAIVER_COMMENT_LINES, 0) - 1, -1):  # down to line 0, never lines[-1]
        text = sql_comment_text(lines[j])
        if j < i and (text is None or sql_code_text(lines[j]).strip()):
            return False
        if text is not None and marker.search(text):
            return True
    return False


def head_says_not_stored(raw, head):
    """Whether the `//` comment run directly above an enum head (or the head's own line) says it is never stored."""
    if NOT_STORED.search(raw[head]):
        return True
    j = head - 1
    while j >= 0 and head - j <= HEAD_COMMENT_LINES and raw[j].lstrip().startswith("//"):
        if NOT_STORED.search(raw[j]):
            return True
        j -= 1
    return False


def enum_lines(src):
    """[(line index, excerpt), ...] for WK1e: the changed enumerators with an explicit value."""
    out = []
    seen = set()
    in_enum = False
    pending = False
    exempt = False  # the enum being read says it is never stored
    for i, c in enumerate(src.code):
        found = False
        if not in_enum:
            if ENUM_HEAD.search(c):
                pending = True
                exempt = head_says_not_stored(src.raw, i)
            if pending and "{" in c:
                pending = False
                if "}" in c:
                    found = re.search(r"\w+\s*=\s*\S", c.split("{", 1)[1]) is not None
                else:
                    in_enum = True
            elif pending and ";" in c:
                pending = False
        elif "}" in c:
            in_enum = False
        elif ENUMERATOR.match(c):
            found = True
        # a snippet (offline Edit) shows no enum head: any changed line shaped like an enumerator counts
        if not found and not src.whole and not src.pre[i] and ENUMERATOR.match(c):
            found = True
        if found and (exempt or NOT_STORED.search(src.raw[i])):
            found = False
        if found and i not in seen and src.is_changed(i) and not waiver.for_source(src, WAIVER).covers(i):
            seen.add(i)
            out.append((i, excerpt(src.raw[i])))
    return out


def migration_lines(text, changed):
    """([(line index, excerpt), ...] for WK1l, the same for WK1c) over the changed lines of one migration."""
    legend = []
    column = []
    lines = text.replace("\r\n", "\n").split("\n")
    for i, line in enumerate(lines):
        if changed is not None and i not in changed:
            continue
        comment = sql_comment_text(line)
        is_legend = comment is not None and LEGEND.search(comment) is not None
        m = COLUMN.match(sql_code_text(line))
        is_column = m is not None and CODED_NAME.search(m.group("name").lower()) is not None
        if (is_legend or is_column) and sql_waived(lines, i):
            continue
        if is_legend:
            legend.append((i, excerpt(line)))
        if is_column:
            column.append((i, excerpt(line)))
    return legend, column


def migration_source(tool, ti, offline):
    """(text after the write, changed line indexes or None for all) of a migration write, or None."""
    path = ti.get("file_path") or ""
    disk = None if offline else read_file(path)
    if tool == "Write":
        text = ti.get("content") or ""
        return text, (changed_lines(disk, text) if disk is not None else None)
    edits = edits_of(tool, ti)
    if not edits:
        return None
    if disk is not None:
        after = apply_edits(disk, edits)
        if after is not None:
            return after, changed_lines(disk, after)
    olds = "\n".join(e[0] for e in edits)
    news = "\n".join(e[1] for e in edits)
    return news, changed_lines(olds, news)


def evaluate_tool(event, offline=False):
    """[(rel, rule id, [(line index, excerpt), ...], whole), ...] for a Write/Edit/MultiEdit of a shared game header
    or a numbered migration."""
    tool = event.get("tool_name") or ""
    ti = event.get("tool_input")
    if tool not in ("Write", "Edit", "MultiEdit") or not isinstance(ti, dict):
        return []
    path = ti.get("file_path")
    if not isinstance(path, str):
        return []
    norm = path.replace("\\", "/")
    low = norm.lower()
    hits = []
    if low.endswith(".sql"):
        if not MIGRATION_PATH.search(low):
            return []
        got = migration_source(tool, ti, offline)
        if got is None or len(got[0]) > TEXT_MAX_CHARS:
            return []
        text, changed = got
        rel = norm[low.rfind("stage/server/db/"):]
        legend, column = migration_lines(text, changed)
        if legend:
            hits.append((rel, "WK1l", legend, tool == "Write"))
        if column:
            hits.append((rel, "WK1c", column, tool == "Write"))
        return hits
    if not low.endswith(".h") or ("/" + GAME_PREFIX) not in "/" + low:
        return []
    src = build_source(tool, ti, offline)
    if src is None or not src.rel.lower().startswith(GAME_PREFIX) or len(src.text) > TEXT_MAX_CHARS:
        return []
    found = enum_lines(src)
    if found:
        hits.append((src.rel, "WK1e", found, src.whole))
    return hits


def log_rows(event, tool_hits, shell_hits, ms):
    ts = time.strftime("%Y-%m-%dT%H:%M:%S%z")
    return [{
        "ts": ts, "mode": "enforce" if rid in ENFORCE else MODE, "rule": rid,
        "tool": event.get("tool_name"), "file": rel, "whole": whole, "n": len(found),
        "lines": [ln + 1 for ln, _ in found[:SAMPLE_MAX]], "sample": [t for _, t in found[:SAMPLE_MAX]],
        "session": event.get("session_id"), "agent": event.get("agent_id"),
        "ms": ms, "msg": MSG.get(rid, ""),
    } for rel, rid, found, whole in tool_hits]


def decide(event, tool_hits, shell_hits, enforce=None):
    """The PreToolUse deny for the hits whose id is enforced, or None. Never in the real ENFORCE."""
    enforce = ENFORCE if enforce is None else enforce
    reasons = ["%s: %s:%d `%s` - %s" % (rid, rel, found[0][0] + 1, found[0][1], MSG.get(rid, ""))
               for rel, rid, found, _whole in tool_hits if rid in enforce]
    if not reasons:
        return None
    return {"hookSpecificOutput": {"hookEventName": "PreToolUse", "permissionDecision": "deny",
                                   "permissionDecisionReason": " | ".join(reasons)}}


# ---- self-test -------------------------------------------------------------------------------------
ENUM = "src/shared/game/item.h"
MIG = "stage/server/db/world/0200_x.sql"
ENUM_BODY = "namespace hb::shared::game\n{\n\tenum class item_type : std::uint8_t\n\t{\n%s\t};\n}\n"
SCALE_REPEAT = 20000  # lines of the hostile file
SCALE_SECONDS = 2.0  # what it may take; the hook timeout is 10 s


def enum_text(*entries):
    return ENUM_BODY % "".join("\t\t%s\n" % e for e in entries)


GAME_H = "src/shared/game/x.h"


def decl(comment, *entries, head_tail=""):
    """An enum declaration with `comment` above its head and one enumerator per entry."""
    head = "enum class a : std::uint8_t" + head_tail + "\n{\n"
    return (comment + "\n" if comment else "") + head + "".join("\t%s\n" % e for e in entries) + "};\n"


# (rule id, path, text, must fire?) - each judged as a whole-file Write
CASES = [
    # WK1e: an explicit-valued enumerator
    ("WK1e", ENUM, enum_text("none = 0,", "weapon = 1,"), True),
    ("WK1e", ENUM, enum_text("none = 0, // the default"), True),
    ("WK1e", ENUM, enum_text("bow = 10"), True),
    ("WK1e", ENUM, enum_text("mask = 1 << 3,"), True),
    ("WK1e", "src/shared/game/x.h", "enum class a : std::uint8_t { x = 0, y = 1 };\n", True),
    ("WK1e", "src/shared/game/x.h", "enum struct a : std::uint8_t\n{\n\tx = 0,\n};\n", True),
    ("WK1e", "src/shared/game/x.h", "enum class a : std::uint8_t\n{\n\tx = 0,\n};\n// wiki-ok:\n", True),
    ("WK1e", "C:/r/Helbreath/src/shared/game/x.h", enum_text("a = 1,"), True),
    # implicit values (runtime-only enums), non-enum code, other files
    ("WK1e", ENUM, enum_text("north,", "east,"), False),
    ("WK1e", ENUM, "struct a\n{\n\tint x = 0;\n\tint y = 1,\n};\n", False),
    ("WK1e", ENUM, "namespace n\n{\n\tinline constexpr int a = 3;\n}\n", False),
    ("WK1e", ENUM, "enum class a : std::uint8_t;\nint b = 1;\n", False),
    ("WK1e", ENUM, "enum class a : std::uint8_t\n{\n};\nint x = 5,\n", False),
    ("WK1e", ENUM, enum_text("// none = 0,"), False),
    ("WK1e", "src/shared/util/x.h", enum_text("a = 1,"), False),
    ("WK1e", "src/client/x.h", enum_text("a = 1,"), False),
    ("WK1e", "src/shared/game/x.cpp", enum_text("a = 1,"), False),
    ("WK1e", "src/server/x.h", enum_text("a = 1,"), False),
    # the headers' own convention: an enum or enumerator the comments call never stored
    ("WK1e", GAME_H, decl("// The RUNTIME relationship, never stored.", "x = 0,"), False),
    ("WK1e", GAME_H, decl("// Never stored, recomputed.\n// A second line.", "x = 0,"), False),
    ("WK1e", GAME_H, decl("", "x = 0,", head_tail=" // runtime-only"), False),
    ("WK1e", GAME_H, decl("", "x = 0, // RUNTIME ONLY, never in a file", "y = 1,"), True),
    ("WK1e", GAME_H, decl("// stored in the database", "x = 0,"), True),
    ("WK1e", GAME_H, decl("// never stored\nint gap = 0;", "x = 0,"), True),
    ("WK1e", GAME_H, decl("// never stored", "x = 0,") + decl("", "y = 0,"), True),
    # the waiver
    ("WK1e", ENUM, enum_text("none = 0, // wiki-ok: runtime only"), False),
    ("WK1e", ENUM, enum_text("// wiki-ok: wire only, never stored", "none = 0,"), False),
    ("WK1e", ENUM, enum_text("// wiki-ok:", "none = 0,"), True),
    ("WK1e", ENUM, enum_text("// not wiki-ok: why", "none = 0,"), True),
    ("WK1e", ENUM, enum_text("// wiki-ok: why", "other = 1,", "none = 0,"), True),
    # WK1l: a code legend in a migration comment
    ("WK1l", MIG, "-- faction is the team (0 = traveler/unaffiliated; 3 = Aresden)\nSELECT 1;\n", True),
    ("WK1l", MIG, "CREATE TABLE t (\n\tx INTEGER NOT NULL, -- 1 = enemy creature\n);\n", True),
    ("WK1l", MIG, "-- kind 6 = apply_status, target 0 = caster\n", True),
    ("WK1l", MIG, "-- a value of -1 = not buyable\n", True),
    ("WK1l", MIG, "-- sell_price 0 = not sellable\n", True),
    ("WK1l", "C:\\r\\Helbreath\\stage\\server\\db\\player\\0099_x.sql", "-- 0 = civilian\n", True),
    ("WK1l", "stage/server/db/gamedata/0099_x.sql", "-- 0 = civilian\n", True),
    ("WK1l", MIG, "-- crit damage a multiplier (2.0 = double)\n", False),
    ("WK1l", MIG, "-- the range must be >= 3 tiles\n", False),
    ("WK1l", MIG, "-- 60000 ms is 1999's 60 s\n", False),
    ("WK1l", MIG, "-- rolled per ATTACK, with 0 .. 1 as a probability\n", False),
    ("WK1l", MIG, "INSERT INTO t VALUES ('0 = a', 1);\n", False),
    ("WK1l", MIG, "INSERT INTO t VALUES ('a--b', '0 = c');\n", False),
    ("WK1l", MIG, "UPDATE t SET x = 3 WHERE id = 1;\n", False),
    ("WK1l", "stage/server/db/dev/0099_x.sql", "-- 0 = civilian\n", False),
    ("WK1l", "stage/server/db/world/data/x.sql", "-- 0 = civilian\n", False),
    ("WK1l", "stage/server/db/world/x.sql", "-- 0 = civilian\n", False),
    ("WK1l", MIG, "-- 0 = civilian -- wiki-ok: a sentinel, not a stored code\n", False),
    ("WK1l", MIG, "-- wiki-ok: documented in 0005\n-- 0 = civilian\n", False),
    ("WK1l", MIG, "-- wiki-ok:\n-- 0 = civilian\n", True),
    ("WK1l", MIG, "-- wiki-ok: why\n\n-- 0 = civilian\n", True),
    # review fix 1: a waiver on the LAST line never waives a hit in the first lines (the scan once read lines[-1])
    ("WK1l", MIG, "-- 0 = civilian\n-- wiki-ok: why", True),
    ("WK1l", MIG, "-- 0 = civilian\nSELECT 1;\n-- wiki-ok: why", True),
    ("WK1c", MIG, "\tfaction INTEGER NOT NULL,\n-- wiki-ok: why", True),
    ("WK1c", MIG, "\tfaction INTEGER NOT NULL,\nSELECT 1;\nSELECT 2;\n-- wiki-ok: why", True),
    ("WK1c", MIG, "-- wiki-ok: why\n\tfaction INTEGER NOT NULL,\n", False),
    ("WK1l", MIG, "-- wiki-ok: why\nSELECT 1;\n-- 0 = civilian\n", True),
    # WK1c: an integer column with a code-shaped name
    ("WK1c", MIG, "CREATE TABLE t (\n\tfaction INTEGER NOT NULL DEFAULT 0,\n);\n", True),
    ("WK1c", MIG, "CREATE TABLE t (\n\titem_type INTEGER NOT NULL,\n);\n", True),
    ("WK1c", MIG, "ALTER TABLE items ADD COLUMN ammo_type INTEGER NOT NULL DEFAULT 0;\n", True),
    ("WK1c", MIG, "ALTER TABLE spells ADD COLUMN reapply_policy INTEGER NOT NULL DEFAULT 1;\n", True),
    ("WK1c", MIG, "\ttarget_kind INTEGER NOT NULL,\n", True),
    ("WK1c", MIG, "\tflags INTEGER NOT NULL DEFAULT 0,\n", True),
    ("WK1c", MIG, "\tstatus INTEGER NOT NULL DEFAULT 0, -- see the enum\n", True),
    ("WK1c", MIG, "ALTER TABLE a ADD COLUMN damage_type integer NOT NULL DEFAULT 0;\n", True),
    ("WK1c", MIG, "ALTER TABLE a ADD COLUMN hp_max INTEGER NOT NULL DEFAULT 0;\n", False),
    ("WK1c", MIG, "ALTER TABLE a ADD COLUMN display_id INTEGER NOT NULL DEFAULT 0;\n", False),
    ("WK1c", MIG, "ALTER TABLE a ADD COLUMN type_name TEXT NOT NULL DEFAULT '';\n", False),
    ("WK1c", MIG, "ALTER TABLE a ADD COLUMN item_type TEXT NOT NULL DEFAULT '';\n", False),
    ("WK1c", MIG, "-- item_type INTEGER NOT NULL,\n", False),
    ("WK1c", MIG, "\tid INTEGER PRIMARY KEY,\n", False),
    ("WK1c", MIG, "UPDATE items SET item_type = 3 WHERE id = 1;\n", False),
    ("WK1c", MIG, "CREATE INDEX i ON t (item_type);\n", False),
    ("WK1c", MIG, "ALTER TABLE a ADD COLUMN reason_text INTEGER NOT NULL DEFAULT 0;\n", False),
    ("WK1c", "stage/server/db/dev/0099_x.sql", "\titem_type INTEGER NOT NULL,\n", False),
    ("WK1c", "src/shared/game/x.sql", "\titem_type INTEGER NOT NULL,\n", False),
    ("WK1c", MIG, "-- wiki-ok: a free-form tag\n\titem_type INTEGER NOT NULL,\n", False),
    ("WK1c", MIG, "\titem_type INTEGER NOT NULL, -- wiki-ok: a free-form tag\n", False),
    ("WK1c", MIG, "-- wiki-ok:\n\titem_type INTEGER NOT NULL,\n", True),
]


def as_event(path, text, tool="Write"):
    return {"tool_name": tool, "tool_input": {"file_path": path, "content": text}}


def judge(path, text):
    """The rule ids a whole-file Write of `text` hits."""
    return {rid for _rel, rid, _f, _w in evaluate_tool(as_event(path, text), offline=True)}


def run_self_test():
    """(case count, [failure, ...]): the table, the on-disk path (an Edit adds one enumerator, an edit that touches
    none stays quiet, a migration edit), the log line, the deny path, hostile input."""
    import json
    import os
    import tempfile
    failures = []
    count = len(CASES)
    for rid in MSG:
        if not any(c[0] == rid and c[3] for c in CASES) or not any(c[0] == rid and not c[3] for c in CASES):
            failures.append("%s lacks a must-fire or must-not-fire case" % rid)
    for rid, path, text, want in CASES:
        got = rid in judge(path, text)
        if got != want:
            failures.append("%s must %s: %s %r" % (rid, "fire" if want else "not fire", path, text[:80]))
    # the real entry: a Windows path, a Read, an Edit snippet (offline), a MultiEdit
    count += 5
    if not any(r == "WK1e" for _rel, r, _f, _w in evaluate_tool(
            as_event("C:\\r\\Helbreath\\src\\shared\\game\\item.h", enum_text("a = 1,")), offline=True)):
        failures.append("WK1e must fire through evaluate_tool on a Windows path")
    if evaluate_tool({"tool_name": "Read", "tool_input": {"file_path": "src/shared/game/item.h"}}):
        failures.append("evaluate_tool judged a Read")
    snippet = {"tool_name": "Edit", "tool_input": {"file_path": "src/shared/game/item.h", "old_string": "sword = 12,",
                                                    "new_string": "sword = 12,\n\t\taxe = 13,"}}
    got = evaluate_tool(snippet, offline=True)
    if not got or [ln for ln, _ in got[0][2]] != [1]:
        failures.append("an Edit snippet must report only the added enumerator: %r" % (got,))
    multi = {"tool_name": "MultiEdit", "tool_input": {"file_path": "stage/server/db/world/0200_x.sql", "edits": [
        {"old_string": "a", "new_string": "-- 0 = civilian"}]}}
    if not any(r == "WK1l" for _rel, r, _f, _w in evaluate_tool(multi, offline=True)):
        failures.append("a MultiEdit of a migration did not fire WK1l")
    if evaluate_tool({"tool_name": "Write", "tool_input": {"file_path": None, "content": "x"}}):
        failures.append("a Write with no path was judged")
    # on disk: the old file steers which lines are changed
    count += 7
    with tempfile.TemporaryDirectory(prefix="wk1_selftest_") as tmp:
        game = os.path.join(tmp, "src", "shared", "game")
        db = os.path.join(tmp, "stage", "server", "db", "world")
        os.makedirs(game)
        os.makedirs(db)
        h_path = os.path.join(game, "item.h")
        sql_path = os.path.join(db, "0200_x.sql")
        old_h = enum_text("none = 0,", "weapon = 1,")
        old_sql = "-- 0 = civilian\nCREATE TABLE t (\n\tfaction INTEGER NOT NULL,\n\thp INTEGER NOT NULL\n);\n"
        with open(h_path, "w", encoding="ascii", newline="") as fh:
            fh.write(old_h)
        with open(sql_path, "w", encoding="ascii", newline="") as fh:
            fh.write(old_sql)
        add = {"tool_name": "Edit", "tool_input": {"file_path": h_path, "old_string": "weapon = 1,",
                                                    "new_string": "weapon = 1,\n\t\tarmor = 2,"}}
        got = evaluate_tool(add)
        if not got or [ln for ln, _ in got[0][2]] != [6]:
            failures.append("an Edit adding one enumerator must report only that line: %r" % (got,))
        other = {"tool_name": "Edit", "tool_input": {"file_path": h_path, "old_string": "namespace hb", "new_string": "namespace hx"}}
        if evaluate_tool(other):
            failures.append("WK1e fired on an edit that touched no enumerator")
        rewrite = as_event(h_path, old_h.replace("weapon", "blade"))
        got = evaluate_tool(rewrite)
        if not got or [ln for ln, _ in got[0][2]] != [5]:
            failures.append("a Write that renames one enumerator must report only that line: %r" % (got,))
        if evaluate_tool(as_event(h_path, old_h)):
            failures.append("a Write that changes nothing fired")
        sql_edit = {"tool_name": "Edit", "tool_input": {"file_path": sql_path, "old_string": "hp INTEGER",
                                                        "new_string": "hp INTEGER, -- 5 = x\n\tkind INTEGER"}}
        got = {r for _rel, r, _f, _w in evaluate_tool(sql_edit)}
        if got != {"WK1l", "WK1c"}:
            failures.append("a migration Edit adding a legend and a coded column must hit both: %r" % (got,))
        sql_quiet = {"tool_name": "Edit", "tool_input": {"file_path": sql_path, "old_string": "hp INTEGER", "new_string": "hp_max INTEGER"}}
        if evaluate_tool(sql_quiet):
            failures.append("a migration edit touching no coded line fired")
        os.remove(h_path)
        if not any(r == "WK1e" for _rel, r, _f, _w in evaluate_tool(as_event(h_path, old_h))):
            failures.append("a Write creating a new header must fire (every line is new)")
    # the log line and the deny path: log-only ids never deny, an ENFORCE id would
    count += 5
    hits = evaluate_tool(as_event(ENUM, enum_text("a = 1,")), offline=True)
    rows = log_rows({"tool_name": "Write"}, hits, [], 1)
    if not rows or rows[0]["rule"] != "WK1e" or rows[0]["mode"] != MODE or not rows[0]["sample"]:
        failures.append("log_rows did not record a log-only WK1e row")
    else:
        try:
            json.dumps(rows, ensure_ascii=True).encode("ascii")
        except UnicodeEncodeError:
            failures.append("log row is not ASCII")
    if decide({"tool_name": "Write"}, hits, []) is not None:
        failures.append("a log-only WK1e denied")
    if ENFORCE & set(MSG):
        failures.append("a WK1 id is in the real ENFORCE set")
    verdict = decide({"tool_name": "Write"}, hits, [], enforce=frozenset({"WK1e"}))
    reason = ((verdict or {}).get("hookSpecificOutput") or {}).get("permissionDecisionReason", "")
    if "WK1e" not in reason:
        failures.append("an enforced WK1e did not deny")
    # hostile: a very long file of plain lines is judged fast, a huge file is skipped
    count += 3
    began = time.perf_counter()
    judge(ENUM, "int a = 0;\n" * SCALE_REPEAT)
    judge(MIG, "SELECT 1; -- plain\n" * SCALE_REPEAT)
    judge(MIG, "-- x '\n" * SCALE_REPEAT)
    if time.perf_counter() - began > SCALE_SECONDS:
        failures.append("a %d-line file took over %.1f s" % (SCALE_REPEAT, SCALE_SECONDS))
    if evaluate_tool(as_event(MIG, "-- 0 = a\n" + "-- " + "x" * (TEXT_MAX_CHARS + 1) + "\n"), offline=True):
        failures.append("an over-cap migration was judged")
    many = enum_text(*["a%d = %d," % (n, n) for n in range(SCALE_REPEAT)])
    began = time.perf_counter()
    got = judge(ENUM, many)
    if "WK1e" not in got or time.perf_counter() - began > SCALE_SECONDS:
        failures.append("a %d-enumerator enum was missed or took over %.1f s" % (SCALE_REPEAT, SCALE_SECONDS))
    return count, failures
