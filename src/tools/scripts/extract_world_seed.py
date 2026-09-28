"""extract_world_seed.py - regenerate world.db's seed data migration from a live world.db.

world.db is the one database of the three that ships CONTENT: creatures, spells, maps, items, the
dialogue tree, the localization strings. gamedata.db is runtime state the world regenerates and
player.db is user data, and neither is ever seeded. The SCHEMA is code now (src/shared/db/models/),
so the only thing left for a migration to carry is the rows - and this writes them.

WHY A SCRIPT RATHER THAN A HAND-WRITTEN FILE. There are fifty thousand of them. The seed is a
DERIVED artifact of whatever the live world currently holds, so the way to change it is to change
the live database and re-extract, not to hand-edit an INSERT.

    python src/tools/scripts/extract_world_seed.py --out stage/server/db/world/data/NNNN_<name>.sql
    python src/tools/scripts/extract_world_seed.py --out <that same file> --replace
    python src/tools/scripts/extract_world_seed.py --hash
    python src/tools/scripts/extract_world_seed.py --db <path> --out <path> --release 0.2.0-alpha

THE OUTPUT IS A BASELINE (stage/server/db/world/data/README.md). It carries a `-- baseline` header
line and is written DELETE-FIRST: every content table is emptied, children first, and then refilled,
parents first. So it states the whole of world.db's content, rows that were removed included, and
database::open runs only the newest baseline and whatever follows it - the older seeds stay on
disk as history and are never replayed.

APPEND-ONLY STILL APPLIES, AND IT BITES HERE. A migration that has run anywhere is frozen: schemata
records a checksum of its statements and refuses one whose bytes have changed since, which is the
only enforcement the rule has. So re-extracting over a seed that has already been applied does not
quietly update anybody - it stops every database that ran it from opening. There is therefore NO
default output file, and this script REFUSES to overwrite an existing one unless told to:

  * --out <NNNN_*>  the file to write - the next unused number for a content refresh after the
                    previous seed has shipped.
  * --replace       overwrite --out. Correct ONLY while it has not been applied anywhere yet - which,
                    in practice, means while you are still iterating before the change is committed
                    (.claude/docs/team_workflow.md: tune on the live rows, write ONE migration at
                    the end).

  * --hash          write nothing; print the CONTENT HASH of --db and exit. The hash is taken after
                    the shape mapping below, over sorted column names, so an old-shape and a
                    new-shape database holding the same content hash the same - which is how to
                    confirm a live database has not changed since a seed was extracted from it (the
                    seed's header records the hash it was written from).

THE SHAPE MAPPING. A seed is written in the shape of the CURRENT model (world_model.cpp), and the
database it is extracted from may be older than that. Each table whose shape has moved has an
adapter below that maps an old-shape row into the new shape and passes a new-shape row through:

  * npc_offerings  ref_id -> talk_node_id (kind 1), shop_id (kind 2), spell_shop_id (kind 5). A
                   ref_id on any other kind has nowhere to go and stops the extraction.
  * status_effects display_id '' -> NULL (NULL is what unset means).

A SHAPE CHANGE TO A SEEDED TABLE therefore needs three things in one change set: the model, an
adapter here, and a new baseline extracted through it (README.md in the data directory).

FIVE PROPERTIES THE OUTPUT HAS TO HAVE, and each one is a bug if it lapses:

  * COMPLETE. Delete-first, so the file alone decides what the tables hold.
  * BATCHED. schemata refuses "A; B" in one statement string, but one INSERT with a few hundred
    VALUES tuples is one statement, so 50,794 gameobjects need not be 50,794 strings.
  * DETERMINISTIC. Every table is read ORDER BY its primary key, so re-extracting after a content
    change produces a diff you can read rather than a reshuffle.
  * FK-SAFE. Foreign keys are enforced while it runs, and an immediate key is checked at the end of
    each STATEMENT. So tables are emptied children first and filled parents first, and a table that
    references ITSELF (aspects) must fit in one INSERT statement, whatever order its rows are in -
    the script refuses one that does not.
  * CONSISTENT. The source is copied with SQLite's backup API into memory first and every table is
    read from that copy, so the seed is one moment of the database even if something writes to it
    while this runs.

READING THE DATABASE. Opened read-only through a file: URI so the -wal and -shm sidecars are
honoured. A copied FILE, or immutable=1, silently returns stale data (.claude/docs/environment.md
sect. 5); the backup API reads through the WAL like any other connection, which is why it is the
copy this script takes.

ENCODING. The file is written UTF-8 explicitly, because localization rows are prose and the seed is
DATA rather than source - the ASCII-only rule governs this script's console output, which is
plain ASCII, not the rows it copies.
"""

