"""check_server_lang_keys.py - HB-0669: the server-delivered half of "no raw keys".

check_lang_keys.py covers the client's lang.json. This covers the keys the client asks the localization cache for
('<namespace>.<entity>.<field>', src/shared/game/localization.h): each must have a row in the `localization` table
as the world data migrations leave it (the newest `-- baseline` file, then every later migration).

Families checked (entity names come from the same migrations' INSERTs):
  profession.<internal_name>.name/.description   (content_cache.cpp profession_name / profession_description)
  effect.<kind>.description         one per item_effect kind (item_effect_key in src/shared/game/item.h)
  gameobject.<id>.name              each gameobject_id a places_gameobject item_effects row names
  item.<item_name>.name             every item; item.set.<set_name>.name every item set
  spell.<spell_name>.name/.description, status_effect.<n>.name/.description, creature.<n>.name,
  map.<n>.name, archetype.<n>.name, mastery.<n>.name/.description, mastery_bonus.<bonus_kind>.label,
  dialogue.<greeting|talk node>.body, dialogue.<talk choice>.label
Optional by design (the client has a fallback): item description, creature role.
Not checkable: a key built from run-time text that no table lists.

Reported per run: rows parsed per watched table, rows skipped (wrong length, column-less or SELECT inserts), and any
UPDATE / DELETE / RENAME / ALTER after the baseline on a watched table (seen, not replayed; only
DELETE FROM localization WHERE key = '...' is replayed).

Exit 0 = every key has a row, 1 = a key is missing, 2 = the check could not run (a crash, or a watched table parsed
to 0 rows). --self-test plants faults and proves the checker catches them.

    python src/tools/scripts/check_server_lang_keys.py [--root <repo>] [--self-test]
"""
import argparse
import os
import re
import sys

DATA_REL = ("stage", "server", "db", "world", "data")
ITEM_H_REL = ("src", "shared", "game", "item.h")
# the runner's test (verify_servers.ps1): a leading comment line that is exactly "-- baseline"
BASELINE_MARK = re.compile(r"^--\s*baseline\s*$", re.M)
INSERT_ANY = re.compile(r"INSERT\s+(?:IGNORE\s+)?INTO\s+`(\w+)`", re.I)
INSERT_HEAD = re.compile(r"INSERT\s+(?:IGNORE\s+)?INTO\s+`(\w+)`\s*\(([^)]*)\)\s*VALUES", re.I)
DELETE_LOC = re.compile(r"DELETE\s+FROM\s+`localization`\s+WHERE\s+`key`\s*=\s*'([^']*)'", re.I)
MUTATION = re.compile(r"^(UPDATE|DELETE\s+FROM)\s+`?(\w+)`?|^(RENAME\s+TABLE|ALTER\s+TABLE)\s+`?(\w+)`?",
                      re.I | re.M)
PLACE_KIND_NAME = "places_gameobject"
WATCHED = ("items", "item_sets", "item_set_definitions", "spells", "status_effects", "creatures", "maps", "archetypes",
           "masteries", "mastery_rank_bonuses", "professions", "npc_greetings", "npc_talk_nodes", "npc_talk_choices",
           "item_effects", "localization")


UPDATE_STMT = re.compile(r"^UPDATE\s+`(\w+)`\s+SET\s+(.*?)\s+WHERE\s+(.*?);", re.I | re.M | re.S)
DELETE_STMT = re.compile(r"^DELETE\s+FROM\s+`(\w+)`\s+WHERE\s+(.*?);", re.I | re.M | re.S)
LITERAL = r"'(?:[^'\\]|\\.|'')*'|-?\d+(?:\.\d+)?|NULL"
COND = re.compile(r"`(\w+)`\s*(?:=\s*(%s)|IN\s*\(((?:\s*(?:%s)\s*,?)+)\)|BETWEEN\s*(-?\d+)\s+AND\s+(-?\d+))"
                  % (LITERAL, LITERAL), re.I)
ASSIGN = re.compile(r"\s*`(\w+)`\s*=\s*(%s)\s*(?:,|$)" % LITERAL, re.I)


def literal(tok):
    tok = tok.strip()
    if tok.upper() == "NULL":
        return None
    if tok.startswith("'"):
        return tok[1:-1].replace("''", "'")
    return float(tok) if "." in tok else int(tok)


