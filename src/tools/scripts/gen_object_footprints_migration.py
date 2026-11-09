"""gen_object_footprints_migration.py - turn the authored object footprints into a world data migration.

The footprint editor's file (stage/server/db/world/authoring/object_footprints.json, HB-0321) is the source of
truth for which tiles each object type blocks. The server reads gameobject_footprints, so a data migration has to
carry the rows, and this writes it - the migration is generated, never hand-written.

    python src/tools/scripts/gen_object_footprints_migration.py --mysql <schema> --out stage/server/db/world/data/NNNN_object_footprints.sql
    python src/tools/scripts/gen_object_footprints_migration.py --mysql <schema> --out <scratch file> --replace   (a re-run check)

WHAT IT WRITES. One data migration (no baseline marker): DELETE FROM gameobject_footprints, then the INSERTs of
every tile of every entry - reviewed or not (the user applied the drafts, HB-0321). The replace form is what makes a
LATER re-export work under append-only: re-export the editor's JSON, run this with the next unused NNNN, and the new
file replaces the whole table; the old file stays on disk, untouched, and runs first on a fresh schema.

THE HEADER HASH (README rule, HB-0331). The file states the content hash of the world AFTER it runs. --mysql names
a schema that holds the content before it (a fresh schema that ran the newest baseline and every file up to the
previous one); the script reads it in one consistent snapshot, checks it against the previous file's own
'-- content sha256:' header, swaps the footprints for the JSON's, and hashes with the same code as
extract_world_seed.py --hash / --hash-names. It is read-only: nothing is written to MySQL.

CHECKS. Every gameobject_id must be a catalog row of that schema, every offset an integer inside the model's
bounds (+-gameobject_footprint_offset_limit, read from src/schema/models/models.h) and a tile may not repeat in
one entry - each stops the run naming the entry. The same bounds are CHECKs on the table, so a bad value would
otherwise surface as a failed boot rather than here.

DETERMINISTIC. Rows are in primary-key order (gameobject_id, dx, dy), so the same JSON and the same base content
give the same bytes. No default output and no overwrite without --replace, as extract_world_seed.py.
"""

import argparse
import io
import json
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import extract_world_seed as seed  # noqa: E402

DEFAULT_FOOTPRINTS = os.path.join(seed.REPO, "stage", "server", "db", "world", "authoring", "object_footprints.json")
DATA_DIRECTORY = os.path.join(seed.REPO, "stage", "server", "db", "world", "data")
MODELS_HEADER = os.path.join(seed.REPO, "src", "schema", "models", "models.h")
TABLE = "gameobject_footprints"
FORMAT_VERSION = 1
MIGRATION_NAME = re.compile(r"^(\d{4})_[a-z0-9_]+\.sql$")


def offset_limit():
    with open(MODELS_HEADER, encoding="utf-8") as handle:
        text = handle.read()
    match = re.search(r"gameobject_footprint_offset_limit\s*=\s*(\d+)", text)
    if not match:
        sys.exit("could not read gameobject_footprint_offset_limit from %s" % MODELS_HEADER)
    return int(match.group(1))


def read_footprints(path, catalog_ids):
    """(rows sorted by key, entry count) from the authored JSON: every tile of every entry."""
    with open(path, encoding="utf-8") as handle:
        document = json.load(handle)
    if document.get("version") != FORMAT_VERSION:
        sys.exit("%s: version %r, this script reads %d" % (path, document.get("version"), FORMAT_VERSION))
    limit = offset_limit()
    rows = set()
    seen = set()
    for entry in document["objects"]:
        object_id = entry["gameobject_id"]
        if object_id in seen:
            sys.exit("object_footprints.json lists gameobject_id %r twice" % object_id)
        seen.add(object_id)
        if object_id not in catalog_ids:
            sys.exit("gameobject_id %r is not a gameobjects.id of the base schema" % object_id)
        tiles = set()
        for tile in entry["tiles"]:
            if len(tile) != 2 or not all(isinstance(v, int) and not isinstance(v, bool) for v in tile):
                sys.exit("gameobject_id %r: tile %r is not [dx, dy] of integers" % (object_id, tile))
            if abs(tile[0]) > limit or abs(tile[1]) > limit:
                sys.exit("gameobject_id %r: tile %r is outside +-%d" % (object_id, tile, limit))
            if tuple(tile) in tiles:
                sys.exit("gameobject_id %r: tile %r repeats" % (object_id, tile))
            tiles.add(tuple(tile))
        rows.update((object_id, dx, dy) for dx, dy in tiles)
    return sorted(rows), len(document["objects"])


def with_footprints(tables, rows):
    """`tables` with gameobject_footprints holding `rows`, in the table's own column order."""
    out = []
    for table, columns, current in tables:
        if table == TABLE:
            if columns != seed.FOOTPRINT_COLUMNS:
                sys.exit("%s columns are %r, not %r" % (TABLE, columns, seed.FOOTPRINT_COLUMNS))
            current = list(rows)
        out.append((table, columns, current))
    return out


def previous_header(out_path):
    """The '-- content sha256:' of the newest migration in the world data directory numbered below --out."""
    directory = DATA_DIRECTORY
    own = MIGRATION_NAME.match(os.path.basename(out_path))
    if not own:
        sys.exit("--out %r is not NNNN_<snake_case>.sql" % os.path.basename(out_path))
    below = sorted(name for name in os.listdir(directory)
                   if MIGRATION_NAME.match(name) and name[:4] < own.group(1))
    if not below:
        return None, None
    with open(os.path.join(directory, below[-1]), encoding="utf-8") as handle:
        leading = []
        for line in handle:
            if not line.startswith("--"):
                break
            leading.append(line)
    match = re.search(r"^-- content sha256: ([0-9a-f]{64})$", "".join(leading), re.MULTILINE)
    return below[-1], match.group(1) if match else None