import argparse
import hashlib
import os
import re
import sqlite3
import sys

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
DEFAULT_DB = os.path.join(REPO, "bin", "server", "data", "world.db")

# Rows per INSERT statement. High enough that fifty thousand rows are a few hundred statements
# rather than fifty thousand, low enough that no single statement is megabytes of text and that
# SQLITE_MAX_COMPOUND_SELECT (500 by default, and the ceiling on a multi-row VALUES list) is not
# approached.
ROWS_PER_STATEMENT = 250

# PARENTS BEFORE CHILDREN - the fill order; the delete order is its reverse. Foreign keys are on, so
# a child row inserted before its parent is refused. This order is the topological one for
# world.db's keys; a new table goes after everything it references. Tables NOT listed here are
# extracted afterwards in name order, with a warning - that is how a table added to the schema and
# forgotten here shows up.
TABLE_ORDER = [
    "localization",
    "aspects",
    "archetype_presets",
    "item_effects",
    "items",
    "maps",
    "gameobjects",
    "map_spawn_points",
    "map_teleports",
    "creatures",
    "creature_spawns",
    "creature_spawn_members",
    "npc_greetings",
    "npc_talk_nodes",
    "npc_talk_choices",
    "shops",
    "shop_items",
    "status_effects",
    "status_effect_damage_modifiers",
    "spell_outcome_sets",
    "spells",
    "spell_aspects",
    "spell_outcomes",
    "spell_shops",
    # After all three of the tables its typed references point at: npc_talk_nodes, shops and
    # spell_shops.
    "npc_offerings",
    "spell_shop_spells",
]

# Bookkeeping about THIS DATABASE, never content: the migration history, and the cache of migration
# file bytes database::open last accepted. Seeding either into another database would claim
# migrations that never ran there.
EXCLUDED = {"schema_migrations", "data_migration_checksums", "sqlite_sequence"}

# The header line database::open recognises (src/shared/db/database.h, baseline_marker).
BASELINE_MARKER = "-- baseline"

# offering_kind (src/shared/game/dialogue.h) -> the typed column its reference moved to.
OFFERING_REFERENCE_COLUMNS = {
    1: "talk_node_id",
    2: "shop_id",
    5: "spell_shop_id",
}


def sql_release():
    """The SQL component's hand-assigned release, read from version.h rather than repeated here.

    A default baked in here goes stale the moment the user moves the number on a new version
    branch, and a migration would then declare a release that was never current.
    """
    header = os.path.join(REPO, "src", "shared", "util", "version.h")
    with open(header, encoding="utf-8") as handle:
        text = handle.read()
    match = re.search(
        r"release\s+sql_release\s*\{\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*,\s*"
        r"version_maturity::(\w+)\s*\}",
        text,
    )
    if not match:
        sys.exit("could not read sql_release from %s" % header)
    major, minor, patch, maturity = match.groups()
    suffix = "" if maturity == "stable" else "-" + maturity
    return "%s.%s.%s%s" % (major, minor, patch, suffix)


def read_only_uri(path):
    escaped = os.path.abspath(path).replace("\\", "/").replace("?", "%3f").replace("#", "%23")
    return "file:" + escaped + "?mode=ro"


def quote_identifier(name):
    return '"' + name.replace('"', '""') + '"'


def literal(value):
    if value is None:
        return "NULL"
    if isinstance(value, bool):
        return "1" if value else "0"
    if isinstance(value, int):
        return str(value)
    if isinstance(value, float):
        # repr round-trips a double exactly; a float column re-extracted must not drift.
        return repr(value)
    if isinstance(value, bytes):
        return "X'" + value.hex() + "'"
    return "'" + str(value).replace("'", "''") + "'"


