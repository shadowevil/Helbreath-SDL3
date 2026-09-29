"""S1q, S1n - lean on Schemata, never fill a gap ourselves (RULES.md sect. 27). Log-only permanently
(user, 2026-09-29): never in ENFORCE; the PM reads the hits in build/hooks/hits.jsonl for Schemata reports.

A write to the database layer (C++ under src/shared/db, src/schema, src/server, src/loginserver)
whose CHANGED lines add either
  S1q  a NEW SQL string literal (a statement, or a fragment of one), or
  S1n  a native database-client call (the `mysql_*` C API, `MYSQL*` types, `sqlite3_*`, or an include
       of the client library) - the layer under Schemata.
Either is what filling a Schemata gap looks like. The fix is never in the code: raise the gap with the
PM as a requirement (sql.md, server.md).

    evaluate_tool(event, offline=False)  Write/Edit/MultiEdit -> [(rel, rule id, [(line index,
                                         excerpt), ...], whole), ...]

A literal counts only when it is NEW: its normalized text occurs more often after the write than in
the text the write replaces (the file on disk, or an Edit's old_string offline). Moving, re-wrapping
or re-indenting existing SQL therefore never fires. Adjacent literals (`"a " "b"`) are one literal
when only whitespace, comments, a backslash-newline splice or one string prefix (u8 u U L) sit between
them; inside a literal a backslash-newline is removed and \\n \\t \\r read as spaces. Comments are never
scanned. A text over TEXT_MAX_CHARS is skipped."""
import re
import time
from bisect import bisect_right
from collections import Counter

from hooklib.cpp_source import (HEADER_EXT, SKIP_SEGMENTS, SOURCE_EXT, TOKEN, apply_edits, changed_lines, edits_of,
                                read_file, strip_code)
from hooklib.output import SAMPLE_MAX, excerpt
from hooklib.policy import ENFORCE, MODE

MSG = {
    "S1q": "SQL text in a string literal in the database layer. This looks like filling a Schemata gap - "
           "do not build it here. Raise it with the PM as a requirement for Schemata instead (user rule "
           "2026-09-29, sql.md \"Lean on Schemata to fill every gap\"; server.md \"Never write raw SQL\"): "
           "call sites use database field maps, and a missing query shape extends Schemata.",
    "S1n": "Native database-client call in the database layer. This looks like reaching under Schemata - "
           "do not build it here. Raise the gap with the PM as a requirement for Schemata instead (user "
           "rule 2026-09-29, sql.md \"Lean on Schemata to fill every gap\"): the layer composes what "
           "Schemata ships.",
}

COMMENT = re.compile(r"//[^\n]*|/\*.*?\*/", re.S)
ESCAPE_SPACE = re.compile(r"\\[ntr]")
DB_LAYER = re.compile(r"(?:^|/)(src/(?:shared/db|schema|server|loginserver)/.+)$")

# A name or a "{}" hole, as a statement fragment carries one.
NAME = r"(?:\{[^}]*\}|[\w`.]+)"

# Statement shapes, in upper case as SQL is written, found anywhere in a literal. Each is a short,
# local match; the one long-range shape, SELECT ... FROM, is checked in is_sql() in a single pass, so
# the shapes do not go quadratic on a long literal (the HOSTILE cases time it).
SQL_SHAPES = re.compile(
    r"\bINSERT\s+(?:IGNORE\s+)?INTO\b|\bREPLACE\s+INTO\b|\bUPDATE\s+\S+\s+SET\b|\bDELETE\s+FROM\b"
    r"|\bSELECT\s+(?:\*|COUNT|MAX|MIN|SUM|AVG|DISTINCT|LAST_INSERT_ID|\{)"
    r"|\bON\s+DUPLICATE\s+KEY\b"
    r"|\b(?:CREATE|ALTER|DROP)\s+(?:(?:UNIQUE|FULLTEXT|TEMPORARY)\s+)*"
    r"(?:TABLE|INDEX|DATABASE|SCHEMA|VIEW|TRIGGER|PROCEDURE|FUNCTION|EVENT)\b"
    r"|\bTRUNCATE\s+(?:TABLE\s+)?[\w`{]|\bRENAME\s+TABLE\b|\b(?:ANALYZE|OPTIMIZE|REPAIR|CHECK)\s+TABLE\b"
    r"|\b(?:LOCK|UNLOCK)\s+TABLES?\b|\bVALUES\s*\("
    r"|\bWHERE\s+(?:\{|\w+\s*(?:=|<|>|IN\b|LIKE\b|IS\b))"
    r"|\b(?:INNER|LEFT|RIGHT|CROSS)\s+JOIN\b|\bPREPARE\s+\w+\s+FROM\b|\bSET\s+(?:SESSION|GLOBAL|NAMES|@)"
    r"|\bPRAGMA\s+\w+"
    r"|\b(?:WHERE|AND|OR|SET|ON|HAVING)\s+[\w`.{}]+\s*(?:=|<>|!=|<=|>=|<|>)\s*\?"
    r"|(?i:\binformation_schema\b|\bperformance_schema\b)")