def write_migration(out_path, release, digest, name_digest, rows, entries, notes):
    out = io.StringIO()
    out.write("-- release: %s\n" % release)
    out.write("-- content sha256: %s\n" % digest)
    out.write("-- content sha256 (name form): %s\n" % name_digest)
    out.write("-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh\n")
    out.write("-- baseline + every file up to this one)\n")
    out.write("-- HB-0321: the blocked tiles of every object type, from the footprint editor's file\n")
    out.write("-- stage/server/db/world/authoring/object_footprints.json: %d entries, %d tiles (offsets from the\n"
              % (entries, len(rows)))
    out.write("-- placement; a type with none blocks nothing). Every entry counts, reviewed or not - the user applied\n")
    out.write("-- the drafts. Generated by src/tools/scripts/gen_object_footprints_migration.py, DO NOT HAND-EDIT.\n")
    out.write("-- It REPLACES the table, so a later re-export is a NEW file doing the same: this one is never edited.\n")
    for note in notes:
        out.write("-- %s\n" % note)
    out.write("DELETE FROM `%s`;\n" % TABLE)
    names = ", ".join(seed.mysql_identifier(c) for c in seed.FOOTPRINT_COLUMNS)
    for start in range(0, len(rows), seed.ROWS_PER_STATEMENT):
        batch = rows[start:start + seed.ROWS_PER_STATEMENT]
        out.write("INSERT INTO `%s` (%s) VALUES\n" % (TABLE, names))
        out.write(",\n".join("\t(%d, %d, %d)" % row for row in batch))
        out.write(";\n")
    with open(out_path, "w", encoding="utf-8", newline="\n") as handle:
        handle.write(out.getvalue())


def main():
    parser = argparse.ArgumentParser(description="generate the world object-footprints data migration")
    parser.add_argument("--mysql", required=True, metavar="SCHEMA",
                        help="a schema holding the content BEFORE this migration (read only)")
    parser.add_argument("--mysql-host", default=None)
    parser.add_argument("--mysql-port", default=None, type=int)
    parser.add_argument("--mysql-user", default=None)
    parser.add_argument("--mysql-password", default=None)
    parser.add_argument("--config", default=seed.DEFAULT_CONFIG)
    parser.add_argument("--footprints", default=DEFAULT_FOOTPRINTS, help="the authored object_footprints.json")
    parser.add_argument("--out", required=True, help="the migration to write, the next unused NNNN_<name>.sql")
    parser.add_argument("--note", action="append", default=[], metavar="TEXT",
                        help="a line of the header saying WHY this export differs (repeatable, ASCII)")
    parser.add_argument("--release", default=None, help="default: sql_release from version.h")
    parser.add_argument("--drop-type", action="append", default=[], type=int, metavar="ID",
                        help="a gameobject type whose footprints this file may delete (repeatable)")
    parser.add_argument("--replace", action="store_true",
                        help="overwrite --out - only a scratch file or one not applied anywhere")
    args = parser.parse_args()
    for note in args.note:
        if not note.isascii() or "\n" in note:
            sys.exit("--note must be one line of ASCII: %r" % note)

    if os.path.exists(args.out) and not args.replace:
        sys.exit("%s already exists - a migration that has run is frozen; write the next unused number, or "
                 "--replace for a scratch file" % args.out)

    source = seed.mysql_source(seed.mysql_credentials(args), args.mysql)
    id_tables = source.collect(seed.FORM_ID, seed.DEFAULT_OBJECT_REGISTRY, {})
    name_tables = source.collect(seed.FORM_NAME, seed.DEFAULT_OBJECT_REGISTRY, {})
    source.close()

    catalog = {row[0] for table, _c, rows in id_tables if table == "gameobjects" for row in rows}
    rows, entries = read_footprints(args.footprints, catalog)

    # No silent drops (HB-0756): this file REPLACES the table, so a type the base holds and the JSON lacks would vanish.
    base_types = {row[0] for table, _c, table_rows in id_tables if table == TABLE for row in table_rows}
    dropped = sorted(base_types - {row[0] for row in rows})
    unlisted = [t for t in dropped if t not in args.drop_type]
    if unlisted:
        sys.exit("the base schema holds footprints for types %r that the JSON does not list - this file would delete "
                 "them. Add them to object_footprints.json, or name an intended removal with --drop-type"
                 % unlisted)

    previous_name, previous_hash = previous_header(args.out)
    base = seed.content_hash(id_tables)
    emptied = seed.content_hash(with_footprints(id_tables, []))
    if previous_hash is None:
        # Hand-authored migrations need not state the world hash; --mysql is then the only witness of the base.
        print("note: %s states no '-- content sha256:'; the base is not checked against a predecessor hash"
              % previous_name)
    elif previous_hash not in (base, emptied):
        sys.exit("%s is not the content before this file: its hash %s matches neither %s as it is nor with the "
                 "footprints emptied (%s) - use a fresh schema that ran the baseline and every file up to %s"
                 % (args.mysql, base, previous_name, previous_hash, previous_name))

    digest = seed.content_hash(with_footprints(id_tables, rows))
    name_digest = seed.content_hash(with_footprints(name_tables, rows))
    release = args.release if args.release else seed.sql_release()
    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    write_migration(args.out, release, digest, name_digest, rows, entries, args.note)
    print("%d entries, %d tiles; base matches %s" % (entries, len(rows), previous_name))
    print("content sha256 %s" % digest)
    print("content sha256 (name form) %s" % name_digest)
    print("%d bytes -> %s" % (os.path.getsize(args.out), args.out))


if __name__ == "__main__":
    main()
