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
    python src/tools/scripts/extract_world_seed.py --hash-names
    python src/tools/scripts/extract_world_seed.py --db <path> --out <path> --release 0.2.0-alpha
    python src/tools/scripts/extract_world_seed.py --dialect mysql --out stage/server/db/world/data/NNNN_<name>.sql
    python src/tools/scripts/extract_world_seed.py --hash --mysql <schema>

MYSQL (plan .claude/design/plans/mysql_transition.md sect. 5.3 and 5.7). Two additions, and the
defaults are unchanged, so nothing that ran before behaves differently:

  * --mysql <schema>  read the content from a MySQL schema instead of --db: one pymysql session,
                      START TRANSACTION WITH CONSISTENT SNAPSHOT, the SAME literal() and
                      content_hash(). Rows are sorted here by primary key (text by its UTF-8 bytes,
                      which is SQLite's BINARY order), never by the server's collation, so a MySQL
                      copy of the content prints exactly the SQLite file's --hash. Credentials:
                      --mysql-user/--mysql-password, else HB_DB_USER/HB_DB_PASSWORD, else the
                      "database" block of --config. An hb_verify_ schema's session runs sql_log_bin = 0.
  * --dialect mysql   write the MERGE form rather than delete-first, because a MySQL world is
                      pointed at by real keys from player and gamedata (X1-X13), so emptying items
                      or maps would fail or cascade: (1) gameobjects, referenced by nothing, is
                      emptied; (2) every table is merged parents first with INSERT ... AS new ON
                      DUPLICATE KEY UPDATE, a self-referencing table (aspects) in topological
                      order; (3) the rows the seed no longer states are deleted children first
                      (NOT IN the stated keys). Backtick identifiers; a backslash in a value is
                      REFUSED rather than escaped, so the seed never depends on
                      NO_BACKSLASH_ESCAPES; statements split under schemata's split_script(text,
                      Dialect::mysql) rules (no DELIMITER, every ';' outside a literal ends one).
                      The update list includes the primary key: a stated row that misses on its
                      id but hits another row's unique name MOVES that row to the stated id (ON
                      UPDATE NO ACTION makes it fail loudly if anything points at it) rather than
                      silently overwriting it under its old id.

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
                    seed's header records the hash it was written from). Since P1 that is the ID
                    form: map references are integer ids.
  * --hash-names    the same hash over the NAME form: every map reference that became an id
                    (MAP_REFERENCES) is mapped back to its legacy name column and maps.internal_name.
                    An old-shape, a carried and a new-shape database holding the same content all
                    print the same value, and on an old-shape file it equals the pre-P1 --hash - so
                    it is the round-trip proof of the int-key reshape (mysql_transition.md 5.7).

THE SHAPE MAPPING. A seed is written in the shape of the CURRENT model (world_model.cpp), and the
database it is extracted from may be older than that. Each table whose shape has moved has an
adapter below that maps an old-shape row into the new shape and passes a new-shape row through:

  * npc_offerings  ref_id -> talk_node_id (kind 1), shop_id (kind 2), spell_shop_id (kind 5). A
                   ref_id on any other kind has nowhere to go and stops the extraction.
  * status_effects display_id '' -> NULL (NULL is what unset means).
  * gameobjects    map -> map_id; map_teleports source_map -> source_map_id, dest_map ->
                   dest_map_id (P1, integer keys). Resolved against maps in the same snapshot,
                   BINARY-exact: a name that is missing, or matches only case-insensitively, stops
                   the extraction with the row named. A table holding both the name and the id
                   column is CARRIED (carry_int_keys.py) but not yet rebuilt: the id form refuses it
                   as half-migrated, the name form accepts it only when every id maps back to its
                   own row's name.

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
import io
import json
import os
import re
import sqlite3
import sys

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
DEFAULT_DB = os.path.join(REPO, "bin", "server", "data", "world.db")
DEFAULT_CONFIG = os.path.join(REPO, "bin", "server", "worldserver.json")

DIALECT_SQLITE = "sqlite"
DIALECT_MYSQL = "mysql"

# The verify prefix (plan sect. 7): a session on one of these runs with sql_log_bin = 0 (user Q7).
VERIFY_SCHEMA_PREFIX = "hb_verify_"