# Shapes that are SQL only when they are the WHOLE literal: prose can say "rate LIMIT 5 exceeded",
# "ORDER BY the king", "COMMIT to memory" or "unknown value = ? for {}", a fragment builder cannot.
SQL_FRAGMENTS = re.compile(
    r"^[\s,]*(?:[\w`.{}]+\s*)?(?:=|<>|!=|<=|>=|<|>)\s*\?[\s,)]*$"
    r"|^\s*,\s*\?\s*$|^\s*\?(?:\s*,\s*\?)+\s*$"
    r"|^\s*(?:ORDER|GROUP)\s+BY\s+" + NAME + r"(?:\s+(?:ASC|DESC))?(?:\s*,\s*" + NAME + r"(?:\s+(?:ASC|DESC))?)*\s*$"
    r"|^\s*LIMIT\s+(?:\{[^}]*\}|\?|\d+)(?:\s*,\s*(?:\{[^}]*\}|\?|\d+))?(?:\s+OFFSET\s+(?:\{[^}]*\}|\?|\d+))?\s*$"
    r"|^\s*(?:START\s+TRANSACTION|BEGIN(?:\s+(?:TRANSACTION|WORK))?|COMMIT|ROLLBACK(?:\s+TO\s+(?:SAVEPOINT\s+)?\w+)?"
    r"|SAVEPOINT\s+\w+|RELEASE\s+SAVEPOINT\s+\w+)\s*;?\s*$"
    r"|^\s*CALL\s+[\w`.{}]+\s*\(|^\s*USE\s+[\w`{}]+\s*;?\s*$"
    r"|^\s*SHOW\s+(?:FULL\s+)?(?:TABLES|COLUMNS|INDEX|INDEXES|CREATE|VARIABLES|STATUS|WARNINGS|DATABASES|SCHEMAS|PROCESSLIST)\b")

# The prefilter: every shape above holds one of these words or placeholder marks, so text with none of
# them near the change cannot hold a hit and the literal scan is skipped. Checked by the self-test.
SQL_ANCHORS = re.compile(
    r"\b(?:INSERT|REPLACE|UPDATE|DELETE|SELECT|DUPLICATE|CREATE|ALTER|DROP|TRUNCATE|RENAME|ANALYZE|OPTIMIZE|"
    r"REPAIR|CHECK|LOCK|UNLOCK|VALUES|WHERE|JOIN|PREPARE|SET|PRAGMA|ORDER|GROUP|LIMIT|START|BEGIN|COMMIT|"
    r"ROLLBACK|SAVEPOINT|RELEASE|CALL|USE|SHOW)\b|[=<>,]\s*\?|\?\s*,|(?i:information_schema|performance_schema)")

# The libmysqlclient and sqlite3 C APIs by name: a helper of ours that merely starts with the prefix
# (mysql_get_config, mysql_error_text, sqlite3_wrapper_open) is not the client library.
MYSQL_FUNCS = (
    "affected_rows autocommit change_user character_set_name close commit connect create_db data_seek debug "
    "drop_db dump_debug_info eof errno error escape_string fetch_field fetch_field_direct fetch_fields "
    "fetch_lengths fetch_row field_count field_seek field_tell free_result get_character_set_info "
    "get_client_info get_client_version get_host_info get_option get_proto_info get_server_info "
    "get_server_version get_ssl_cipher hex_string info init insert_id kill library_end library_init "
    "list_dbs list_fields list_processes list_tables more_results next_result num_fields num_rows options "
    "options4 optionsv ping query read_query_result real_connect real_connect_dns_srv real_escape_string "
    "real_escape_string_quote real_query refresh reload reset_connection result_metadata rollback row_seek "
    "row_tell select_db send_query server_end server_init set_character_set set_local_infile_default "
    "set_local_infile_handler set_server_option shutdown sqlstate ssl_set stat store_result thread_end "
    "thread_id thread_init thread_safe use_result warning_count "
    "stmt_affected_rows stmt_attr_get stmt_attr_set stmt_bind_param stmt_bind_result stmt_close "
    "stmt_data_seek stmt_errno stmt_error stmt_execute stmt_fetch stmt_fetch_column stmt_field_count "
    "stmt_free_result stmt_init stmt_insert_id stmt_next_result stmt_num_rows stmt_param_count "
    "stmt_param_metadata stmt_prepare stmt_reset stmt_result_metadata stmt_row_seek stmt_row_tell "
    "stmt_send_long_data stmt_sqlstate stmt_store_result").split()
SQLITE_FUNCS = (
    "open open_v2 close close_v2 exec prepare prepare_v2 prepare_v3 step reset finalize clear_bindings "
    "bind_int bind_int64 bind_double bind_text bind_text16 bind_blob bind_null bind_zeroblob bind_value "
    "bind_pointer bind_parameter_count bind_parameter_index bind_parameter_name column_int column_int64 "
    "column_double column_text column_text16 column_blob column_bytes column_bytes16 column_type "
    "column_count column_name column_value column_decltype column_database_name column_table_name "
    "column_origin_name data_count errmsg errcode extended_errcode extended_result_codes errstr changes "
    "total_changes last_insert_rowid busy_timeout busy_handler complete get_table free_table free malloc "
    "realloc mprintf snprintf vsnprintf create_function create_collation config initialize shutdown "
    "libversion libversion_number sourceid threadsafe interrupt db_handle db_config limit backup_init "
    "backup_step backup_finish load_extension enable_load_extension wal_checkpoint wal_hook "
    "progress_handler trace trace_v2 profile update_hook commit_hook rollback_hook stmt_readonly "
    "stmt_busy sql expanded_sql serialize deserialize table_column_metadata blob_open blob_close "
    "blob_read blob_write blob_bytes").split()
