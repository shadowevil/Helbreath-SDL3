"""extract_world_seed.py - regenerate the world schema's seed data migration from a live MySQL schema.

The world schema (hb_world) is the one of the three that ships CONTENT: creatures, spells, maps, items,
the dialogue tree, the localization strings. hb_gamedata is runtime state the world regenerates and
hb_player is user data, and neither is ever seeded. The SCHEMA is code (src/schema/models/), so the
only thing left for a migration to carry is the rows - and this writes them.

WHY A SCRIPT RATHER THAN A HAND-WRITTEN FILE. There are fifty thousand of them. The seed is a
DERIVED artifact of whatever the live world currently holds, so the way to change it is to change
the live schema and re-extract, not to hand-edit an INSERT.

    python src/tools/scripts/extract_world_seed.py --mysql hb_world --out stage/server/db/world/data/NNNN_<name>.sql
    python src/tools/scripts/extract_world_seed.py --mysql hb_world --out <that same file> --replace
    python src/tools/scripts/extract_world_seed.py --mysql hb_world --hash
    python src/tools/scripts/extract_world_seed.py --mysql hb_world --hash-names
    python src/tools/scripts/extract_world_seed.py --mysql <schema> --out <path> --release 0.2.0-alpha

READING (plan .claude/design/plans/completed/mysql_transition.md sect. 5.3 and 5.7). --mysql <schema> is the
source, and the only one (the SQLite reader went with P6): one pymysql session inside START
TRANSACTION WITH CONSISTENT SNAPSHOT, READ ONLY, so every table is the same moment. Rows are sorted
here by primary key (text by its UTF-8 bytes, numbers by value), never by the server's collation, so
the hash is the one every seed header has recorded since the first. Credentials:
--mysql-user/--mysql-password, else HB_DB_USER/HB_DB_PASSWORD, else the "database" block of --config.
An hb_verify_ schema's session runs sql_log_bin = 0.

WRITING: THE MERGE FORM. A world schema is pointed at by real keys from player and gamedata (X1-X13),
so emptying items or maps would fail or cascade: (1) gameobject_spawns, gameobject_footprints and
gameobject_dialog, referenced by nothing, are emptied;
(2) every table is merged parents first with INSERT ... AS new ON DUPLICATE KEY UPDATE, a
self-referencing table (aspects) in topological order; (3) the rows the seed no longer states are
deleted children first (NOT IN the stated keys). Backtick identifiers; a backslash in a value is
REFUSED rather than escaped, so the seed never depends on NO_BACKSLASH_ESCAPES; statements split
under schemata's split_script(text, Dialect::mysql) rules (no DELIMITER, every ';' outside a literal
ends one). The update list includes the primary key: a stated row that misses on its id but hits
another row's unique name MOVES that row to the stated id (ON UPDATE NO ACTION makes it fail loudly if
anything points at it) rather than silently overwriting it under its old id.

THE OUTPUT IS A BASELINE (stage/server/db/world/data/README.md). It carries a `-- baseline` header
line and states the whole of the world's content, rows that were removed included; hb_schema runs
only the newest baseline and whatever follows it - the older seeds stay on disk as history and are
never replayed.

APPEND-ONLY STILL APPLIES, AND IT BITES HERE. A migration that has run anywhere is frozen: schemata
records a hash of its bytes and refuses one that has changed since, which is the only enforcement the
rule has. So re-extracting over a seed that has already been applied does not quietly update anybody
- it stops every server that ran it from starting. There is therefore NO default output file, and
this script REFUSES to overwrite an existing one unless told to:

  * --out <NNNN_*>  the file to write - the next unused number for a content refresh after the
                    previous seed has shipped.
  * --replace       overwrite --out. Correct ONLY while it has not been applied anywhere yet - which,
                    in practice, means while you are still iterating before the change is committed
                    (.claude/docs/team_workflow/6-migration-authoring.md: tune on the live rows, write ONE migration at
                    the end).

  * --hash          write nothing; print the CONTENT HASH of the schema and exit. The hash is taken
                    after the shape mapping below, over sorted column names, so an old-shape and a
                    new-shape schema holding the same content hash the same - which is how to confirm
                    a live schema has not changed since a seed was extracted from it (the seed's
                    header records the hash it was written from). Since P1 that is the ID form: map
                    references are integer ids.
  * --hash-names    the same hash over the NAME form: every map reference that became an id
                    (MAP_REFERENCES) is mapped back to its legacy name column and maps.internal_name,
                    which equals the pre-P1 --hash of the same content - the round-trip proof of the
                    int-key reshape (mysql_transition.md 5.7).

THE SHAPE MAPPING. A seed is written in the shape of the CURRENT model (world_model.cpp), and the
database it is extracted from may be older than that. Each table whose shape has moved has an
adapter below that maps an old-shape row into the new shape and passes a new-shape row through:

  * npc_offerings  ref_id -> talk_node_id (kind 1), shop_id (kind 2), spell_shop_id (kind 5). A
                   ref_id on any other kind has nowhere to go and stops the extraction.
  * status_effects display_id '' -> NULL (NULL is what unset means).
  * items          (HB-0521) sell_price -> value, the same values under the renamed column; (HB-0526) buy_price
                   dropped (its price is the listings' shop_item_costs gold rows).
  * shop_items     (HB-0526) gold_price dropped, for the same reason.
  * creatures      (HB-0383) base_crit_chance and base_crit_damage dropped (no reader).
  * spells         (HB-0548) cast_range_tiles -> area_radius_tiles, the same values under the renamed column.
  * gameobjects    (HB-0321) the old placements table (id, object_id, map_id, x_pos, y_pos) is SPLIT into
                   the catalog gameobjects (id, display_id, category), gameobject_spawns
                   (object_id -> gameobject_id) and an empty gameobject_footprints. One catalog row per
                   display id with art: object_registry.json's 1..1030 (--object-registry; gitignored, so
                   needed only to read the OLD shape) plus UNREGISTERED_ART. Catalog ids are 1..N in
                   (category, display_id) order; categories are gameobject_category, read from
                   src/shared/game/gameobject.h. A placed display id with no category stops the extraction.
                   The catalog's footprint_reviewed column (0006 only; dropped by the model 2026-10-03) is
                   left out: whether a type has a footprint is a query on gameobject_footprints.
  * gameobject_spawns map -> map_id; map_teleports source_map -> source_map_id, dest_map ->
                   dest_map_id (P1, integer keys). Resolved against maps in the same snapshot,
                   BINARY-exact: a name that is missing, or matches only case-insensitively, stops
                   the extraction with the row named. A table holding both the name and the id
                   column is CARRIED (by the retired P1 carry) but not yet rebuilt: the id form refuses it
                   as half-migrated, the name form accepts it only when every id maps back to its
                   own row's name.

A SHAPE CHANGE TO A SEEDED TABLE therefore needs three things in one change set: the model, an
adapter here, and a new baseline extracted through it (README.md in the data directory).

FIVE PROPERTIES THE OUTPUT HAS TO HAVE, and each one is a bug if it lapses:

  * COMPLETE. Every stated row is merged and every unstated row deleted, so the file alone decides
    what the tables hold.
  * BATCHED. schemata refuses "A; B" in one statement string, but one INSERT with a few hundred
    VALUES tuples is one statement, so 50,794 gameobject_spawns need not be 50,794 strings.
  * DETERMINISTIC. Every table is sorted by its primary key, so re-extracting after a content
    change produces a diff you can read rather than a reshuffle.
  * FK-SAFE. InnoDB checks a key per ROW, so tables are merged parents first and deleted children
    first, and a self-referencing table's rows are ordered parents first (parents_first).
  * CONSISTENT. One READ ONLY transaction with a consistent snapshot, so the seed is one moment of
    the schema even if something writes to it while this runs.

EXCLUDING ROWS. --exclude-rows <table>=<id>[,<id>...] (repeatable) leaves rows of the source out of the
seed and its hash, by single-column primary key, after the shape mapping - for rows that exist only to
preview something not yet accepted (HB-0321: the mailbox pair, gameobject_spawns 53127 and 53128). Each
id must be there, or the extraction stops; the seed's header names what was left out.

ENCODING. The file is written UTF-8 explicitly, because localization rows are prose and the seed is
DATA rather than source - the ASCII-only rule governs this script's console output, which is
plain ASCII, not the rows it copies.
"""