# Schemata's own bookkeeping tables, whatever the engine.
SCHEMATA_TABLE_PREFIX = "__schemata_"

# MySQL column types read back as each Python type; anything else stops the MySQL reader, because
# literal() would render it differently from the SQLite value it stands for.
MYSQL_INTEGER_TYPES = {"tinyint", "smallint", "mediumint", "int", "bigint"}
# DOUBLE only: a single-precision FLOAT reads back as a different number than SQLite's binary64 REAL.
MYSQL_REAL_TYPES = {"double"}

# The DEV server (plan sect. 6) when neither a flag nor --config names one.
DEFAULT_MYSQL_HOST = "127.0.0.1"
DEFAULT_MYSQL_PORT = 3306

# Merge form, step 1: tables that nothing references are emptied and refilled whole rather than
# merged (plan 5.3 item 3) - 50,794 gameobjects rows would otherwise need a 50,794-id NOT IN list.
# The writer refuses one that something (in any schema, when reading MySQL) does point at.
MERGE_DELETE_FIRST = ["gameobjects"]

# Values per line of a NOT IN list, so a changed id shows as a readable diff.
KEYS_PER_LINE = 20
MYSQL_TEXT_TYPES = {"char", "varchar", "tinytext", "text", "mediumtext", "longtext"}
MYSQL_BLOB_TYPES = {"binary", "varbinary", "tinyblob", "blob", "mediumblob", "longblob"}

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
EXCLUDED = {"schema_migrations", "data_migration_checksums", "sqlite_sequence", "database_environment"}

# The header line database::open recognises (src/shared/db/database.h, baseline_marker).
BASELINE_MARKER = "-- baseline"

# offering_kind (src/shared/game/dialogue.h) -> the typed column its reference moved to.
OFFERING_REFERENCE_COLUMNS = {
    1: "talk_node_id",
    2: "shop_id",
    5: "spell_shop_id",
}

# The map references P1 moved from maps.internal_name to maps.id: table -> [(name column, id
# column)]. carry_int_keys.py reads the same table, so the two can never disagree.
MAP_REFERENCES = {
    "gameobjects": [("map", "map_id")],
    "map_teleports": [("source_map", "source_map_id"), ("dest_map", "dest_map_id")],
}

# The two forms a table is read in: the current model's (ids), and the legacy one (names) that
# --hash-names compares across the reshape.
FORM_ID = "id"
FORM_NAME = "name"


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


def mysql_identifier(name):
    if "`" in name:
        sys.exit("identifier %r holds a backtick - refused rather than escaped" % name)
    return "`" + name + "`"


def mysql_literal(value, table, row_key, column):
    """literal() for the MySQL merge form. A backslash is REFUSED: MySQL reads it as an escape
    unless NO_BACKSLASH_ESCAPES is set, and a seed must not depend on the session's sql_mode."""
    if isinstance(value, str) and "\\" in value:
        sys.exit("%s row %r: %s holds a backslash - refused rather than escaped, so the seed never "
                 "depends on NO_BACKSLASH_ESCAPES" % (table, row_key, column))
    if isinstance(value, str) and "\x00" in value:
        sys.exit("%s row %r: %s holds a NUL character - refused" % (table, row_key, column))
    if isinstance(value, float):
        if value != value or value in (float("inf"), float("-inf")):
            sys.exit("%s row %r: %s is %r, which MySQL cannot store" % (table, row_key, column, value))
        # With an exponent the literal is a DOUBLE, parsed straight to the nearest binary64, rather
        # than a DECIMAL converted afterwards.
        text = repr(value)
        return text if "e" in text else text + "e0"
    return literal(value)


class shape_source:
    """What an adapter may consult: the snapshot's map query, the form it is reading in, and the
    map catalog of that SAME snapshot (read once, on first use)."""

    def __init__(self, fetch_maps, form, connection=None):
        self.fetch_maps = fetch_maps
        self.form = form
        self.connection = connection
        self.id_by_name = None
        self.name_by_id = None

    def maps(self):
        if self.id_by_name is None:
            rows = self.fetch_maps()
            self.id_by_name = {row[1]: row[0] for row in rows}
            self.name_by_id = {row[0]: row[1] for row in rows}
        return self.id_by_name, self.name_by_id