# The SQLite constants by family: our own SQLITE_-prefixed names are not the library's.
SQLITE_CONSTANTS = (
    r"SQLITE_(?:OK|ERROR|INTERNAL|PERM|ABORT|BUSY|LOCKED|NOMEM|READONLY|INTERRUPT|NOTFOUND|FULL|PROTOCOL|EMPTY|"
    r"SCHEMA|TOOBIG|MISMATCH|MISUSE|NOLFS|AUTH|FORMAT|RANGE|NOTADB|NOTICE|WARNING|ROW|DONE|INTEGER|FLOAT|TEXT|"
    r"BLOB|NULL|TRANSIENT|STATIC|UTF8|DENY|IGNORE|(?:IOERR|CORRUPT|CANTOPEN|CONSTRAINT|OPEN|UTF16|CONFIG|DBCONFIG|"
    r"LIMIT|CHECKPOINT)(?:_[A-Z0-9_]+)?)")
# Not a namespace-qualified name (hb::mysql_error is ours) and not a member call; a leading :: is the global API.
CLIENT_CALL = re.compile(
    r"(?<![\w.>])(?<!\w::)(?<!>::)(?:mysql_(?:" + "|".join(MYSQL_FUNCS) + r")|sqlite3_(?:" + "|".join(SQLITE_FUNCS)
    + r"))\s*\("
    r"|\b(?:MYSQL|MYSQL_[A-Z0-9_]+|" + SQLITE_CONSTANTS + r")\b"
    r"|\b(?:sqlite3|sqlite3_stmt|sqlite3_value|sqlite3_context|sqlite3_blob|sqlite3_backup|my_bool|my_ulonglong)\b")
CLIENT_HINT = re.compile(r"(?i)mysql|mariadb|sqlite|cppconn|my_bool|my_ulonglong")
CLIENT_INCLUDE = re.compile(
    r"^\s*#\s*include\s*[<\"](?:mysql/|mariadb/|cppconn/|mysqlx/|sqlite/|mysql\.h|mysql_(?:driver|connection|com|"
    r"version|time|embed)\.h|mysqld_(?:error|ername)\.h|mariadb\w*\.h|mysqlclient|mysqlcppconn|sqlite3(?:ext)?\.h)")

CONTEXT_LINES = 2
# Past this the text is skipped: a hook that outruns its 10 s timeout is an allow, which could cost W3 its
# deny on the same call. Real database-layer files are under 0.5 MB.
TEXT_MAX_CHARS = 1024 * 1024
# What may sit between two adjacent literals: comments, whitespace, a line splice, one string prefix.
JOIN_GAPS = ("", "u8", "u", "U", "L")
SELECT_WORD = re.compile(r"\bSELECT\b")
FROM_WORD = re.compile(r"\bFROM\b")
LIT_START = re.compile(r"^\s*(?:u8|[uUL])?\"")
LIT_END = re.compile(r"\"\s*(?://.*)?$")
RAW_OPEN = re.compile(r"(?<![\w])(?:u8|[uUL])?R\"([^()\\\s\"]{0,16})\(")


def db_layer_rel(path):
    """The src/-relative path of a database-layer C++ file, or None."""
    if not path or not isinstance(path, str):
        return None
    p = path.replace("\\", "/")
    low = p.lower()
    if not low.endswith(HEADER_EXT + SOURCE_EXT) or any(seg in low for seg in SKIP_SEGMENTS):
        return None
    m = DB_LAYER.search(low)
    return p[m.start(1):] if m else None


def is_sql(norm):
    if SQL_SHAPES.search(norm) or SQL_FRAGMENTS.search(norm):
        return True
    select = SELECT_WORD.search(norm)
    return select is not None and FROM_WORD.search(norm, select.end()) is not None


def joins(gap):
    """Whether the text between two string literals leaves them adjacent (one literal)."""
    return COMMENT.sub("", gap).replace("\\\r\n", "").replace("\\\n", "").strip() in JOIN_GAPS


def normalize(body):
    """A literal's text as SQL sees it: line splices removed, \\n \\t \\r as spaces, whitespace collapsed."""
    body = body.replace("\\\r\n", "").replace("\\\n", "")
    return " ".join(ESCAPE_SPACE.sub(" ", body).split())


def literals(text):
    """[(first line, last line, normalized text), ...] for every string literal of `text`, comments
    skipped, adjacent literals joined into one."""
    out = []
    line = 0
    pos = 0
    prev_end = -1
    for m in TOKEN.finditer(text):
        line += text.count("\n", pos, m.start())
        tok = m.group(0)
        breaks = tok.count("\n")
        kind = m.lastgroup if m.lastgroup != "delim" else "raw"
        if kind in ("str", "raw"):
            if kind == "raw" and "(" in tok and ")" in tok:
                body = tok[tok.index("(") + 1:tok.rindex(")")]
            else:
                body = tok[1:-1] if len(tok) > 1 and tok.endswith('"') else tok[1:]
            body = normalize(body)
            if out and prev_end >= 0 and joins(text[prev_end:m.start()]):
                out[-1][1] = line + breaks
                out[-1][2].append(body)
            else:
                out.append([line, line + breaks, [body]])
            prev_end = m.end()
        elif kind not in ("line", "block"):
            prev_end = -1
        line += breaks
        pos = m.end()
    return [(first, last, " ".join(parts)) for first, last, parts in out]