def adapt_npc_offerings(table, columns, rows):
    if "ref_id" not in columns:
        return columns, rows
    if any(c in columns for c in OFFERING_REFERENCE_COLUMNS.values()):
        sys.exit("%s holds both ref_id and a typed reference column - half-migrated, refusing" % table)

    at = columns.index("ref_id")
    kind_at = columns.index("kind")
    typed = [OFFERING_REFERENCE_COLUMNS[k] for k in sorted(OFFERING_REFERENCE_COLUMNS)]
    new_columns = columns[:at] + typed + columns[at + 1:]
    new_rows = []
    for row in rows:
        kind = row[kind_at]
        ref_id = row[at]
        references = [None] * len(typed)
        if ref_id is not None:
            if kind not in OFFERING_REFERENCE_COLUMNS:
                sys.exit("%s row %r: kind %r carries ref_id %r and has no typed column to take it"
                         % (table, row[0], kind, ref_id))
            references[typed.index(OFFERING_REFERENCE_COLUMNS[kind])] = ref_id
        new_rows.append(tuple(row[:at]) + tuple(references) + tuple(row[at + 1:]))
    return new_columns, new_rows


def adapt_status_effects(table, columns, rows):
    if "display_id" not in columns:
        return columns, rows
    at = columns.index("display_id")
    new_rows = []
    for row in rows:
        if row[at] == "":
            row = tuple(row[:at]) + (None,) + tuple(row[at + 1:])
        new_rows.append(tuple(row))
    return columns, new_rows


# Old shape -> current model shape, per table. Each passes a row already in the new shape through
# unchanged, so the same code extracts from a database before and after its schema pass.
ADAPTERS = {
    "npc_offerings": adapt_npc_offerings,
    "status_effects": adapt_status_effects,
}


def primary_key_columns(connection, table):
    rows = connection.execute('PRAGMA table_info("%s")' % table).fetchall()
    keyed = [r for r in rows if r["pk"]]
    keyed.sort(key=lambda r: r["pk"])
    if keyed:
        return [r["name"] for r in keyed]
    return [r["name"] for r in rows]


def references_itself(connection, table):
    for key in connection.execute('PRAGMA foreign_key_list("%s")' % table).fetchall():
        if key["table"] == table:
            return True
    return False


def read_table(connection, table):
    """(columns, rows) in the current model's shape, ordered by primary key."""
    columns = [r["name"] for r in connection.execute('PRAGMA table_info("%s")' % table).fetchall()]
    keys = primary_key_columns(connection, table)
    order = ", ".join(quote_identifier(c) for c in keys)
    rows = connection.execute(
        'SELECT %s FROM "%s" ORDER BY %s'
        % (", ".join(quote_identifier(c) for c in columns), table, order)
    ).fetchall()
    rows = [tuple(r) for r in rows]
    adapter = ADAPTERS.get(table)
    if adapter:
        columns, rows = adapter(table, columns, rows)
    return columns, rows


def content_hash(tables):
    """sha256 over every table's rows, column names sorted, so column ORDER never moves it."""
    digest = hashlib.sha256()
    for table, columns, rows in tables:
        names = sorted(columns)
        positions = [columns.index(c) for c in names]
        digest.update(("T|%s|%s\n" % (table, ",".join(names))).encode("utf-8"))
        for row in rows:
            line = "\x1f".join(literal(row[i]) for i in positions)
            digest.update((line + "\n").encode("utf-8"))
    return digest.hexdigest()


def snapshot(path):
    """One consistent in-memory copy of the database, taken through the backup API."""
    source = sqlite3.connect(read_only_uri(path), uri=True)
    memory = sqlite3.connect(":memory:")
    source.backup(memory)
    source.close()
    memory.row_factory = sqlite3.Row
    return memory


def ordered_tables(connection):
    present = [
        r[0]
        for r in connection.execute(
            "SELECT name FROM sqlite_master WHERE type = 'table' AND name NOT LIKE 'sqlite_%' "
            "AND name NOT LIKE '__schemata_%' ORDER BY name"
        ).fetchall()
    ]
    present = [t for t in present if t not in EXCLUDED]

    ordered = [t for t in TABLE_ORDER if t in present]
    for table in TABLE_ORDER:
        if table not in present:
            print("WARNING: %s is in TABLE_ORDER but not in the database" % table)
    missing = [t for t in present if t not in TABLE_ORDER]
    for table in missing:
        print("WARNING: %s is not in TABLE_ORDER - appended last, which may break a foreign key"
              % table)
    ordered.extend(missing)
    return ordered