def unresolved_name(table, row_id, column, name, id_by_name):
    """Stop on a map name that does not resolve BINARY-exact, saying whether only its case is off."""
    near = [known for known in id_by_name if known.lower() == str(name).lower()]
    if near:
        sys.exit("%s row %r: %s %r matches maps.internal_name %r only case-insensitively - "
                 "unresolved, nothing is guessed" % (table, row_id, column, name, near[0]))
    sys.exit("%s row %r: %s %r is not in maps - unresolved, nothing is guessed"
             % (table, row_id, column, name))


def replace_column(columns, rows, at, new_name, convert):
    new_columns = columns[:at] + [new_name] + columns[at + 1:]
    new_rows = [tuple(row[:at]) + (convert(row),) + tuple(row[at + 1:]) for row in rows]
    return new_columns, new_rows


def names_to_ids(source, table, columns, rows, name_column, id_column):
    id_by_name, _name_by_id = source.maps()
    at = columns.index(name_column)

    def convert(row):
        name = row[at]
        if name not in id_by_name:
            unresolved_name(table, row[0], name_column, name, id_by_name)
        return id_by_name[name]

    return replace_column(columns, rows, at, id_column, convert)


def ids_to_names(source, table, columns, rows, name_column, id_column):
    _id_by_name, name_by_id = source.maps()
    at = columns.index(id_column)

    def convert(row):
        map_id = row[at]
        if map_id not in name_by_id:
            sys.exit("%s row %r: %s %r is not a maps.id" % (table, row[0], id_column, map_id))
        return name_by_id[map_id]

    return replace_column(columns, rows, at, name_column, convert)


def carried_to_names(source, table, columns, rows, name_column, id_column):
    """A carried row keeps both columns: the id must map back to the row's OWN name, then the id
    column goes. The name is taken from the id, so this proves the carry, not the old column."""
    _id_by_name, name_by_id = source.maps()
    name_at = columns.index(name_column)
    id_at = columns.index(id_column)
    new_rows = []
    for row in rows:
        map_id = row[id_at]
        if map_id is None:
            sys.exit("%s row %r: %s is NULL - the carry left it unresolved" % (table, row[0], id_column))
        derived = name_by_id.get(map_id)
        if derived != row[name_at]:
            sys.exit("%s row %r: %s %r maps back to %r, but the row's %s is %r"
                     % (table, row[0], id_column, map_id, derived, name_column, row[name_at]))
        with_name = tuple(row[:name_at]) + (derived,) + tuple(row[name_at + 1:])
        new_rows.append(tuple(v for i, v in enumerate(with_name) if i != id_at))
    return [c for i, c in enumerate(columns) if i != id_at], new_rows


def adapt_map_references(source, table, columns, rows):
    for name_column, id_column in MAP_REFERENCES[table]:
        has_name = name_column in columns
        has_id = id_column in columns
        if not has_name and not has_id:
            sys.exit("%s holds neither %s nor %s - not a world.db this script knows" % (table, name_column, id_column))
        if source.form == FORM_ID:
            if has_name and has_id:
                sys.exit("%s holds both %s and %s - carried but not rebuilt (half-migrated), refusing; "
                         "--hash-names reads this shape" % (table, name_column, id_column))
            if has_name:
                columns, rows = names_to_ids(source, table, columns, rows, name_column, id_column)
        else:
            if has_name and has_id:
                columns, rows = carried_to_names(source, table, columns, rows, name_column, id_column)
            elif has_id:
                columns, rows = ids_to_names(source, table, columns, rows, name_column, id_column)
    return columns, rows


def adapt_npc_offerings(source, table, columns, rows):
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


def adapt_status_effects(source, table, columns, rows):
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
# unchanged, so the same code extracts from a database before and after its schema pass. The map
# adapter also runs the other way for FORM_NAME; the other two are the same in both forms.
ADAPTERS = {
    "npc_offerings": adapt_npc_offerings,
    "status_effects": adapt_status_effects,
    "gameobjects": adapt_map_references,
    "map_teleports": adapt_map_references,
}