def too_big(*texts):
    return any(t is not None and len(t) > TEXT_MAX_CHARS for t in texts)


def texts_for(tool, ti, offline):
    """(text before, text after, changed line set or None, whole) for one call, or None - also when a
    text is past TEXT_MAX_CHARS, before any diffing."""
    path = ti.get("file_path") or ""
    disk = None if offline else read_file(path)
    if tool == "Write":
        text = ti.get("content") or ""
        if too_big(disk, text):
            return None
        return (disk or ""), text, (changed_lines(disk, text) if disk is not None else None), True
    edits = edits_of(tool, ti)
    if not edits:
        return None
    if disk is not None:
        after = apply_edits(disk, edits)
        if after is not None:
            if too_big(disk, after):
                return None
            return disk, after, changed_lines(disk, after), True
    olds = "\n".join(e[0] for e in edits)
    news = "\n".join(e[1] for e in edits)
    if too_big(olds, news):
        return None
    return olds, news, changed_lines(olds, news), False


def new_sql_literals(before, after, changed):
    """Lines of `after` that add a SQL literal the text before did not hold."""
    added = [(first, last, norm) for first, last, norm in literals(after) if is_sql(norm)]
    if not added:
        return []
    have = Counter(norm for _a, _b, norm in literals(before) if is_sql(norm))
    total = Counter(norm for _a, _b, norm in added)
    out = []
    for first, last, norm in added:
        if total[norm] <= have[norm]:
            continue
        if changed is None or any(i in changed for i in range(first, last + 1)):
            out.append(first)
    return out


def client_calls(after, changed):
    """Changed lines of `after` that call the native client library or include it."""
    code, _comments = strip_code(after)
    raw = after.replace("\r\n", "\n").split("\n")
    out = []
    for i, line in enumerate(code):
        if changed is not None and i not in changed:
            continue
        if CLIENT_INCLUDE.match(raw[i]) or CLIENT_CALL.search(line):
            out.append(i)
    return out


def raw_string_spans(text):
    """[(first line, last line), ...] of every raw string literal in `text`, in order, none inside another."""
    if 'R"' not in text:
        return []
    spans = []
    covered = -1
    line = 0
    pos = 0
    for m in RAW_OPEN.finditer(text):
        if m.start() < covered:
            continue
        end = text.find(")" + m.group(1) + '"', m.end())
        end = len(text) if end < 0 else end
        line += text.count("\n", pos, m.start())
        pos = m.start()
        spans.append((line, line + text.count("\n", m.start(), end)))
        covered = end
    return spans


def near_changed(lines, changed):
    """The changed lines with CONTEXT_LINES around each, grown to every whole literal they touch (a raw
    string, a run of adjacent literals, a backslash continuation), as one text. Every literal a write
    changes lies inside it, so the anchors need only be searched here; the full lexing runs on a hit.
    Written to take time about proportional to the lines (gaps of blank lines are skipped through a cache,
    a raw string is added once); that is a design aim, backed by the timed HOSTILE cases, not a proof."""
    if changed is None:
        return "\n".join(lines)
    count = len(lines)
    spans = raw_string_spans("\n".join(lines))
    firsts = [first for first, _last in spans]
    added_spans = set()
    is_code = [bool(line.strip()) and not line.lstrip().startswith("//") for line in lines]
    nearest = ({}, {})  # per direction: line -> the nearest code line from it, or None

    def code_line(j, step):
        cache = nearest[step > 0]
        walked = []
        while 0 <= j < count and j not in cache and not is_code[j]:
            walked.append(j)
            j += step
        found = cache[j] if j in cache else (j if 0 <= j < count else None)
        for k in walked:
            cache[k] = found
        return found

    keep = set()
    todo = []
    for i in changed:
        todo.extend(range(max(0, i - CONTEXT_LINES), min(count, i + CONTEXT_LINES + 1)))
    while todo:
        j = todo.pop()
        if j in keep or not 0 <= j < count:
            continue
        keep.add(j)
        k = bisect_right(firsts, j) - 1
        if k >= 0 and spans[k][1] >= j and k not in added_spans:
            added_spans.add(k)
            todo.extend(range(spans[k][0], spans[k][1] + 1))
        if not is_code[j]:
            continue
        up = code_line(j - 1, -1)
        if up is not None and (lines[up].endswith("\\") or (LIT_START.match(lines[j]) and LIT_END.search(lines[up]))):
            todo.extend(range(up, j))
        down = code_line(j + 1, 1)
        if down is not None and (lines[j].endswith("\\") or (LIT_END.search(lines[j]) and LIT_START.match(lines[down]))):
            todo.extend(range(j + 1, down + 1))
    return "\n".join(lines[i] for i in sorted(keep))