def write_seed(out_path, release, digest, tables, self_referencing):
    with open(out_path, "w", encoding="utf-8", newline="\n") as out:
        out.write("-- release: %s\n" % release)
        out.write("%s\n" % BASELINE_MARKER)
        out.write("-- content sha256: %s\n" % digest)
        out.write("-- world.db seed: every row of the authored content, extracted from the live\n")
        out.write("-- database by src/tools/scripts/extract_world_seed.py. DO NOT HAND-EDIT - change\n")
        out.write("-- the live database and re-extract into a NEW file, or the next extraction\n")
        out.write("-- reverts the edit.\n")
        out.write("--\n")
        out.write("-- A BASELINE: it states the whole of the content, so database::open runs it and\n")
        out.write("-- what follows it, and never the older data migrations beside it. DELETE-FIRST:\n")
        out.write("-- every content table is emptied, children first, and refilled, parents first.\n")
        out.write("-- The ids are written out, so every id another database points at survives.\n")
        out.write("--\n")
        out.write("-- The schema itself is NOT here. It is code (src/shared/db/models/world_model.cpp)\n")
        out.write("-- and schemata builds it before this runs, so this file carries rows and nothing\n")
        out.write("-- else. The content hash is extract_world_seed.py --hash of the database it was\n")
        out.write("-- taken from.\n\n")

        out.write("-- 1. empty every content table, children first\n")
        for table, _columns, _rows in reversed(tables):
            out.write("DELETE FROM %s;\n" % quote_identifier(table))
        out.write("\n-- 2. refill, parents first\n\n")

        for table, columns, rows in tables:
            out.write("-- %s: %d row(s)\n" % (table, len(rows)))
            if not rows:
                out.write("\n")
                continue
            if table in self_referencing and len(rows) > ROWS_PER_STATEMENT:
                sys.exit("%s references itself and has %d rows - more than one INSERT statement, "
                         "so a child could be checked before its parent exists" % (table, len(rows)))
            column_list = ", ".join(quote_identifier(c) for c in columns)
            for start in range(0, len(rows), ROWS_PER_STATEMENT):
                batch = rows[start:start + ROWS_PER_STATEMENT]
                out.write("INSERT INTO %s (%s) VALUES\n" % (quote_identifier(table), column_list))
                tuples = ["\t(%s)" % ", ".join(literal(v) for v in r) for r in batch]
                out.write(",\n".join(tuples))
                out.write(";\n")
            out.write("\n")


def main():
    parser = argparse.ArgumentParser(description="regenerate world.db's seed data migration")
    parser.add_argument("--db", default=DEFAULT_DB, help="world.db to extract from")
    parser.add_argument("--out", default=None, help="migration file to write (required unless --hash)")
    parser.add_argument(
        "--release",
        default=None,
        help="the SQL release for the '-- release:' header (default: sql_release from version.h)",
    )
    parser.add_argument(
        "--replace",
        action="store_true",
        help="overwrite an existing --out - correct ONLY while it has not been applied anywhere",
    )
    parser.add_argument(
        "--hash",
        action="store_true",
        help="print the content hash of --db and write nothing",
    )
    args = parser.parse_args()

    if not os.path.exists(args.db):
        sys.exit("no world.db at %s" % args.db)
    if not args.hash:
        if not args.out:
            sys.exit("--out is required: name the next unused NNNN_<description>.sql - there is no\n"
                     "default, because writing over a seed that has shipped breaks every database\n"
                     "that ran it")
        if os.path.exists(args.out) and not args.replace:
            sys.exit(
                "%s already exists.\n"
                "  A migration that has run anywhere is frozen - rewriting it stops every database\n"
                "  that applied it from opening (schemata refuses a changed checksum).\n"
                "  --replace          overwrite it, correct only while it has not shipped yet\n"
                "  --out <NNNN_...>   write the next unused number instead, the append-only route"
                % args.out
            )

    connection = snapshot(args.db)
    tables = []
    self_referencing = set()
    for table in ordered_tables(connection):
        columns, rows = read_table(connection, table)
        tables.append((table, columns, rows))
        if references_itself(connection, table):
            self_referencing.add(table)
    connection.close()

    digest = content_hash(tables)
    total = sum(len(rows) for _t, _c, rows in tables)
    for table, _columns, rows in tables:
        print("  %-32s %7d row(s)" % (table, len(rows)))
    print("")
    print("content sha256 %s (%d table(s), %d row(s)) <- %s" % (digest, len(tables), total, args.db))
    if args.hash:
        return

    release = args.release if args.release else sql_release()
    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    write_seed(args.out, release, digest, tables, self_referencing)
    print("%d bytes -> %s" % (os.path.getsize(args.out), args.out))


if __name__ == "__main__":
    main()