def where_matcher(where):
    """Row predicate for a WHERE of col = lit / IN (...) / BETWEEN a AND b joined by AND; None for any other shape."""
    conds = []
    rest = where
    for m in COND.finditer(where):
        rest = rest.replace(m.group(0), "", 1)
        if m.group(4) is not None:
            conds.append((m.group(1), lambda v, lo=int(m.group(4)), hi=int(m.group(5)): v is not None and lo <= v <= hi))
        elif m.group(3) is not None:
            vals = [literal(t) for t in re.findall(LITERAL, m.group(3), re.I)]
            conds.append((m.group(1), lambda v, vals=vals: v in vals))
        else:
            val = literal(m.group(2))
            conds.append((m.group(1), lambda v, val=val: v == val))
    if not conds or re.sub(r"(?i)\bAND\b|\s", "", rest):
        return None
    return lambda row: all(col in row and test(row[col]) for col, test in conds)


def replay_row_statement(kind, m, tables):
    """Apply a simple UPDATE or DELETE to the collected rows; False if the shape is not understood."""
    table = m.group(1)
    assigns = {}
    if kind == "upd":
        sets = m.group(2)
        pos = 0
        while pos < len(sets):
            a = ASSIGN.match(sets, pos)
            if a is None:
                return False
            assigns[a.group(1)] = literal(a.group(2))
            pos = a.end()
        test = where_matcher(m.group(3))
    else:
        test = where_matcher(m.group(2))
    if test is None:
        return False
    if kind == "upd":
        for row in tables[table]:
            if test(row):
                row.update(assigns)
    else:
        tables[table][:] = [row for row in tables[table] if not test(row)]
    return True


def ascii_safe(text):
    return str(text).encode("ascii", "backslashreplace").decode("ascii")


def parse_values(text, pos):
    """Rows of a VALUES list starting at pos; returns (rows, end). Values: str, int/float, or None for NULL."""
    rows = []
    n = len(text)
    while True:
        while pos < n and text[pos] in " \t\r\n":
            pos += 1
        if pos >= n or text[pos] != "(":
            return rows, pos
        pos += 1
        row = []
        while True:
            while pos < n and text[pos] in " \t\r\n":
                pos += 1
            if text[pos] == "'":
                pos += 1
                buf = []
                while True:
                    c = text[pos]
                    if c == "\\":
                        buf.append(text[pos + 1])
                        pos += 2
                    elif c == "'":
                        if text[pos + 1:pos + 2] == "'":
                            buf.append("'")
                            pos += 2
                        else:
                            pos += 1
                            break
                    else:
                        buf.append(c)
                        pos += 1
                row.append("".join(buf))
            else:
                start = pos
                while text[pos] not in ",)":
                    pos += 1
                tok = text[start:pos].strip()
                if tok.upper() == "NULL":
                    row.append(None)
                else:
                    try:
                        row.append(int(tok))
                    except ValueError:
                        try:
                            row.append(float(tok))
                        except ValueError:
                            row.append(tok)  # an expression; kept raw
            while text[pos] in " \t\r\n":
                pos += 1
            if text[pos] == ",":
                pos += 1
                continue
            pos += 1  # the closing paren
            break
        rows.append(row)
        while pos < n and text[pos] in " \t\r\n":
            pos += 1
        if pos < n and text[pos] == ",":
            pos += 1
            continue
        return rows, pos


def leading_comments(text):
    out = []
    for line in text.split("\n"):
        if line.strip() and not line.lstrip().startswith("--"):
            break
        out.append(line)
    return "\n".join(out)


def load_files(root):
    base = os.path.join(root, *DATA_REL)
    files = []
    for name in sorted(f for f in os.listdir(base) if f.endswith(".sql")):
        with open(os.path.join(base, name), "r", encoding="utf-8", errors="replace") as fh:
            files.append((name, fh.read()))
    return files