import argparse
import decimal
import hashlib
import io
import json
import os
import re
import sys

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
DEFAULT_CONFIG = os.path.join(REPO, "bin", "server", "worldserver.json")

# The verify prefix (plan sect. 7): a session on one of these runs with sql_log_bin = 0 (user Q7).
VERIFY_SCHEMA_PREFIX = "hb_verify_"

# Schemata's own bookkeeping tables, whatever the engine.
SCHEMATA_TABLE_PREFIX = "__schemata_"

# MySQL column types read back as each Python type; anything else stops the reader, because
# literal() would render it differently from the value every recorded hash was taken over.
MYSQL_INTEGER_TYPES = {"tinyint", "smallint", "mediumint", "int", "bigint"}
# DOUBLE only: a single-precision FLOAT reads back as a different number than the binary64 the hash renders.
MYSQL_REAL_TYPES = {"double"}
# Exact fixed-point (HB-0840 roll and proc chances); kept as Decimal so no float rounding enters the seed.
MYSQL_DECIMAL_TYPES = {"decimal"}

# The DEV server (plan sect. 6) when neither a flag nor --config names one.
DEFAULT_MYSQL_HOST = "127.0.0.1"
DEFAULT_MYSQL_PORT = 3306

# Merge form, step 1: tables that nothing references are emptied and refilled whole rather than
# merged (plan 5.3 item 3) - 50,794 gameobject_spawns rows would otherwise need a 50,794-id NOT IN list.
# The writer refuses one that something (in any schema, when reading MySQL) does point at. The catalog
# gameobjects is pointed at by all three, and gameobject_use_rules by gameobject_dialog, so those are merged.
MERGE_DELETE_FIRST = ["gameobject_spawns", "gameobject_footprints", "gameobject_dialog"]