def primary_key_columns(connection, table):
    rows = connection.execute('PRAGMA table_info("%s")' % table).fetchall()
    keyed = [r for r in rows if r["pk"]]
    keyed.sort(key=lambda r: r["pk"])
    if keyed:
        return [r["name"] for r in keyed]
    return [r["name"] for r in rows]


def read_table(source, table):
    """(columns, rows) in source.form's shape, ordered by primary key."""
    connection = source.connection
    columns = [r["name"] for r in connection.execute('PRAGMA table_info("%s")' % table).fetchall()]
    keys = primary_key_columns(connection, table)
    order = ", ".join(quote_identifier(c) for c in keys)
    rows = connection.execute(
        'SELECT %s FROM "%s" ORDER BY %s'
        % (", ".join(quote_identifier(c) for c in columns), table, order)
    ).fetchall()
    rows = [tuple(r) for r in rows]
    return adapt(source, table, columns, rows)


def adapt(source, table, columns, rows):
    adapter = ADAPTERS.get(table)
    if adapter:
        columns, rows = adapter(source, table, columns, rows)
    return columns, rows


def sqlite_maps(connection):
    return lambda: connection.execute("SELECT id, internal_name FROM maps").fetchall()


def collect_tables(connection, form):
    """[(table, columns, rows)] in fill order, read in `form`. The connection needs
    row_factory = sqlite3.Row; it may be a snapshot or a connection inside a transaction."""
    source = shape_source(sqlite_maps(connection), form, connection)
    return [(table,) + read_table(source, table) for table in ordered_tables(connection)]


def sqlite_self_references(connection, table):
    """[(column, referenced column)] for every key the table points at itself with."""
    return [(key["from"], key["to"])
            for key in connection.execute('PRAGMA foreign_key_list("%s")' % table).fetchall()
            if key["table"] == table]


def sqlite_primary_keys(connection, tables):
    return {table: primary_key_columns(connection, table) for table, _c, _r in tables}


def sqlite_inbound_references(connection, table):
    """Every table of this database with a key that points at `table` (itself excluded)."""
    return sorted({other for other in ordered_tables(connection, quiet=True) if other != table and any(
        key["table"] == table
        for key in connection.execute('PRAGMA foreign_key_list("%s")' % other).fetchall())})


def mysql_credentials(args):
    """(host, port, user, password): the flags, else HB_DB_USER / HB_DB_PASSWORD, else the
    "database" block of --config. The password is never printed."""
    block = {}
    if args.config and os.path.exists(args.config):
        with open(args.config, encoding="utf-8-sig") as handle:
            block = json.load(handle).get("database") or {}
    host = args.mysql_host or block.get("host") or DEFAULT_MYSQL_HOST
    port = int(args.mysql_port or block.get("port") or DEFAULT_MYSQL_PORT)
    user = args.mysql_user or os.environ.get("HB_DB_USER") or block.get("user")
    password = args.mysql_password
    if password is None:
        password = os.environ.get("HB_DB_PASSWORD", block.get("password"))
    if not user or password is None:
        sys.exit("--mysql needs credentials: --mysql-user/--mysql-password, HB_DB_USER/HB_DB_PASSWORD, "
                 "or a \"database\" block in %s" % args.config)
    return host, port, user, password


def mysql_value(value, data_type, table, column):
    """A MySQL value as the Python value SQLite returns for the same content, or a refusal."""
    if value is None:
        return None
    if data_type in MYSQL_INTEGER_TYPES and isinstance(value, int):
        return value
    if data_type in MYSQL_REAL_TYPES:
        return float(value)
    if data_type in MYSQL_TEXT_TYPES:
        return value.decode("utf-8") if isinstance(value, (bytes, bytearray)) else value
    if data_type in MYSQL_BLOB_TYPES:
        return bytes(value)
    sys.exit("%s.%s is MySQL %s (%s) - no SQLite counterpart this reader can hash the same"
             % (table, column, data_type, type(value).__name__))


def binary_order_key(value):
    """SQLite's BINARY order: text compares by its UTF-8 bytes, numbers by value."""
    return value.encode("utf-8") if isinstance(value, str) else value


