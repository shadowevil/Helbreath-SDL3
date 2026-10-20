"""check_tool_drift.py - HB-0668: do our tools still mirror the code and the fixture they copy?

  1. Every enum label table in the Forge pages (working/forge/*/index.html) against its C++ enum in src/shared/game.
  2. test_accounts.py `kit_expected` against what stage/server/db/dev/player_test_kit_fixture.sql inserts.

Exit 0 = clean, 1 = drift, 2 = the check itself could not run (a crash is never reported as drift). Output is ASCII.
A Forge table with no mapping here is reported (UNMAPPED) and counts as drift: add it to TABLE_MAP, or to NOT_AN_ENUM
with the reason. A C++ enum entry the parser cannot read is reported too, never skipped.

    python src/tools/scripts/check_tool_drift.py [--root <repo>]
    python src/tools/scripts/check_tool_drift.py --self-test   (plants faults; every one must be reported)
"""
import argparse
import ast
import os
import re
import sys

GAME_DIR = ("src", "shared", "game")
FORGE_DIR = ("working", "forge")
TEST_ACCOUNTS = ("src", "tools", "test_accounts", "test_accounts.py")
FIXTURE = ("stage", "server", "db", "dev", "player_test_kit_fixture.sql")
ENUM_HEAD = re.compile(r"enum\s+class\s+(\w+)\s*(?::\s*[\w:]+)?\s*\{")
CONST_ID = re.compile(r"constexpr\s+[\w:\s]+?\s+profession_(\w+)_id\s*=\s*(\w+)\s*;")
ENTRY_LINE = re.compile(r"^\s*[A-Za-z_]\w*\s*(?:=|,|$)", re.M)
PROFESSION_ENUM = "profession_*_id"

# Forge table -> (C++ source file, enum name, mode). "full": both sides must match exactly. "subset": the Forge lists
# only some of the enum (a restriction field), so only the Forge's own rows are checked against C++.
TABLE_MAP = {
    "item_type": ("item.h", "item_type", "full"),
    "item_sub_type": ("item.h", "item_sub_type", "full"),
    "equip_position": ("item.h", "equip_position", "full"),
    "material_type": ("item.h", "material_type", "full"),
    "bind_type": ("item.h", "item_bind", "full"),
    "sex_restriction": ("item.h", "sex_requirement", "full"),
    "effect.kind": ("item.h", "item_effect", "full"),
    "effect.trigger": ("item.h", "effect_trigger", "full"),
    "faction_restriction": ("entity.h", "faction", "subset"),
    "profession_id": ("profession.h", PROFESSION_ENUM, "full"),
}
# A page's own constant (not the ENUMS object): (page, constant) -> mapping.
CONST_MAP = {
    ("recipe_forge", "PROFESSIONS"): ("profession.h", PROFESSION_ENUM, "full"),
    ("recipe_forge", "STATIONS"): ("gameobject.h", "station_type", "full"),
}
NOT_AN_ENUM = {
    "is_dyable": "0/1 flag",
    "is_unique": "0/1 flag",
    "is_sellable": "0/1 flag",
    # data-defined (PM, HB-0668): no C++ enum exists; the C++ side only reads the stored value
    "ammo_type": "hb_world.items.ammo_type column (no C++ enum; the migration 0014 comment cites a game::ammo_type that is gone)",
    "mastery_id": "hb_world.masteries table (id -> internal_name), seeded by world migrations 0050/0053",
}
# Pages that must carry an ENUMS object with at least this many tables (a parser that silently finds fewer is a fault).
PAGE_ENUMS_MIN = {"item_forge": 15}
# Forge label (normalised) -> C++ name, where the difference is on purpose.
ALIASES = {
    "item_sub_type": {"retired": "retired_feet"},
    "faction_restriction": {"anyone": "traveler"},
}
IGNORE_CODES = {"profession_id": {None}}  # null = the item belongs to no profession
NON_ENUM_CONSTS = {"APPEARANCE_COLORS", "USAGES"}
EXPR_CHARS = re.compile(r"^[0-9a-fA-FxX\s+\-|&<>()~*]+$")