# The catalog split (HB-0321). gameobject_category's values are read from this header, never restated.
GAMEOBJECT_HEADER = os.path.join(REPO, "src", "shared", "game", "gameobject.h")
DEFAULT_OBJECT_REGISTRY = os.path.join(REPO, "working", "reference", "analysis", "map_data", "object_registry.json")
# object_registry.json's category names -> gameobject_category's ("object" is the registry's word for a prop).
REGISTRY_CATEGORIES = {"tree": "tree", "building": "building", "object": "prop", "decal": "decal"}
# Display ids with art that the registry (1..1030) does not list: the mailbox pair, baked after it
# (sprites/objects/04 frames 6 and 7 in tiles.hba).
UNREGISTERED_ART = {1031: "prop", 1032: "prop"}
# The three tables the old placements table becomes: the catalog's columns, and the footprints' (all key).
CATALOG_COLUMNS = ["id", "display_id", "category"]
FOOTPRINT_COLUMNS = ["gameobject_id", "dx", "dy"]
# A catalog column the 0006 baseline carried and the model dropped (derivable from gameobject_footprints).
RETIRED_CATALOG_COLUMNS = ["footprint_reviewed"]

# Values per line of a NOT IN list, so a changed id shows as a readable diff.
KEYS_PER_LINE = 20
MYSQL_TEXT_TYPES = {"char", "varchar", "tinytext", "text", "mediumtext", "longtext"}
MYSQL_BLOB_TYPES = {"binary", "varbinary", "tinyblob", "blob", "mediumblob", "longblob"}