def read_world(files):
    """(baseline name, tables, loc_keys, skipped, notes) from [(name, text)] sorted by name."""
    first = 0
    for i, (_name, text) in enumerate(files):
        if BASELINE_MARK.search(leading_comments(text)):
            first = i
    tables = {t: [] for t in WATCHED}
    skipped = {t: {} for t in WATCHED}
    notes = []
    loc_keys = set()

    def skip(table, why):
        skipped[table][why] = skipped[table].get(why, 0) + 1

    for name, text in files[first:]:
        events = []
        for m in INSERT_ANY.finditer(text):
            if m.group(1) in WATCHED:
                head = INSERT_HEAD.match(text, m.start())
                if head is None:
                    skip(m.group(1), "column-less or SELECT insert")
                else:
                    events.append((m.start(), "ins", head))
        for m in DELETE_LOC.finditer(text):
            events.append((m.start(), "del", m))
        for m in UPDATE_STMT.finditer(text):
            if m.group(1) in WATCHED:
                events.append((m.start(), "upd", m))
        for m in DELETE_STMT.finditer(text):
            if m.group(1) in WATCHED and m.group(1) != "localization":
                events.append((m.start(), "rowdel", m))
        handled = {pos for pos, _k, _m in events}
        if name != files[first][0]:
            for m in MUTATION.finditer(text):
                table = m.group(2) or m.group(4)
                if table in WATCHED and m.start() not in handled:
                    verb = " ".join((m.group(1) or m.group(3)).split()).upper()
                    notes.append("%s: %s on %s seen, not replayed (unhandled shape)" % (name, verb, table))
        for _pos, kind, m in sorted(events, key=lambda e: e[0]):
            if kind == "del":
                loc_keys.discard(m.group(1))
                continue
            if kind in ("upd", "rowdel"):
                if name != files[first][0] and not replay_row_statement(kind, m, tables):
                    notes.append("%s: %s on %s seen, not replayed (unhandled shape)" % (name, kind, m.group(1)))
                continue
            table = m.group(1)
            cols = [c.strip().strip("`") for c in m.group(2).split(",")]
            rows, _end = parse_values(text, m.end())
            for row in rows:
                if len(row) != len(cols):
                    skip(table, "row length %d != %d columns" % (len(row), len(cols)))
                    continue
                rec = dict(zip(cols, row))
                if table == "localization":
                    if rec.get("locale") == "enUS":
                        loc_keys.add(rec["key"])
                else:
                    tables[table].append(rec)
    return files[first][0], tables, loc_keys, skipped, notes


def effect_kinds(item_h_text):
    """[(kind_number, key)] from the item_effect enum and item_effect_key()."""
    enum = re.search(r"enum class item_effect\b[^{]*\{(.*?)\};", item_h_text, re.S).group(1)
    numbers = {m.group(1): int(m.group(2)) for m in re.finditer(r"^\s*(\w+)\s*=\s*(\d+)", enum, re.M)}
    func = re.search(r"item_effect_key\(item_effect kind\)\s*\{(.*?)\n\t\}", item_h_text, re.S).group(1)
    kinds = [(numbers[m.group(1)], m.group(2))
             for m in re.finditer(r"case item_effect::(\w+):\s*return\s+\"(\w+)\";", func)]
    if not kinds:
        raise ValueError("no item_effect kinds parsed from item.h")
    return kinds


def expected(effects, tables):
    """[(key, why)] every key the client can request."""
    want = []

    def add(ns, entity, field, why):
        want.append(("%s.%s.%s" % (ns, entity, field), why))

    for number, key in effects:
        add("effect", key, "description", "item_effect kind %d" % number)
    place_kind = {key: number for number, key in effects}.get(PLACE_KIND_NAME)
    for row in tables["item_effects"]:
        if place_kind is not None and row.get("kind") == place_kind and row.get("gameobject_id") is not None:
            add("gameobject", row["gameobject_id"], "name", "item_effects '%s' places it" % row.get("effect_name"))
    for row in tables["professions"]:
        for field in ("name", "description"):
            add("profession", row["internal_name"], field, "professions id %s" % row.get("id"))
    for row in tables["items"]:
        add("item", row["item_name"], "name", "items id %s" % row.get("id"))
    for row in tables["item_set_definitions"]:
        add("item", "set." + row["set_name"], "name", "item set")
    for row in tables["spells"]:
        for field in ("name", "description"):
            add("spell", row["spell_name"], field, "spells id %s" % row.get("id"))
    for row in tables["status_effects"]:
        for field in ("name", "description"):
            add("status_effect", row["internal_name"], field, "status_effects id %s" % row.get("id"))
    for row in tables["creatures"]:
        add("creature", row["internal_name"], "name", "creatures id %s" % row.get("id"))
    for row in tables["maps"]:
        add("map", row["internal_name"], "name", "maps id %s" % row.get("id"))
    for row in tables["archetypes"]:
        add("archetype", row["internal_name"], "name", "archetypes id %s" % row.get("id"))
    for row in tables["masteries"]:
        if row.get("id", 0) < 0:
            continue  # not_applicable is never shown
        for field in ("name", "description"):
            add("mastery", row["internal_name"], field, "masteries id %s" % row.get("id"))
    for kind in sorted({r["bonus_kind"] for r in tables["mastery_rank_bonuses"]}):
        add("mastery_bonus", kind, "label", "mastery_rank_bonuses bonus_kind")
    for row in tables["npc_greetings"]:
        add("dialogue", row["internal_name"], "body", "npc_greetings id %s" % row.get("id"))
    for row in tables["npc_talk_nodes"]:
        add("dialogue", row["internal_name"], "body", "npc_talk_nodes id %s" % row.get("id"))
    for row in tables["npc_talk_choices"]:
        add("dialogue", row["internal_name"], "label", "npc_talk_choices id %s" % row.get("id"))
    return want