def ascii_text(text):
    return str(text).encode("ascii", "replace").decode("ascii")


def norm(label):
    label = re.sub(r"\(.*?\)", "", str(label)).strip().lower()
    return re.sub(r"[^a-z0-9]+", "_", label).strip("_")


def read(path):
    with open(path, "r", encoding="utf-8", errors="replace") as fh:
        return fh.read()


# --- C++ side -------------------------------------------------------------------------------------------

def strip_cpp_comments(text):
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def eval_enum_expr(expr, known):
    """The integer an enum initialiser names, or None when it is not a plain constant expression."""
    expr = re.sub(r"(\b0[xX][0-9a-fA-F]+|\b\d+)[uUlL]+\b", r"\1", expr)
    unknown = []

    def sub(m):
        word = m.group(0)
        if word in known:
            return str(known[word])
        unknown.append(word)
        return word

    expr = re.sub(r"(?<![\w])[A-Za-z_]\w*", lambda m: m.group(0) if re.fullmatch(r"0[xX][0-9a-fA-F]+", m.group(0)) else sub(m), expr)
    if unknown or not EXPR_CHARS.match(expr):
        return None
    try:
        return int(eval(expr, {"__builtins__": {}}, {}))  # only digits and operators survive the check above
    except Exception:
        return None


def parse_cpp_enum(text, name):
    """({code: name}, [problem]) for `enum class <name>`; every entry is parsed or reported."""
    for head in ENUM_HEAD.finditer(text):
        if head.group(1) != name:
            continue
        end = text.index("}", head.end())
        body = strip_cpp_comments(text[head.end():end])
        entries, problems, known, nxt = {}, [], {}, 0
        for part in body.split(","):
            part = part.strip()
            if not part:
                continue
            m = re.fullmatch(r"([A-Za-z_]\w*)(?:\s*=\s*(.+))?", part, re.S)
            value = None
            if m:
                value = nxt if m.group(2) is None else eval_enum_expr(m.group(2).strip(), known)
            if not m or value is None:
                problems.append("enum %s: cannot parse entry '%s'" % (name, " ".join(part.split())))
                continue
            entries[value] = m.group(1)
            known[m.group(1)] = value
            nxt = value + 1
        lines = len(ENTRY_LINE.findall(body))
        if lines != len(entries) + len(problems):
            problems.append("enum %s: %d entry lines but %d entries parsed" % (name, lines, len(entries) + len(problems)))
        return entries, problems
    raise ValueError("enum %s not found" % name)


def parse_profession_ids(text):
    out = {}
    for kind, raw in CONST_ID.findall(text):
        out[int(re.sub(r"[uUlL]+$", "", raw), 0)] = kind
    return out, ([] if out else ["no profession_*_id constants found"])


def cpp_enum(root, source, name):
    text = read(os.path.join(root, *GAME_DIR, source))
    if name == PROFESSION_ENUM:
        return parse_profession_ids(text)
    try:
        return parse_cpp_enum(text, name)
    except ValueError as exc:
        raise ValueError("%s in %s" % (exc, source))


# --- Forge side -----------------------------------------------------------------------------------------

def skip_ws(text, i):
    """Past whitespace and JS comments."""
    while i < len(text):
        if text[i].isspace():
            i += 1
        elif text.startswith("//", i):
            nl = text.find("\n", i)
            i = len(text) if nl < 0 else nl
        elif text.startswith("/*", i):
            close = text.find("*/", i)
            i = len(text) if close < 0 else close + 2
        else:
            break
    return i


def read_string(text, i):
    """(value, index after) for the JS string starting at text[i], either quote style."""
    quote, i, out = text[i], i + 1, ""
    while i < len(text) and text[i] != quote:
        if text[i] == "\\" and i + 1 < len(text):
            i += 1
        out += text[i]
        i += 1
    return out, i + 1


def read_balanced(text, i):
    """(text between the brackets, index after) for the [..] starting at text[i]; strings are opaque."""
    depth, start = 0, i
    while i < len(text):
        ch = text[i]
        if ch in "\"'":
            _, i = read_string(text, i)
            continue
        if ch == "[":
            depth += 1
        elif ch == "]":
            depth -= 1
            if depth == 0:
                return text[start + 1:i], i + 1
        i += 1
    raise ValueError("unbalanced [ in Forge table")