def evaluate_tool(event, offline=False):
    tool = event.get("tool_name") or ""
    ti = event.get("tool_input")
    if tool not in ("Write", "Edit", "MultiEdit") or not isinstance(ti, dict):
        return []
    rel = db_layer_rel(ti.get("file_path"))
    if rel is None:
        return []
    texts = texts_for(tool, ti, offline)
    if texts is None:
        return []
    before, after, changed, whole = texts
    raw = after.replace("\r\n", "\n").split("\n")
    near = ESCAPE_SPACE.sub(" ", near_changed(raw, changed))
    found = (("S1q", new_sql_literals(before, after, changed) if SQL_ANCHORS.search(near) else []),
             ("S1n", client_calls(after, changed) if CLIENT_HINT.search(near) else []))
    hits = []
    for rid, lines in found:
        if lines:
            hits.append((rel, rid, [(i, excerpt(raw[i])) for i in sorted(set(lines))], whole))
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
    denied = [(rel, rid, found) for rel, rid, found, _whole in tool_hits if rid in enforce]
    if not denied:
        return None
    reasons = ["%s: %s:%d `%s` - %s" % (rid, rel, found[0][0] + 1, found[0][1], MSG.get(rid, ""))
               for rel, rid, found in denied]
    return {"hookSpecificOutput": {"hookEventName": "PreToolUse", "permissionDecision": "deny",
                                   "permissionDecisionReason": " | ".join(reasons)}}


DB = "src/shared/db/x.cpp"
SCHEMA = "src/schema/x.cpp"
SERVER = "src/server/x.cpp"
LOGIN = "src/loginserver/x.cpp"
HDR = "src/shared/db/x.h"


def body(*statements):
    """A function body around the given statements, tab-indented."""
    return "void f()\n{\n" + "".join("\t" + s + "\n" for s in statements) + "}\n"