def run_check(files, effects):
    """(exit code, output lines) for the world data files and the item_effect (number, key) list."""
    out = []
    baseline, tables, loc_keys, skipped, notes = read_world(files)
    counts = {t: len(tables[t]) for t in WATCHED}
    counts["localization"] = len(loc_keys)
    out.append("baseline %s; rows parsed per table:" % baseline)
    empty = []
    for table in WATCHED:
        extra = "".join("; skipped %d (%s)" % (n, why) for why, n in sorted(skipped[table].items()))
        out.append("  %s: %d%s" % (table, counts[table], extra))
        if counts[table] == 0:
            empty.append(table)
    for note in notes:
        out.append("NOTE %s" % note)
    if empty:
        out.append("check_server_lang_keys: cannot run (watched table(s) parsed to 0 rows: %s)" % ", ".join(empty))
        return 2, out
    seen = set()
    missing = []
    for key, why in expected(effects, tables):
        if key not in seen:
            seen.add(key)
            if key not in loc_keys:
                missing.append((key, why))
    for key, why in missing:
        out.append("MISSING %s (%s)" % (key, why))
    skipped_total = sum(sum(v.values()) for v in skipped.values())
    out.append("check_server_lang_keys: %d localization rows, %d keys checked, %d missing, %d rows skipped"
               % (len(loc_keys), len(seen), len(missing), skipped_total))
    return (1 if missing else 0), out