def split_top(body):
    """The text of each top-level [..] inside a JS array body."""
    rows, i = [], 0
    while i < len(body):
        if body[i] == "[":
            inner, i = read_balanced(body, i)
            rows.append(inner)
        elif body[i] in "\"'":
            _, i = read_string(body, i)
        else:
            i += 1
    return rows


def parse_rows(rows):
    out = []
    for r in rows:
        code_s, _, rest = r.partition(",")
        code_s = code_s.strip()
        code = None if code_s == "null" else int(code_s)
        rest = rest.lstrip()
        label = read_string(rest, 0)[0] if rest[:1] in ("\"", "'") else ""
        out.append((code, label))
    return out


def forge_tables(page_text):
    """{table: [(code, label)]} from the ENUMS object, or None when the page has no ENUMS block."""
    m = re.search(r"\bENUMS\s*=\s*\{", page_text)
    if not m:
        return None
    tables, i = {}, m.end()
    while True:
        i = skip_ws(page_text, i)
        if i >= len(page_text) or page_text[i] == "}":
            return tables
        if page_text[i] in "\"'":
            key, i = read_string(page_text, i)
        else:
            km = re.compile(r"[\w.$]+").match(page_text, i)
            if not km:
                raise ValueError("cannot read an ENUMS key near: %s" % page_text[i:i + 30].replace("\n", " "))
            key, i = km.group(0), km.end()
        i = skip_ws(page_text, i)
        if page_text[i] != ":":
            raise ValueError("ENUMS key %s has no colon" % key)
        i = skip_ws(page_text, i + 1)
        if page_text[i] != "[":
            raise ValueError("ENUMS key %s is not an array" % key)
        body, i = read_balanced(page_text, i)
        tables[key] = parse_rows(split_top(body))
        i = skip_ws(page_text, i)
        if i < len(page_text) and page_text[i] == ",":
            i += 1


def forge_const(page_text, name):
    m = re.search(r"\bconst\s+%s\s*=\s*\[" % name, page_text)
    if not m:
        return None
    body, _ = read_balanced(page_text, m.end() - 1)
    return parse_rows(split_top(body))


# --- comparison -----------------------------------------------------------------------------------------

def compare(page, table, rows, cpp, mode, findings):
    where = "%s %s" % (page, table)
    aliases = ALIASES.get(table, {})
    ignore = IGNORE_CODES.get(table, set())
    forge = {}
    for code, label in rows:
        if code not in ignore:
            forge[code] = aliases.get(norm(label), norm(label))
    for code, name in sorted(cpp.items()):
        if code not in forge and mode == "full":
            findings.append("MISSING IN FORGE   %s: %d (%s) is in C++ and not in the Forge" % (where, code, name))
    for code, name in sorted(forge.items(), key=lambda kv: (kv[0] is None, kv[0] or 0)):
        if code not in cpp:
            findings.append("MISSING IN C++     %s: %s (%s) is in the Forge and not in C++" % (where, code, name))
        elif cpp[code] != name:
            findings.append("NAME MISMATCH      %s: %d is '%s' in C++ and '%s' in the Forge" % (where, code, cpp[code], name))


def compare_mapped(root, page, table, rows, mapping, findings):
    source, name, mode = mapping
    cpp, problems = cpp_enum(root, source, name)
    findings.extend("C++ PARSE          %s %s: %s" % (page, table, p) for p in problems)
    compare(page, table, rows, cpp, mode, findings)