# Rows per INSERT statement. High enough that fifty thousand rows are a few hundred statements
# rather than fifty thousand, low enough that no single statement is megabytes of text.
ROWS_PER_STATEMENT = 250

# PARENTS BEFORE CHILDREN - the merge order; the delete order is its reverse. Foreign keys are on, so
# a child row inserted before its parent is refused. This order is the topological one for
# the world schema's keys; a new table goes after everything it references. Tables NOT listed here are
# extracted afterwards in name order, with a warning - that is how a table added to the schema and
# forgotten here shows up.
TABLE_ORDER = [
    "localization",
    "aspects",
    "archetype_presets",
    "archetypes",
    # HB-0441: item and appearance tints, before the items that name a color_id.
    "appearance_colors",
    # HB-0544: action timings and the hair style roster; neither references another table.
    "action_timings",
    "hair_styles",
    # HB-0489: the mastery roster before the items that name a mastery_id, and its rank bonuses.
    "masteries",
    "mastery_rank_bonuses",
    # HB-0645: items.profession_id and npc_offerings.profession_id point at it.
    "professions",
    # HB-0840: items.affix_store_id points at a store; the store's entries come after the affixes below.
    "affix_stores",
    "items",
    # Herbs name items; gameobject_herbs follows gameobjects below.
    "herbs",
    "item_set_definitions",
    "item_sets",
    # HB-0478: chat command roles, then the commands and their parameters that name a role_level.
    "roles",
    "chat_commands",
    "chat_command_parameters",
    "maps",
    "gameobjects",
    "gameobject_herbs",
    "gameobject_spawns",
    "gameobject_footprints",
    # After gameobjects and items (required_item_id); gameobject_dialog after the rules it is keyed on.
    "gameobject_use_rules",
    "gameobject_dialog",
    # HB-0660: station rows hang off the use rules.
    "gameobject_stations",
    # HB-0645: harvestable resources, after gameobjects, items, professions and maps; members after their areas.
    # HB-0659: shared drop tables, before the rules that point at them.
    "drop_tables",
    "drop_table_entries",
    # HB-0661: recipes after items and professions; inputs and outputs after their recipe.
    "recipes",
    "recipe_inputs",
    "recipe_outputs",
    "gameobject_resource_rules",
    "gameobject_spawn_areas",
    "gameobject_spawn_area_members",
    "map_spawn_points",
    "map_teleports",
    "creatures",
    "creature_spawns",
    # HB-0416: a map's creature ceiling, keyed on maps alone.
    "map_creature_limits",
    # HB-0757 tile flags (kinds before the per-map rows that key on them); rock tiers key on gameobjects.
    "tile_flag_kinds",
    "map_tile_flags",
    "rock_tier_gameobjects",
    "rock_tier_weights",
    # HB-0391: a map's random-spawn rule before its weighted members (members key on the rule's map_id).
    "map_random_spawn_rules",
    "map_random_spawn_members",
    "npc_greetings",
    "npc_talk_nodes",
    "npc_talk_choices",
    "shops",
    "shop_items",
    # HB-0506: a listing's non-gold costs, after the listings and items they name.
    "shop_item_costs",
    "status_effects",
    "status_effect_damage_modifiers",
    "spell_outcome_sets",
    "spells",
    # HB-0665: item_effects.spell_id and .gameobject_id are keys, so it follows spells and gameobjects (nothing keys to it;
    # items.effect_id1..4 are plain ids).
    "item_effects",
    # HB-0840: an affix names its attribute and its dedicated effect rows; store entries name affix and store.
    "affix_attributes",
    "affixes",
    "affix_store_entries",
    "spell_aspects",
    "spell_outcomes",
    "spell_shops",
    # After all three of the tables its typed references point at: npc_talk_nodes, shops and
    # spell_shops.
    "npc_offerings",
    "spell_shop_spells",
    "starter_items",
    "starter_spells",
]