class mysql_source:
    """One consistent read of a MySQL schema: a single session inside START TRANSACTION WITH
    CONSISTENT SNAPSHOT, READ ONLY, so every table is the same moment."""

    def __init__(self, credentials, schema):
        try:
            import pymysql
        except ImportError:
            sys.exit("--mysql needs pymysql: python -m pip install pymysql")
        host, port, user, password = credentials
        self.schema = schema
        try:
            self.connection = pymysql.connect(host=host, port=port, user=user, password=password,
                                              database=schema, charset="utf8mb4", autocommit=True)
        except pymysql.err.MySQLError as error:
            sys.exit("could not open MySQL schema %s on %s:%d as %s: %s"
                     % (schema, host, port, user, error.args[-1]))
        self.cursor = self.connection.cursor()
        if schema.startswith(VERIFY_SCHEMA_PREFIX):
            self.cursor.execute("SET SESSION sql_log_bin = 0")
        self.cursor.execute("SET SESSION TRANSACTION ISOLATION LEVEL REPEATABLE READ")
        self.cursor.execute("START TRANSACTION WITH CONSISTENT SNAPSHOT, READ ONLY")
        self.read_catalog()

    def query(self, sql, parameters=None):
        self.cursor.execute(sql, parameters)
        return [tuple(v.decode("utf-8") if isinstance(v, (bytes, bytearray)) else v for v in row)
                for row in self.cursor.fetchall()]

    def read_catalog(self):
        # The name as the server stores it: a Windows server (lower_case_table_names = 1) lowercases
        # it, and information_schema reports that form, so every comparison below uses it.
        self.schema = self.query("SELECT SCHEMA_NAME FROM information_schema.SCHEMATA WHERE SCHEMA_NAME = %s",
                                 (self.schema,))[0][0]
        self.present = [r[0] for r in self.query(
            "SELECT TABLE_NAME FROM information_schema.TABLES WHERE TABLE_SCHEMA = %s "
            "AND TABLE_TYPE = 'BASE TABLE' ORDER BY TABLE_NAME", (self.schema,))]
        self.columns = {}
        for table, column, data_type in self.query(
                "SELECT TABLE_NAME, COLUMN_NAME, DATA_TYPE FROM information_schema.COLUMNS "
                "WHERE TABLE_SCHEMA = %s ORDER BY TABLE_NAME, ORDINAL_POSITION", (self.schema,)):
            self.columns.setdefault(table, []).append((column, data_type.lower()))
        self.keys = {}
        for table, column in self.query(
                "SELECT TABLE_NAME, COLUMN_NAME FROM information_schema.STATISTICS "
                "WHERE TABLE_SCHEMA = %s AND INDEX_NAME = 'PRIMARY' ORDER BY TABLE_NAME, SEQ_IN_INDEX",
                (self.schema,)):
            self.keys.setdefault(table, []).append(column)
        # Every key INTO this schema, from any schema: the cross-schema ones count for delete-first.
        self.references = self.query(
            "SELECT TABLE_SCHEMA, TABLE_NAME, COLUMN_NAME, REFERENCED_TABLE_NAME, REFERENCED_COLUMN_NAME "
            "FROM information_schema.KEY_COLUMN_USAGE WHERE REFERENCED_TABLE_SCHEMA = %s", (self.schema,))

    def read_table(self, source, table):
        columns = [c for c, _t in self.columns[table]]
        types = [t for _c, t in self.columns[table]]
        keys = self.keys.get(table) or columns
        raw = self.query("SELECT %s FROM %s" % (", ".join(mysql_identifier(c) for c in columns),
                                                mysql_identifier(table)))
        rows = [tuple(mysql_value(v, types[i], table, columns[i]) for i, v in enumerate(row)) for row in raw]
        positions = [columns.index(k) for k in keys]
        rows.sort(key=lambda row: tuple(binary_order_key(row[i]) for i in positions))
        return adapt(source, table, columns, rows)

    def collect(self, form):
        source = shape_source(lambda: self.query("SELECT id, internal_name FROM maps"), form)
        tables = order_present([t for t in self.present
                                if t not in EXCLUDED and not t.startswith(SCHEMATA_TABLE_PREFIX)])
        return [(table,) + self.read_table(source, table) for table in tables]

    def primary_keys(self, tables):
        return {table: self.keys.get(table) or [c for c, _t in self.columns[table]] for table, _c, _r in tables}

    def self_references(self, table):
        return [(column, referenced) for schema, source_table, column, target, referenced in self.references
                if schema == self.schema and source_table == table and target == table]

    def inbound_references(self, table):
        return sorted({"%s.%s" % (schema, source_table)
                       for schema, source_table, _c, target, _r in self.references
                       if target == table and not (schema == self.schema and source_table == table)})

    def close(self):
        self.cursor.execute("COMMIT")
        self.connection.close()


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