def check_forge(root, findings):
    base = os.path.join(root, *FORGE_DIR)
    checked, used_tables, used_consts = 0, set(), set()
    for page in sorted(os.listdir(base)):
        path = os.path.join(base, page, "index.html")
        if not os.path.isfile(path):
            continue
        text = read(path)
        tables = forge_tables(text)
        if tables is None and page in PAGE_ENUMS_MIN:
            findings.append("PARSE              %s: no ENUMS block found" % page)
        tables = tables or {}
        if page in PAGE_ENUMS_MIN and 0 < len(tables) < PAGE_ENUMS_MIN[page]:
            findings.append("PARSE              %s: only %d ENUMS tables found, expected at least %d"
                            % (page, len(tables), PAGE_ENUMS_MIN[page]))
        for table, rows in tables.items():
            if table in NOT_AN_ENUM:
                continue
            if table not in TABLE_MAP:
                findings.append("UNMAPPED           %s %s: Forge enum table has no C++ enum mapped (%d rows)"
                                % (page, table, len(rows)))
                continue
            used_tables.add(table)
            compare_mapped(root, page, table, rows, TABLE_MAP[table], findings)
            checked += 1
        for (cpage, const), mapping in CONST_MAP.items():
            if cpage != page:
                continue
            rows = forge_const(text, const)
            if rows is None:
                findings.append("PARSE              %s %s: constant not found" % (page, const))
                continue
            used_consts.add((page, const))
            compare_mapped(root, page, const, rows, mapping, findings)
            checked += 1
        for cm in re.finditer(r"\bconst\s+([A-Z_]+)\s*=\s*\[\s*\[\s*(?:null|\d+)\s*,\s*[\"']", text):
            if (page, cm.group(1)) not in CONST_MAP and cm.group(1) not in NON_ENUM_CONSTS:
                findings.append("UNMAPPED           %s %s: pair-list constant has no C++ enum mapped"
                                % (page, cm.group(1)))
    for table in sorted(set(TABLE_MAP) - used_tables):
        findings.append("UNUSED MAP         TABLE_MAP entry '%s' matched no Forge page" % table)
    for page, const in sorted(set(CONST_MAP) - used_consts):
        findings.append("UNUSED MAP         CONST_MAP entry %s %s matched no Forge page" % (page, const))
    return checked


# --- kit ------------------------------------------------------------------------------------------------

def fixture_facts(root):
    sql = re.sub(r"--[^\n]*", "", read(os.path.join(root, *FIXTURE)))
    m = re.search(r"INSERT INTO kit_items\s*\([^)]*\)\s*VALUES(.*?);", sql, re.S)
    rows = re.findall(r"\(\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*,[^)]*?,\s*(NULL|\d+)\s*\)", m.group(1))
    m2 = re.search(r"INSERT INTO kit_spells\s*\([^)]*\)\s*VALUES(.*?);", sql, re.S)
    facts = {
        "items": len(rows),
        "equipped": sum(1 for r in rows if r[3] == "1"),
        "null_durability": sum(1 for r in rows if r[4] == "NULL"),
        "spells": len(re.findall(r"\(\s*'[^']*'\s*\)", m2.group(1))),
    }
    block = re.search(r"UPDATE\s+characters\s+SET(.*?)WHERE", sql, re.S).group(1)
    for key, col in (("level", "level"), ("intelligence", "intelligence"), ("unspent", "unspent_stat_points"),
                     ("hunger", "hunger"), ("cur_hp", "cur_hp")):
        v = re.search(r"\b%s\s*=\s*(\d+)" % col, block)
        facts[key] = int(v.group(1)) if v else None
    return facts


def check_kit(root, findings):
    tree = ast.parse(read(os.path.join(root, *TEST_ACCOUNTS)))
    expected = None
    for node in tree.body:
        if isinstance(node, ast.Assign) and any(getattr(t, "id", "") == "kit_expected" for t in node.targets):
            expected = ast.literal_eval(node.value)
    if expected is None:
        findings.append("UNMAPPED           test_accounts.py: kit_expected not found")
        return 0
    facts = fixture_facts(root)
    for key, want in sorted(expected.items()):
        got = facts.get(key)
        if got is None:
            findings.append("UNMAPPED           kit_expected[%s]=%s has no fixture reading" % (key, want))
        elif got != want:
            findings.append("KIT DRIFT          kit_expected[%s] is %s, the fixture sets %s" % (key, want, got))
    return len(expected)


# --- self test ------------------------------------------------------------------------------------------