# (rule, path, text, must fire): each judged as a Write of a new file
CASES = [
    # S1q: SQL text in a literal
    ("S1q", DB, body('std::string sql = std::format("INSERT INTO {} ({}) VALUES ({})", t, c, v);'), True),
    ("S1q", DB, body('sql += std::format(" WHERE {}", join_names(condition, " AND ", " = ?"));'), True),
    ("S1q", SCHEMA, body('n.prepare("SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA = ?");'), True),
    ("S1q", SERVER, body('q.execute("DELETE FROM player_items WHERE id = 1");'), True),
    ("S1q", LOGIN, body('q.execute("UPDATE accounts SET locked = 1");'), True),
    ("S1q", DB, body('n.execute(R"(INSERT INTO t VALUES (1))");'), True),
    ("S1q", DB, body('n.execute("INSERT INTO t SELECT 1 ON DUPLICATE KEY UPDATE a = 1");'), True),
    ("S1q", DB, body('n.execute("SHOW TABLES");'), True),
    ("S1q", HDR, 'constexpr std::string_view q = "SELECT * FROM items";\n', True),
    ("S1q", DB, body('n.execute("DROP TABLE t");'), True),
    ("S1q", SERVER, body('n.execute("SELECT MAX(id) FROM t");'), True),
    ("S1q", DB, 'constexpr std::string_view s = "information_schema";\n', True),
    # multi-line: a statement in adjacent literals or a raw string, no ORDER BY to catch it on the way
    ("S1q", DB, body('n.execute("SELECT id, name "', '          "FROM items");'), True),
    ("S1q", DB, body('n.execute("SELECT id, name "', '          // the list', '', '          "FROM items");'), True),
    ("S1q", DB, body('n.execute(R"(', '\tSELECT id,', '\t       name', '\tFROM items', ')");'), True),
    ("S1q", DB, body('n.execute("INSERT "', '          "INTO t");'), True),
    ("S1q", DB, body('n.execute("INSERT \\', '\tINTO t");'), True),
    ("S1q", DB, body('n.execute("SELECT a\\nFROM t");'), True),
    # a keyword right after an escape: "\nDELETE" reads as the word nDELETE to a plain \b
    ("S1q", DB, body('n.execute("\\nDELETE FROM t");'), True),
    ("S1q", DB, body('n.execute("\\tSELECT * FROM t");'), True),
    ("S1q", DB, body('n.execute("\\n\\nSELECT id FROM t");'), True),
    ("S1q", DB, body('n.execute("a\\nDELETE FROM t");'), True),
    ("S1q", DB, body('n.execute("\\nCOMMIT");'), True),
    ("S1q", DB, body('n.execute("a \\nSELECT a FROM t");'), True),
    ("S1q", DB, body('n.execute("\\r\\nINSERT INTO t VALUES (1)");'), True),
    # adjacent literals joined across a line splice or a string prefix; neither half is a shape alone
    ("S1q", DB, body('n.execute("INSERT " \\', '\t"INTO t");'), True),
    ("S1q", DB, body('n.execute(u8"INSERT " u8"INTO t");'), True),
    ("S1q", DB, body('n.execute("SELECT id " \\', '\t"FROM items");'), True),
    ("S1q", DB, body('n.execute(u8"SELECT id "', '\t"FROM items");'), True),
    ("S1q", DB, body('n.execute("SELECT id, name "', '          "FROM items "', '          "WHERE id = ? "', '          "AND kind = ?");'), True),
    # fragments a builder appends, and the shapes added 2026-09-29
    ("S1q", DB, body('sql += " ORDER BY {}";'), True),
    ("S1q", DB, body('sql += " LIMIT {}";'), True),
    ("S1q", DB, body('marks += ", ?";'), True),
    ("S1q", DB, body('n.execute("START TRANSACTION");'), True),
    ("S1q", DB, body('n.execute("BEGIN");'), True),
    ("S1q", DB, body('n.execute("COMMIT");'), True),
    ("S1q", DB, body('n.execute("ROLLBACK");'), True),
    ("S1q", DB, body('n.execute("PRAGMA journal_mode = WAL");'), True),
    ("S1q", DB, body('n.execute("CALL purge_old(?)");'), True),
    ("S1q", DB, body('n.execute("USE hb_world");'), True),
    ("S1q", DB, body('n.execute("RENAME TABLE a TO b");'), True),
    ("S1q", DB, body('n.execute("CREATE UNIQUE INDEX i ON t (c)");'), True),
    ("S1q", DB, body('n.execute("CREATE TRIGGER x BEFORE INSERT ON t FOR EACH ROW SET NEW.a = 1");'), True),
    ("S1q", DB, body('n.execute("ANALYZE TABLE t");'), True),
    # S1q must not fire: prose, comments, log lines, field-map calls, out-of-scope files
    ("S1q", DB, body('log::error("{}: insert into {} failed: {}", a, b, c);'), False),
    ("S1q", DB, body('// INSERT INTO is built by the layer: "SELECT * FROM t"', 'auto rows = db.select("items", {}, {});'), False),
    ("S1q", DB, body('/* DELETE FROM t WHERE id = ? */', 'db.remove("items", where);'), False),
    ("S1q", SERVER, body('log::warning("pickup: could not mint a player_items row (insert failed)");', 'log::info("shop: UPDATE received");'), False),
    ("S1q", SERVER, body('db.insert("player_items", fields{{"id", 1}});', 'auto n = db.count("items", where{});'), False),
    ("S1q", SERVER, body('send("SELECT CHARACTER");', 'log::info("PREPARE for battle");'), False),
    ("S1q", SERVER, body('log::info("rate LIMIT 5 exceeded");'), False),
    ("S1q", SERVER, body('log::info("unknown value = ? for {}", key);'), False),
    ("S1q", SERVER, body('log::info("ORDER BY the king");'), False),
    ("S1q", SERVER, body('auto label = "?";'), False),
    ("S1q", SERVER, body('log::info("BEGIN the ritual");', 'log::info("COMMIT to memory");', 'log::info("USE the force");', 'log::info("CALL for help");'), False),
    ("S1q", SERVER, body('log::info("START TRANSACTION now");', 'log::info("GROUP BY the tribe");'), False),
    ("S1q", "src/client/game/x.cpp", body('q.execute("SELECT * FROM t");'), False),
    ("S1q", "src/tools/x/x.cpp", body('q.execute("SELECT * FROM t");'), False),
    ("S1q", "src/shared/util/x.cpp", body('q.execute("SELECT * FROM t");'), False),
    ("S1q", "external/schemata/include/schemata/x.h", 'constexpr auto q = "SELECT * FROM t";\n', False),
    ("S1q", "working/reference/original/src/server/x.cpp", 'constexpr auto q = "SELECT * FROM t";\n', False),
    ("S1q", "src/server/x.py", 'q = "SELECT * FROM t"\n', False),
    # S1n: the native client library
    ("S1n", DB, '#include <mysql.h>\n', True),
    ("S1n", DB, '#include <mysql/mysql.h>\n', True),
    ("S1n", SERVER, '#include "sqlite3.h"\n', True),
    ("S1n", SERVER, '#include <sqlite/sqlite3.h>\n', True),
    ("S1n", DB, '#include <mysqld_error.h>\n', True),
    ("S1n", DB, '#include <mysql_driver.h>\n', True),
    ("S1n", DB, '#include <cppconn/driver.h>\n', True),
    ("S1n", DB, '#include <mysqlx/xdevapi.h>\n', True),
    ("S1n", DB, body('MYSQL* h = mysql_init(nullptr);'), True),
    ("S1n", DB, body('mysql_stmt_execute(stmt);'), True),
    ("S1n", LOGIN, body('auto n = mysql_real_escape_string(h, out, in, len);'), True),
    ("S1n", SCHEMA, body('sqlite3_exec(db, s, nullptr, nullptr, nullptr);'), True),
    ("S1n", DB, 'struct s\n{\n\tMYSQL_RES* result = nullptr;\n};\n', True),
    ("S1n", SERVER, body('sqlite3* db = nullptr;'), True),
    ("S1n", DB, body('mysql_options(h, MYSQL_OPT_RECONNECT, &on);'), True),
    ("S1n", DB, body('my_bool on = 1;'), True),
    ("S1n", DB, body('if (rc != SQLITE_OK)', '{', '}'), True),
    ("S1n", DB, body('if (rc == SQLITE_CONSTRAINT_UNIQUE)', '{', '}'), True),
    ("S1n", DB, body('sqlite3_bind_text(s, 1, v, -1, SQLITE_TRANSIENT);'), True),
    ("S1n", DB, body('auto r = ::mysql_query(h, s);'), True),
    ("S1n", DB, body('auto r = ::sqlite3_step(s);'), True),
    # S1n must not fire: Schemata's own header, names that only start like the API, comments, other dirs
    ("S1n", DB, '#include <schemata/mysql.h>\n', False),
    ("S1n", DB, body('m_native = schemata::mysql(options_for(config));'), False),
    ("S1n", SCHEMA, 'inline constexpr std::string_view mysql_binary_collation = "utf8mb4_0900_bin";\n', False),
    ("S1n", SCHEMA, 'std::vector<std::string> mysql_model_problems();\n', False),
    ("S1n", SERVER, 'class mysql_persistence_backend final : public persistence_backend\n{\n};\n', False),
    ("S1n", DB, body('// mysql_init(nullptr) and MYSQL_STMT live in schemata', 'log::info("mysql_close and sqlite3_open");'), False),
    ("S1n", DB, body('auto* e = dynamic_cast<const schemata::database_error*>(&x);', 'x.mysql_ping();'), False),
    ("S1n", DB, body('auto c = mysql_get_config(options);', 'auto t = mysql_error_text(code);'), False),
    ("S1n", DB, body('mysql_ping_worker();', 'mysql_connect_options(o);', 'mysql_stmt_cache(k);', 'mysql_query_plan(q);'), False),
    # a namespace-qualified name is ours (only a leading :: is the global API), and so are our SQLITE_ names
    ("S1n", DB, body('auto e = hb::mysql_error(rc);', 'auto i = db::mysql_info();'), False),
    ("S1n", DB, body('auto f = std::sqlite3_free(p);', 'auto x = ns::inner::mysql_close(h);'), False),
    ("S1n", DB, body('constexpr int a = SQLITE_CACHE_SIZE;', 'auto b = SQLITE_BACKUP_DIR;'), False),
    ("S1n", DB, body('sqlite3_wrapper_open(path);', 'sqlite3_errors_text(rc);'), False),
    ("S1n", "src/client/game/x.cpp", '#include <mysql.h>\n', False),
    ("S1n", "external/mysql/include/mysql.h", '#include <mysql.h>\n', False),
]