def ordered_tables(connection, quiet=False):
    present = [
        r[0]
        for r in connection.execute(
            "SELECT name FROM sqlite_master WHERE type = 'table' AND name NOT LIKE 'sqlite_%' "
            "AND name NOT LIKE '__schemata_%' ORDER BY name"
        ).fetchall()
    ]
    return order_present([t for t in present if t not in EXCLUDED], quiet)


def order_present(present, quiet=False):
    """The content tables present, in TABLE_ORDER (fill order), unknown ones appended with a warning."""
    ordered = [t for t in TABLE_ORDER if t in present]
    missing = [t for t in present if t not in TABLE_ORDER]
    if not quiet:
        for table in TABLE_ORDER:
            if table not in present:
                print("WARNING: %s is in TABLE_ORDER but not in the database" % table)
        for table in missing:
            print("WARNING: %s is not in TABLE_ORDER - appended last, which may break a foreign key"
                  % table)
    ordered.extend(missing)
    return ordered


def write_seed(out_path, release, digest, name_digest, tables, self_referencing):
    with open(out_path, "w", encoding="utf-8", newline="\n") as out:
        out.write("-- release: %s\n" % release)
        out.write("%s\n" % BASELINE_MARKER)
        out.write("-- content sha256: %s\n" % digest)
        out.write("-- content sha256 (name form): %s\n" % name_digest)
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
        out.write("-- taken from; the name form is --hash-names, the same content with every map\n")
        out.write("-- id mapped back to its name (the P1 int-key round-trip proof).\n\n")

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


def row_key(row, key_positions):
    values = tuple(row[i] for i in key_positions)
    return values[0] if len(values) == 1 else values


def parents_first(table, columns, rows, keys, references):
    """`rows` reordered so every row follows the row of its own table it points at (topological,
    primary-key order otherwise). InnoDB checks a key per ROW, so this is what lets a
    self-referencing table be inserted in any number of statements."""
    if len(keys) != 1:
        sys.exit("%s references itself through a composite primary key - not supported" % table)
    key_at = columns.index(keys[0])
    links = []
    for column, referenced in references:
        if referenced != keys[0]:
            sys.exit("%s.%s references %s.%s, not its primary key - not supported"
                     % (table, column, table, referenced))
        links.append((column, columns.index(column)))
    by_key = {row[key_at]: row for row in rows}
    ordered = []
    placed = set()
    visiting = set()

    def place(row):
        key = row[key_at]
        if key in placed:
            return
        if key in visiting:
            sys.exit("%s row %r: its references loop back to itself - no parents-first order exists"
                     % (table, key))
        visiting.add(key)
        for column, at in links:
            parent = row[at]
            if parent is None or parent == key:
                continue
            if parent not in by_key:
                sys.exit("%s row %r: %s %r is not a row this seed states" % (table, key, column, parent))
            place(by_key[parent])
        visiting.discard(key)
        placed.add(key)
        ordered.append(row)

    for row in rows:
        place(row)
    return ordered


def not_stated_predicate(table, keys, columns, rows):
    """`WHERE <key> NOT IN (<every stated key>)`, or '' when the seed states no row at all."""
    if not rows:
        return ""
    positions = [columns.index(k) for k in keys]
    items = []
    for row in rows:
        values = [mysql_literal(row[i], table, row_key(row, positions), columns[i]) for i in positions]
        items.append(values[0] if len(values) == 1 else "(%s)" % ", ".join(values))
    lines = [", ".join(items[i:i + KEYS_PER_LINE]) for i in range(0, len(items), KEYS_PER_LINE)]
    target = mysql_identifier(keys[0]) if len(keys) == 1 else "(%s)" % ", ".join(mysql_identifier(k) for k in keys)
    return " WHERE %s NOT IN (\n\t%s)" % (target, ",\n\t".join(lines))