def self_test():
    """Feed doctored input to every parser; each planted fault must be reported. Returns 0 when all of them fire."""
    results = []

    def expect(label, ok):
        results.append(ok)
        print("self-test %-44s %s" % (label, "ok" if ok else "FAILED"))

    cpp = {0: "none", 1: "dagger", 2: "shield"}
    for want, rows in (("MISSING IN FORGE", [(0, "none"), (1, "dagger")]),
                       ("MISSING IN C++", [(0, "none"), (1, "dagger"), (2, "shield"), (3, "extra")]),
                       ("NAME MISMATCH", [(0, "none"), (1, "dagger"), (2, "buckler")])):
        found = []
        compare("t", "t", rows, cpp, "full", found)
        expect("compare: " + want, any(f.startswith(want) for f in found))
    found = []
    compare("t", "t", [(0, "none"), (1, "Dagger"), (2, "shield")], cpp, "full", found)
    expect("compare: clean table stays clean", not found)

    page = ("const ENUMS = {\n  // note\n  a :\n [ [0,'none'] ,\n[1, 'it\\'s [x]', 'note']\n ],\n"
            "  'b.c': [[0, \"z\"]], \"d\"\n : [[null, \"none\"], [2, \"two\"]]\n};\nconst Z = 1;")
    tables = forge_tables(page)
    expect("forge_tables: spacing, quotes, line breaks", tables is not None and sorted(tables) == ["a", "b.c", "d"]
           and tables["a"][1] == (1, "it's [x]") and tables["d"][0] == (None, "none"))
    expect("forge_tables: no ENUMS block reported", forge_tables("const X = {};") is None)
    try:
        forge_tables("const ENUMS = { a: 5 };")
        expect("forge_tables: malformed table raises", False)
    except ValueError:
        expect("forge_tables: malformed table raises", True)
    expect("split_top: ] inside a string", split_top("[0,'a]b'], [1,\"c[\"]") == ["0,'a]b'", "1,\"c[\""])
    expect("forge_const: single-quote constant", forge_const("const P = [[1, 'mining']];", "P") == [(1, "mining")])

    src = ("enum class e : std::uint8_t\n{\n  a = 0, // c\n  b,\n  c = 0x10,\n  d = c | 0x2,\n  f = 1 << 5 /* x */,\n  g\n};")
    entries, problems = parse_cpp_enum(src, "e")
    expect("cpp: no trailing comma, implicit, hex, expr",
           not problems and entries == {0: "a", 1: "b", 16: "c", 18: "d", 32: "f", 33: "g"})
    entries, problems = parse_cpp_enum("enum class e { a = 0, b = foo(1), };", "e")
    expect("cpp: unparseable entry reported", any("cannot parse" in p for p in problems))
    entries, problems = parse_cpp_enum("enum class e { a = 0,\n b = 1 };", "e")
    expect("cpp: entry count equals entry lines", not problems and len(entries) == 2)
    expect("cpp: missing enum raises", _raises(lambda: parse_cpp_enum("enum class x { a };", "e")))
    ids, problems = parse_profession_ids("inline constexpr int profession_mining_id = 1;\n"
                                         "constexpr std::uint32_t profession_cooking_id = 0x2u;")
    expect("cpp: CONST_ID other integer types", ids == {1: "mining", 2: "cooking"} and not problems)
    return 0 if all(results) else 1


def _raises(fn):
    try:
        fn()
    except ValueError:
        return True
    return False


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", default=os.environ.get("CLAUDE_PROJECT_DIR")
                        or os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))))
    parser.add_argument("--self-test", action="store_true", help="plant faults and prove the checker reports them")
    args = parser.parse_args()
    try:
        if args.self_test:
            return self_test()
        root = os.path.abspath(args.root)
        findings = []
        tables = check_forge(root, findings)
        kit = check_kit(root, findings)
    except Exception as exc:  # a crash must never look like drift
        print(ascii_text("check_tool_drift: cannot run (%s: %s)" % (type(exc).__name__, exc)))
        return 2
    for line in findings:
        print(ascii_text(line))
    print("check_tool_drift: %d Forge tables, %d kit values checked, %d drift finding(s)" % (tables, kit, len(findings)))
    return 1 if findings else 0


if __name__ == "__main__":
    sys.exit(main())