KEPT = body('auto s = std::format("DELETE FROM {}", t);')
LONG_RAW = body('n.execute(R"(', '\tSELECT id,', '\t       name,', '\t       kind,', '\t       owner', '\tFROM items', '\tWHERE id = ?', ')");')
LONG_CONCAT = body('n.execute("SELECT id, name "', '          "FROM items "', '          "LEFT "', '          "JOIN kinds "', '          "USING (kind_id) "', '          "LIMIT 5");')

# (old text, new text, S1q must fire): each judged as an Edit of a database-layer file
EDIT_CASES = [
    (KEPT, KEPT.replace("void f()", "void g()"), False),                          # an unrelated edit beside SQL
    (KEPT, body('auto s = std::format(', '\t"DELETE FROM {}", t);'), False),      # re-wrapped
    (KEPT, KEPT.replace("\t", "\t\t"), False),                                    # re-indented
    (body('n.execute("SELECT a "', '          "FROM t");'),
     body('n.execute("SELECT a " // why', '          "FROM t");'), False),          # a comment between the parts
    (KEPT, KEPT.replace('"DELETE FROM {}"', '"DELETE FROM {} WHERE id = ?"'), True),   # a new shape
    (KEPT, KEPT.replace("}\n", '\tauto q = "SELECT COUNT(*) FROM t";\n}\n'), True),    # a second statement
    (KEPT, KEPT + KEPT.replace("void f()", "void g()"), True),                    # a second copy of a statement
    ("void f()\n{\n}\n", KEPT, True),                                              # SQL added to a clean function
    (body('auto s = "SELECT * FROM t";'), body('auto s = "SELECT * FROM t";', 'auto t = "SELECT * FROM t";'), True),
    # only a line far from the keywords changes: the whole literal is still judged
    (LONG_RAW, LONG_RAW.replace("owner", "owner, flags"), True),
    (LONG_RAW, LONG_RAW.replace("id = ?", "id = ? AND kind = ?"), True),
    (LONG_CONCAT, LONG_CONCAT.replace("LIMIT 5", "LIMIT 6"), True),
    (LONG_CONCAT, LONG_CONCAT.replace("USING (kind_id)", "USING (kind_id) "), False),  # whitespace only
    (body('log::info("a");', 'log::info("b");'), body('log::info("a");', 'log::info("c");'), False),
]


HOSTILE_SECONDS = 2.0
# (name, tool, text): each just under TEXT_MAX_CHARS
HOSTILE = (
    ("100k SELECT in a raw string", "Write", body('n.execute(R"(' + "SELECT " * 100000 + ')");')),
    ("100k UPDATE x in a literal", "Write", body('n.execute("' + "UPDATE x " * 100000 + '");')),
    ("100k unterminated raw openers", "Write", 'R"(' * 100000),
    ("100k blank lines, all changed", "Edit", "\n" * 100000),
    ("100k mysql_zz( calls", "Write", body("mysql_zz(" * 100000)),
    ("200k adjacent literals", "Write", body('n.execute("UPDATE x SET a = 1 " ' + '"a" ' * 200000 + ");")),
)


def as_event(path, text):
    return {"tool_name": "Write", "tool_input": {"file_path": path, "content": text}}