# Bookkeeping about THIS SCHEMA, never content: schema_migrations is the retired history table that
# pre-HB-0227 schemas and snapshots still carry; database_environment is the environment stamp.
# Seeding either into another schema would claim history or a channel it does not have.
EXCLUDED = {"schema_migrations", "database_environment"}

# The header line Schemata's migrations_from_directory recognises as a baseline.
BASELINE_MARKER = "-- baseline"

# offering_kind (src/shared/game/dialogue.h) -> the typed column its reference moved to.
OFFERING_REFERENCE_COLUMNS = {
    1: "talk_node_id",
    2: "shop_id",
    5: "spell_shop_id",
}

# The map references P1 moved from maps.internal_name to maps.id: table -> [(name column, id
# column)].
MAP_REFERENCES = {
    "gameobject_spawns": [("map", "map_id")],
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
    if isinstance(value, decimal.Decimal):
        # Fixed notation at the column's own scale (0.0113, 1.0000), never an exponent.
        return format(value, "f")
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
            sys.exit("%s holds neither %s nor %s - not a world schema this script knows" % (table, name_column, id_column))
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


def adapt_gameobjects(source, table, columns, rows):
    """A catalog read with a column the model has since dropped passes through without it."""
    keep = [i for i, column in enumerate(columns) if column not in RETIRED_CATALOG_COLUMNS]
    if len(keep) == len(columns):
        return columns, rows
    return [columns[i] for i in keep], [tuple(row[i] for i in keep) for row in rows]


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


def drop_columns(columns, rows, dropped):
    """`columns` and `rows` without the columns named in `dropped` (a column the current model no longer has)."""
    keep = [i for i, name in enumerate(columns) if name not in dropped]
    if len(keep) == len(columns):
        return columns, rows
    return [columns[i] for i in keep], [tuple(row[i] for i in keep) for row in rows]


def adapt_items(source, table, columns, rows):
    """HB-0521: items.sell_price was renamed value in place (Schemata renamed_from); HB-0526: buy_price was dropped,
    its price being the listings' shop_item_costs gold rows."""
    columns = [("value" if name == "sell_price" else name) for name in columns]
    return drop_columns(columns, rows, {"buy_price"})


def adapt_creatures(source, table, columns, rows):
    """HB-0383: creatures.base_crit_chance and base_crit_damage were dropped; no reader was left."""
    return drop_columns(columns, rows, {"base_crit_chance", "base_crit_damage"})


def adapt_spells(source, table, columns, rows):
    """HB-0548: spells.cast_range_tiles was renamed area_radius_tiles in place (Schemata renamed_from)."""
    return [("area_radius_tiles" if name == "cast_range_tiles" else name) for name in columns], rows


def adapt_shop_items(source, table, columns, rows):
    """HB-0526: shop_items.gold_price was dropped; the listing's gold is its shop_item_costs currency 1 row."""
    return drop_columns(columns, rows, {"gold_price"})


def gameobject_categories():
    """gameobject_category's name -> stored value, read from src/shared/game/gameobject.h."""
    with open(GAMEOBJECT_HEADER, encoding="utf-8") as handle:
        text = handle.read()
    body = re.search(r"enum\s+class\s+gameobject_category\b[^{]*\{([^}]*)\}", text)
    if not body:
        sys.exit("could not read enum class gameobject_category from %s" % GAMEOBJECT_HEADER)
    values = {name: int(value) for name, value in re.findall(r"(\w+)\s*=\s*(\d+)", body.group(1))}
    for name in REGISTRY_CATEGORIES.values():
        if name not in values:
            sys.exit("gameobject_category in %s has no %r" % (GAMEOBJECT_HEADER, name))
    return values


def art_categories(registry_path):
    """display_id -> stored category for every display id with art: the registry plus UNREGISTERED_ART."""
    values = gameobject_categories()
    if not os.path.exists(registry_path):
        sys.exit("this schema holds the old gameobjects shape, and splitting it needs the object registry "
                 "(%s, gitignored) for each display id's category - pass --object-registry" % registry_path)
    with open(registry_path, encoding="utf-8") as handle:
        registry = json.load(handle)
    categories = {}
    for entry in registry["objects"]:
        name = REGISTRY_CATEGORIES.get(entry["category"])
        if name is None:
            sys.exit("object registry display_id %r: category %r is not one this script maps"
                     % (entry["display_id"], entry["category"]))
        if entry["display_id"] in categories:
            sys.exit("object registry lists display_id %r twice" % entry["display_id"])
        categories[entry["display_id"]] = values[name]
    for display_id, name in UNREGISTERED_ART.items():
        if display_id in categories:
            sys.exit("display_id %r is in the registry and in UNREGISTERED_ART - drop it from the latter"
                     % display_id)
        categories[display_id] = values[name]
    return categories


def split_gameobject_catalog(raw, registry_path):
    """The old placements table split into catalog, spawns and footprints (HB-0321). `raw` maps a table to
    (columns, rows, primary key) and is returned in the new shape; a new-shape schema passes through."""
    if "gameobjects" not in raw or "object_id" not in raw["gameobjects"][0]:
        return raw
    if "gameobject_spawns" in raw or "gameobject_footprints" in raw:
        sys.exit("gameobjects is in the old shape but gameobject_spawns/gameobject_footprints exist - "
                 "half-migrated, refusing")
    columns, rows, keys = raw["gameobjects"]
    categories = art_categories(registry_path)
    at = columns.index("object_id")
    for row in rows:
        if row[at] not in categories:
            sys.exit("gameobjects row %r: object_id %r has no category (not in the registry or "
                     "UNREGISTERED_ART) - nothing is guessed" % (row[0], row[at]))
    order = sorted(categories, key=lambda display_id: (categories[display_id], display_id))
    catalog_id = {display_id: index + 1 for index, display_id in enumerate(order)}
    catalog = [(catalog_id[d], d, categories[d]) for d in order]
    spawn_columns = columns[:at] + ["gameobject_id"] + columns[at + 1:]
    spawns = [tuple(row[:at]) + (catalog_id[row[at]],) + tuple(row[at + 1:]) for row in rows]
    shaped = dict(raw)
    shaped["gameobjects"] = (list(CATALOG_COLUMNS), catalog, ["id"])
    shaped["gameobject_spawns"] = (spawn_columns, spawns, keys)
    shaped["gameobject_footprints"] = (list(FOOTPRINT_COLUMNS), [], list(FOOTPRINT_COLUMNS))
    return shaped


def parse_exclusions(values):
    """--exclude-rows <table>=<id>[,<id>...] -> {table: {id, ...}}."""
    exclusions = {}
    for value in values:
        table, _sep, ids = value.partition("=")
        if not table or not ids:
            sys.exit("--exclude-rows %r: expected <table>=<id>[,<id>...]" % value)
        try:
            exclusions.setdefault(table, set()).update(int(i) for i in ids.split(","))
        except ValueError:
            sys.exit("--exclude-rows %r: ids are integers" % value)
    return exclusions


def exclude_rows(tables, keys, exclusions):
    """`tables` without the excluded rows; every excluded id must be there, or nothing is left out silently."""
    present = {table for table, _c, _r in tables}
    for table in exclusions:
        if table not in present:
            sys.exit("--exclude-rows names %s, which this schema does not hold" % table)
    out = []
    for table, columns, rows in tables:
        wanted = exclusions.get(table)
        if not wanted:
            out.append((table, columns, rows))
            continue
        if len(keys[table]) != 1:
            sys.exit("--exclude-rows %s: its primary key is composite - not supported" % table)
        at = columns.index(keys[table][0])
        missing = wanted - {row[at] for row in rows}
        if missing:
            sys.exit("--exclude-rows %s: no row keyed %s" % (table, ", ".join(str(i) for i in sorted(missing))))
        out.append((table, columns, [row for row in rows if row[at] not in wanted]))
    return out


# Old shape -> current model shape, per table. Each passes a row already in the new shape through
# unchanged, so the same code extracts from a database before and after its schema pass. The map
# adapter also runs the other way for FORM_NAME; the other two are the same in both forms.
ADAPTERS = {
    "gameobjects": adapt_gameobjects,
    "npc_offerings": adapt_npc_offerings,
    "status_effects": adapt_status_effects,
    "items": adapt_items,
    "shop_items": adapt_shop_items,
    "creatures": adapt_creatures,
    "spells": adapt_spells,
    "gameobject_spawns": adapt_map_references,
    "map_teleports": adapt_map_references,
}


def adapt(source, table, columns, rows):
    adapter = ADAPTERS.get(table)
    if adapter:
        columns, rows = adapter(source, table, columns, rows)
    return columns, rows


def strip_json_comments(text):
    """The text with // and /* */ comments removed; a marker inside a "string" is left alone (HB-0262)."""
    out = []
    i = 0
    in_string = False
    while i < len(text):
        char = text[i]
        pair = text[i:i + 2]
        if in_string:
            out.append(char)
            if char == "\\" and i + 1 < len(text):
                out.append(text[i + 1])
                i += 2
                continue
            if char == '"':
                in_string = False
            i += 1
        elif char == '"':
            in_string = True
            out.append(char)
            i += 1
        elif pair == "//":
            while i < len(text) and text[i] != "\n":
                i += 1
        elif pair == "/*":
            end = text.find("*/", i + 2)
            i = len(text) if end < 0 else end + 2
        else:
            out.append(char)
            i += 1
    return "".join(out)


def read_database_block(config_path):
    """The "database" block as the servers read it: comments allowed, and the untracked
    <name>.local.json beside the file laid over it."""
    def read(path):
        with open(path, encoding="utf-8-sig") as handle:
            return json.loads(strip_json_comments(handle.read()))
    block = dict(read(config_path).get("database") or {})
    stem, extension = os.path.splitext(config_path)
    local = stem + ".local" + extension
    if os.path.exists(local):
        override = read(local).get("database") or {}
        schemas = dict(block.get("schemas") or {}, **(override.get("schemas") or {}))
        block.update(override)
        if schemas:
            block["schemas"] = schemas
    return block


def mysql_credentials(args):
    """(host, port, user, password): the flags, else HB_DB_USER / HB_DB_PASSWORD, else the
    "database" block of --config. The password is never printed."""
    block = {}
    if args.config and os.path.exists(args.config):
        block = read_database_block(args.config)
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
    """A MySQL value as the Python value the content hash renders, or a refusal."""
    if value is None:
        return None
    if data_type in MYSQL_INTEGER_TYPES and isinstance(value, int):
        return value
    if data_type in MYSQL_REAL_TYPES:
        return float(value)
    if data_type in MYSQL_DECIMAL_TYPES and isinstance(value, decimal.Decimal):
        return value
    if data_type in MYSQL_TEXT_TYPES:
        return value.decode("utf-8") if isinstance(value, (bytes, bytearray)) else value
    if data_type in MYSQL_BLOB_TYPES:
        return bytes(value)
    sys.exit("%s.%s is MySQL %s (%s) - a type this reader cannot hash the same as every recorded seed"
             % (table, column, data_type, type(value).__name__))


def binary_order_key(value):
    """Byte order: text compares by its UTF-8 bytes, numbers by value - the order every recorded hash used."""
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

    def read_table(self, table):
        """(columns, rows sorted by primary key, primary key) as stored, before any shape mapping."""
        columns = [c for c, _t in self.columns[table]]
        types = [t for _c, t in self.columns[table]]
        keys = self.keys.get(table) or columns
        raw = self.query("SELECT %s FROM %s" % (", ".join(mysql_identifier(c) for c in columns),
                                                mysql_identifier(table)))
        rows = [tuple(mysql_value(v, types[i], table, columns[i]) for i, v in enumerate(row)) for row in raw]
        positions = [columns.index(k) for k in keys]
        rows.sort(key=lambda row: tuple(binary_order_key(row[i]) for i in positions))
        return columns, rows, keys

    def collect(self, form, registry_path, exclusions):
        """Every content table in the current model's shape, in fill order, the excluded rows left out."""
        source = shape_source(lambda: self.query("SELECT id, internal_name FROM maps"), form)
        raw = {table: self.read_table(table) for table in self.present
               if table not in EXCLUDED and not table.startswith(SCHEMATA_TABLE_PREFIX)}
        raw = split_gameobject_catalog(raw, registry_path)
        self.table_keys = {table: keys for table, (_c, _r, keys) in raw.items()}
        tables = []
        for table in order_present(list(raw)):
            columns, rows, _keys = raw[table]
            tables.append((table,) + adapt(source, table, columns, rows))
        return exclude_rows(tables, self.table_keys, exclusions)

    def primary_keys(self, tables):
        return {table: self.table_keys[table] for table, _c, _r in tables}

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


def write_merge_seed(out_path, release, digest, name_digest, tables, primary_keys, self_references, exclusions):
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
    for table in sorted(exclusions):
        out.write("-- left out of the source (--exclude-rows): %s %s\n"
                  % (table, ", ".join(str(i) for i in sorted(exclusions[table]))))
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
    parser = argparse.ArgumentParser(description="regenerate the world schema's seed data migration")
    parser.add_argument("--mysql", required=True, metavar="SCHEMA",
                        help="the MySQL schema to read the content from, e.g. hb_world")
    parser.add_argument("--mysql-host", default=None)
    parser.add_argument("--mysql-port", default=None, type=int)
    parser.add_argument("--mysql-user", default=None)
    parser.add_argument("--mysql-password", default=None,
                        help="prefer HB_DB_PASSWORD or --config; a flag shows in the process list")
    parser.add_argument("--config", default=DEFAULT_CONFIG,
                        help="json whose \"database\" block supplies host/port/user/password")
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
    parser.add_argument("--object-registry", default=DEFAULT_OBJECT_REGISTRY,
                        help="object_registry.json, read only to split an old-shape gameobjects table")
    parser.add_argument("--exclude-rows", action="append", default=[], metavar="TABLE=ID[,ID...]",
                        help="leave these rows (by primary key, after the shape mapping) out of the seed and hash")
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

    source = mysql_source(mysql_credentials(args), args.mysql)
    label = "mysql %s" % args.mysql
    exclusions = parse_exclusions(args.exclude_rows)

    if args.hash_names:
        tables = source.collect(FORM_NAME, args.object_registry, exclusions)
        source.close()
        report(tables, "content sha256 (name form)", label)
        return

    tables = source.collect(FORM_ID, args.object_registry, exclusions)
    self_references = {table: source.self_references(table) for table, _c, _r in tables}
    self_references = {table: refs for table, refs in self_references.items() if refs}
    primary_keys = source.primary_keys(tables)
    inbound = {table: source.inbound_references(table) for table in MERGE_DELETE_FIRST}
    name_digest = None if args.hash else content_hash(source.collect(FORM_NAME, args.object_registry, exclusions))
    source.close()

    digest = report(tables, "content sha256", label)
    if args.hash:
        return
    print("content sha256 (name form) %s" % name_digest)

    release = args.release if args.release else sql_release()
    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    for table, referrers in inbound.items():
        if referrers:
            sys.exit("%s is emptied whole by the merge form, but %s point at it - it has to be "
                     "merged instead (drop it from MERGE_DELETE_FIRST)" % (table, ", ".join(referrers)))
    statements = write_merge_seed(args.out, release, digest, name_digest, tables, primary_keys, self_references,
                                  exclusions)
    print("%d statement(s), %d bytes -> %s" % (statements, os.path.getsize(args.out), args.out))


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