def self_test():
    item_h = ("enum class item_effect : int\n{\n none = 0,\n heal = 1,\n};\n"
              "item_effect_key(item_effect kind)\n{\n\tswitch (kind)\n\t{\n\tcase item_effect::heal:\n"
              "\t\treturn \"heal\";\n\t}\n\t}\n")
    effects = effect_kinds(item_h)
    results = []

    def world(**overrides):
        """One baseline file; every table has a row, localization states the full key set unless overridden."""
        body = {t: "INSERT INTO `%s` (`id`, `internal_name`) VALUES\n\t(9, 'zz');\n" % t for t in WATCHED}
        body["items"] = "INSERT INTO `items` (`id`, `item_name`) VALUES\n\t(1, 'dagger');\n"
        body["item_set_definitions"] = "INSERT INTO `item_set_definitions` (`id`, `set_name`) VALUES\n\t(1, 'zz');\n"
        body["spells"] = "INSERT INTO `spells` (`id`, `spell_name`) VALUES\n\t(1, 'zz');\n"
        body["mastery_rank_bonuses"] = "INSERT INTO `mastery_rank_bonuses` (`mastery_id`, `bonus_kind`) VALUES\n\t(1, 7);\n"
        body["npc_greetings"] = "INSERT INTO `npc_greetings` (`id`, `internal_name`) VALUES\n\t(9, 'zz');\n"
        body["npc_talk_choices"] = "INSERT INTO `npc_talk_choices` (`id`, `internal_name`) VALUES\n\t(9, 'zz');\n"
        keys = ["effect.heal.description", "item.dagger.name", "item.set.zz.name", "spell.zz.name", "spell.zz.description",
                "status_effect.zz.name", "status_effect.zz.description", "creature.zz.name", "map.zz.name",
                "archetype.zz.name", "mastery.zz.name", "mastery.zz.description", "mastery_bonus.7.label",
                "profession.zz.name", "profession.zz.description", "dialogue.zz.body", "dialogue.zz.label"]
        body["localization"] = ("INSERT INTO `localization` (`key`, `locale`, `text`) VALUES\n"
                                + ",\n".join("\t('%s', 'enUS', 'x')" % k for k in keys) + ";\n")
        body.update(overrides)
        return [("0001_base.sql", "-- release: 0.0.1\n-- baseline\n" + "".join(body.values()))]

    def expect(label, got_code, lines, want_code, want_text):
        ok = got_code == want_code and any(want_text in ln for ln in lines)
        results.append(ok)
        print("%s: %s (exit %d, wanted %d)" % ("PASS" if ok else "FAIL", label, got_code, want_code))

    code, lines = run_check(world(), effects)
    expect("complete data passes", code, lines, 0, "0 missing")
    planted = "INSERT INTO `items` (`id`, `item_name`) VALUES\n\t(1, 'dagger'),\n\t(2, 'ghost_blade');\n"
    code, lines = run_check(world(items=planted), effects)
    expect("planted missing key is reported", code, lines, 1, "MISSING item.ghost_blade.name")
    code, lines = run_check(world(professions="INSERT INTO `professions` (`id`, `internal_name`) VALUES\n\t(9, 'smith');\n"),
                            effects)
    expect("profession family is checked", code, lines, 1, "MISSING profession.smith.name")
    malformed = "INSERT INTO `items` (`id`, `item_name`) VALUES\n\t(1, 'dagger', 5),\n\t(2, 'dagger');\n"
    code, lines = run_check(world(items=malformed), effects)
    expect("malformed row is counted as skipped", code, lines, 0, "skipped 1 (row length 3 != 2 columns)")
    code, lines = run_check(world(maps=""), effects)
    expect("zero-row table fails with 2", code, lines, 2, "parsed to 0 rows")
    code, lines = run_check(world(maps="INSERT INTO `maps` SELECT 1, 'a';\n"), effects)
    expect("SELECT insert is reported and fails as empty", code, lines, 2, "column-less or SELECT insert")
    later = world() + [("0002_rename.sql", "UPDATE `items` SET `item_name` = 'cooked_dagger' WHERE `id` = 1;\n")]
    code, lines = run_check(later, effects)
    expect("rename: the new name needs a key", code, lines, 1, "MISSING item.cooked_dagger.name")
    later = world(items=planted) + [("0002_del.sql", "DELETE FROM `items` WHERE `id` = 2 AND `item_name` = 'ghost_blade';\n")]
    code, lines = run_check(later, effects)
    expect("delete drops the retired item", code, lines, 0, "0 missing")
    later = world() + [("0002_odd.sql", "UPDATE `items` SET `item_name` = `id` WHERE `id` = 1;\n")]
    code, lines = run_check(later, effects)
    expect("unknown UPDATE shape is reported", code, lines, 0, "unhandled shape")
    loose = [("0001_old.sql", "-- baseline\n"), ("0002_x.sql", "-- baseline + every file up to this one\nSELECT 1;\n")]
    ok = read_world(loose)[0] == "0001_old.sql"
    results.append(ok)
    print("%s: a loose '-- baseline + ...' line is not a baseline" % ("PASS" if ok else "FAIL"))
    ok = ascii_safe("caf\xe9") == "caf\\xe9"
    results.append(ok)
    print("%s: output text is sanitized to ASCII" % ("PASS" if ok else "FAIL"))
    return 0 if all(results) else 1


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", default=os.environ.get("CLAUDE_PROJECT_DIR")
                        or os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))))
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    try:
        if args.self_test:
            return self_test()
        root = os.path.abspath(args.root)
        with open(os.path.join(root, *ITEM_H_REL), "r", encoding="utf-8") as fh:
            effects = effect_kinds(fh.read())
        code, lines = run_check(load_files(root), effects)
    except Exception as exc:  # a crash must never read as "missing"
        print(ascii_safe("check_server_lang_keys: cannot run (%s: %s)" % (type(exc).__name__, exc)))
        return 2
    for line in lines:
        print(ascii_safe(line))
    return code


if __name__ == "__main__":
    sys.exit(main())