def run_self_test():
    """(case count, [failure, ...]): the table, the edit cases, the prefilter, the log line and the deny path."""
    failures = []
    count = len(CASES)
    for rid in MSG:
        if not any(c[0] == rid and c[3] for c in CASES) or not any(c[0] == rid and not c[3] for c in CASES):
            failures.append("%s lacks a must-fire or must-not-fire case" % rid)
    for rid, path, text, want in CASES:
        got = any(r == rid for _rel, r, _f, _w in evaluate_tool(as_event(path, text), offline=True))
        if got != want:
            failures.append("%s must %s: %s %r" % (rid, "fire" if want else "not fire", path, text[:70]))
    # an edit is judged on the literals it adds, never on the ones the file holds
    for old, new, want in EDIT_CASES:
        count += 1
        ev = {"tool_name": "Edit", "tool_input": {"file_path": DB, "old_string": old, "new_string": new}}
        got = any(r == "S1q" for _rel, r, _f, _w in evaluate_tool(ev, offline=True))
        if got != want:
            failures.append("S1q edit must %s: %r -> %r" % ("fire" if want else "not fire", old[:40], new[-60:]))
    # the prefilter is a superset: any window that leads to a hit was passed, and a far-away change
    # grows to the whole literal
    count += 1
    lines = LONG_RAW.split("\n")
    grown = near_changed(lines, {len(lines) - 4})
    if "SELECT" not in grown or "FROM" not in grown:
        failures.append("near_changed did not grow to the whole raw string: %r" % grown[:80])
    count += 1
    lines = LONG_CONCAT.split("\n")
    if "SELECT" not in near_changed(lines, {len(lines) - 3}):
        failures.append("near_changed did not grow to the whole run of adjacent literals")
    count += 1
    if "SELECT" in near_changed(("x;\n" * 20 + "SELECT\n" + "x;\n" * 20).split("\n"), {40}):
        failures.append("near_changed grew past its context on plain lines")
    # a MultiEdit adding SQL fires
    count += 1
    multi = {"tool_name": "MultiEdit", "tool_input": {"file_path": DB, "edits": [
        {"old_string": "int a;", "new_string": 'int a;\nauto q = "UPDATE t SET a = 1";'}]}}
    if not any(r == "S1q" for _rel, r, _f, _w in evaluate_tool(multi, offline=True)):
        failures.append("S1q must fire on a MultiEdit")
    # malformed events never raise and never fire
    for bad in ({}, {"tool_name": "Write"}, {"tool_name": "Write", "tool_input": None},
                {"tool_name": "Write", "tool_input": {"file_path": None, "content": "SELECT * FROM t"}},
                {"tool_name": "Edit", "tool_input": {"file_path": DB}}, {"tool_name": "Bash", "tool_input": {"command": "x"}},
                {"tool_name": "NotebookEdit", "tool_input": {"notebook_path": DB}}):
        count += 1
        try:
            if evaluate_tool(bad, offline=True):
                failures.append("S1 fired on %r" % (bad,))
        except Exception as exc:
            failures.append("S1 raised on %r: %r" % (bad, exc))
    # hostile input stays fast: a hook past its timeout is an allow, so each near-cap case gets a budget
    # a quadratic scan would blow (measured 0.1-0.7 s on the slowest case, budget HOSTILE_SECONDS)
    for name, tool, text in HOSTILE:
        count += 1
        if tool == "Write":
            ev = as_event(DB, text)
        else:
            ev = {"tool_name": "Edit", "tool_input": {"file_path": DB, "old_string": "void f()\n{\n}\n", "new_string": text}}
        started = time.perf_counter()
        evaluate_tool(ev, offline=True)
        took = time.perf_counter() - started
        if took > HOSTILE_SECONDS:
            failures.append("S1 took %.1f s on %s (budget %.1f s)" % (took, name, HOSTILE_SECONDS))
    # past TEXT_MAX_CHARS a text is skipped (before any diffing), under it the same SQL is found
    filler = "// x\n" * (TEXT_MAX_CHARS // 5 + 1)  # just over the cap on its own
    count += 1
    if evaluate_tool(as_event(DB, body('n.execute("DROP TABLE t");') + filler), offline=True):
        failures.append("S1 judged a Write over TEXT_MAX_CHARS")
    count += 1
    if not evaluate_tool(as_event(DB, body('n.execute("DROP TABLE t");') + filler[:len(filler) // 2]), offline=True):
        failures.append("S1 skipped a Write under TEXT_MAX_CHARS")
    count += 1
    big_edit = {"tool_name": "Edit", "tool_input": {"file_path": DB, "old_string": filler, "new_string": 'auto q = "DROP TABLE t";'}}
    if evaluate_tool(big_edit, offline=True):
        failures.append("S1 judged an Edit whose old text is over TEXT_MAX_CHARS")
    # the log line names the rule, the file and the mode; the message is ASCII
    count += 1
    ev = as_event(DB, body('n.execute("DROP TABLE t");', 'mysql_close(h);'))
    hits = evaluate_tool(ev, offline=True)
    rows = log_rows(ev, hits, [], 1)
    if sorted(r["rule"] for r in rows) != ["S1n", "S1q"] or any(r["mode"] != MODE or r["file"] != DB for r in rows):
        failures.append("S1 log rows are wrong: %r" % rows)
    for rid, msg in MSG.items():
        try:
            msg.encode("ascii")
        except UnicodeEncodeError:
            failures.append("%s message is not ASCII" % rid)
    # log-only: the real ENFORCE never denies S1, a forced enforce does, once per enforced id
    count += 1
    if ENFORCE & set(MSG):
        failures.append("an S1 id is in ENFORCE; S1 is log-only")
    if decide(ev, hits, []) is not None or decide(ev, hits, [], enforce=frozenset({"W3"})) is not None:
        failures.append("S1 denied while log-only")
    out = (decide(ev, hits, [], enforce=frozenset({"S1q"})) or {}).get("hookSpecificOutput", {})
    reason = out.get("permissionDecisionReason", "")
    if out.get("permissionDecision") != "deny" or "S1q" not in reason or "S1n" in reason or "PM" not in reason:
        failures.append("S1q did not deny alone when enforced")
    else:
        try:
            reason.encode("ascii")
        except UnicodeEncodeError:
            failures.append("S1 deny output is not ASCII")
    return count, failures