def write_merge_seed(out_path, release, digest, name_digest, tables, primary_keys, self_references):
    """The MySQL MERGE form (plan 5.3). Returns the number of statements written."""
    statements = 0
    delete_first = [t for t in MERGE_DELETE_FIRST if t in {table for table, _c, _r in tables}]
    # Rendered in memory and written only once complete: a refusal part-way (a backslash, a loop)
    # must never leave a half-written seed where a migration is expected.
    out = io.StringIO()
    out.write("-- release: %s\n" % release)
    out.write("%s\n" % BASELINE_MARKER)
    out.write("-- content sha256: %s\n" % digest)
    out.write("-- content sha256 (name form): %s\n" % name_digest)
    out.write("-- world seed, MySQL: every row of the authored content, extracted by\n")
    out.write("-- src/tools/scripts/extract_world_seed.py --dialect mysql. DO NOT HAND-EDIT - change\n")
    out.write("-- the live database and re-extract into a NEW file, or the next extraction\n")
    out.write("-- reverts the edit.\n")
    out.write("--\n")
    out.write("-- A BASELINE in the MERGE form: it states the whole of the content, and the rows it\n")
    out.write("-- does not state are removed. Not delete-first, because player and gamedata point\n")
    out.write("-- at this content through real keys: emptying items or maps would fail or cascade.\n")
    out.write("-- (1) the tables nothing points at are emptied; (2) every row is merged, parents\n")
    out.write("-- first, by INSERT ... AS new ON DUPLICATE KEY UPDATE; (3) the rows no longer\n")
    out.write("-- stated are deleted, children first. Every statement is idempotent. A delete a\n")
    out.write("-- player's row still blocks fails loudly, which is correct.\n")
    out.write("--\n")
    out.write("-- The schema is NOT here: it is code (src/schema/models/world_model.cpp). The\n")
    out.write("-- content hash is extract_world_seed.py --hash of the database it was taken from;\n")
    out.write("-- --hash --mysql <schema> of a schema this ran into prints the same value.\n\n")

    out.write("-- 1. empty the tables nothing points at, to refill them whole\n")
    for table in delete_first:
        out.write("DELETE FROM %s;\n" % mysql_identifier(table))
        statements += 1

    out.write("\n-- 2. merge every stated row, parents first\n\n")
    for table, columns, rows in tables:
        out.write("-- %s: %d row(s)\n" % (table, len(rows)))
        if not rows:
            out.write("\n")
            continue
        keys = primary_keys[table]
        key_positions = [columns.index(k) for k in keys]
        if self_references.get(table):
            rows = parents_first(table, columns, rows, keys, self_references[table])
        names = [mysql_identifier(c) for c in columns]
        merge = ", ".join("%s = new.%s" % (n, n) for n in names)
        for start in range(0, len(rows), ROWS_PER_STATEMENT):
            batch = rows[start:start + ROWS_PER_STATEMENT]
            out.write("INSERT INTO %s (%s) VALUES\n" % (mysql_identifier(table), ", ".join(names)))
            tuples = ["\t(%s)" % ", ".join(mysql_literal(v, table, row_key(r, key_positions), columns[i])
                                           for i, v in enumerate(r))
                      for r in batch]
            out.write(",\n".join(tuples))
            if table in delete_first:
                out.write(";\n")
            else:
                out.write("\nAS new ON DUPLICATE KEY UPDATE %s;\n" % merge)
            statements += 1
        out.write("\n")

    out.write("-- 3. delete the rows this seed no longer states, children first\n\n")
    for table, columns, rows in reversed(tables):
        if table in delete_first:
            continue
        predicate = not_stated_predicate(table, primary_keys[table], columns, rows)
        out.write("-- %s\n" % table)
        for column, _referenced in self_references.get(table, []):
            # Unlink the rows about to go first: InnoDB checks each deleted row, so a parent
            # deleted before its child would be refused.
            out.write("UPDATE %s SET %s = NULL%s;\n" % (mysql_identifier(table), mysql_identifier(column), predicate))
            statements += 1
        out.write("DELETE FROM %s%s;\n\n" % (mysql_identifier(table), predicate))
        statements += 1
    with open(out_path, "w", encoding="utf-8", newline="\n") as handle:
        handle.write(out.getvalue())
    return statements


def main():
    parser = argparse.ArgumentParser(description="regenerate world.db's seed data migration")
    parser.add_argument("--db", default=DEFAULT_DB, help="world.db to extract from")
    parser.add_argument("--mysql", default=None, metavar="SCHEMA",
                        help="read the content from this MySQL schema instead of --db")
    parser.add_argument("--mysql-host", default=None)
    parser.add_argument("--mysql-port", default=None, type=int)
    parser.add_argument("--mysql-user", default=None)
    parser.add_argument("--mysql-password", default=None,
                        help="prefer HB_DB_PASSWORD or --config; a flag shows in the process list")
    parser.add_argument("--config", default=DEFAULT_CONFIG,
                        help="json whose \"database\" block supplies host/port/user/password")
    parser.add_argument("--dialect", choices=[DIALECT_SQLITE, DIALECT_MYSQL], default=DIALECT_SQLITE,
                        help="the seed's SQL: sqlite (delete-first, the default) or mysql (merge form)")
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
    hashes = parser.add_mutually_exclusive_group()
    hashes.add_argument(
        "--hash",
        action="store_true",
        help="print the content hash of the source in the current (id) form and write nothing",
    )
    hashes.add_argument(
        "--hash-names",
        action="store_true",
        help="print the content hash with map ids mapped back to names (the P1 round-trip proof)",
    )
    args = parser.parse_args()

    if not args.mysql and not os.path.exists(args.db):
        sys.exit("no world.db at %s" % args.db)
    hash_only = args.hash or args.hash_names
    if not hash_only:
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

    if args.mysql:
        source = mysql_source(mysql_credentials(args), args.mysql)
        label = "mysql %s" % args.mysql
        collect = source.collect
        self_references_of = source.self_references
        inbound_of = source.inbound_references
        keys_of = source.primary_keys
        close = source.close
    else:
        connection = snapshot(args.db)
        label = args.db
        collect = lambda form: collect_tables(connection, form)
        self_references_of = lambda table: sqlite_self_references(connection, table)
        inbound_of = lambda table: sqlite_inbound_references(connection, table)
        keys_of = lambda tables: sqlite_primary_keys(connection, tables)
        close = connection.close

    if args.hash_names:
        tables = collect(FORM_NAME)
        close()
        report(tables, "content sha256 (name form)", label)
        return

    tables = collect(FORM_ID)
    self_references = {table: self_references_of(table) for table, _c, _r in tables}
    self_references = {table: refs for table, refs in self_references.items() if refs}
    primary_keys = keys_of(tables)
    inbound = {table: inbound_of(table) for table in MERGE_DELETE_FIRST}
    name_digest = None if args.hash else content_hash(collect(FORM_NAME))
    close()

    digest = report(tables, "content sha256", label)
    if args.hash:
        return
    print("content sha256 (name form) %s" % name_digest)

    release = args.release if args.release else sql_release()
    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    if args.dialect == DIALECT_MYSQL:
        for table, referrers in inbound.items():
            if referrers:
                sys.exit("%s is emptied whole by the merge form, but %s point at it - it has to be "
                         "merged instead (drop it from MERGE_DELETE_FIRST)" % (table, ", ".join(referrers)))
        statements = write_merge_seed(args.out, release, digest, name_digest, tables, primary_keys,
                                      self_references)
        print("%d statement(s), %d bytes -> %s" % (statements, os.path.getsize(args.out), args.out))
        return
    write_seed(args.out, release, digest, name_digest, tables, set(self_references))
    print("%d bytes -> %s" % (os.path.getsize(args.out), args.out))


def report(tables, label, db_path):
    digest = content_hash(tables)
    total = sum(len(rows) for _t, _c, rows in tables)
    for table, _columns, rows in tables:
        print("  %-32s %7d row(s)" % (table, len(rows)))
    print("")
    print("%s %s (%d table(s), %d row(s)) <- %s" % (label, digest, len(tables), total, db_path))
    return digest


if __name__ == "__main__":
    main()
