"""carry_int_keys.py - the one-shot P1 carry of world.db's map references from names to ids.

P1 of the MySQL move (.claude/design/plans/mysql_transition.md 2.5, 5.7) turns three world.db
columns from a map NAME into a map ID. The live world.db cannot reach that shape through the
server's schema pass alone: database::open runs the schema pass BEFORE the data migrations, and the
rebuild of gameobjects fails on its new NOT NULL map_id (measured, working/.claude-working/sql/
c1_contract.md sect. 2). So the ids are filled in HERE, offline, first; one world-server boot with
--allow-destructive-schema then rebuilds the tables to the model and drops the name columns.

    python src/tools/scripts/carry_int_keys.py                 (= --dry-run: counts, writes nothing)
    python src/tools/scripts/carry_int_keys.py --apply
    python src/tools/scripts/carry_int_keys.py --data-dir <dir> --apply

WORLD ONLY. player.db and gamedata.db are not carried - the user ruled them throw-away for P1; the
PM backs them up, deletes them and the P1 build rebuilds them from the models. This script opens
<data-dir>/world.db and nothing else.

WHAT --apply DOES, per column in extract_world_seed.MAP_REFERENCES, in ONE transaction:

  * name column only (old shape):  ALTER TABLE ADD COLUMN <id> INTEGER (nullable, so SQLite takes
                                   it on a STRICT table with rows), then fill it by an exact join.
  * both columns (carried):        re-run the fill. It is idempotent, so a second --apply converges.
                                   A carried file whose ids disagree with its names was written to
                                   after the carry; it is refused, and the backup set is the fix.
  * id column only (rebuilt):      skip it and say so.
  * neither:                       refuse.

  The fill is `UPDATE t SET <id> = (SELECT id FROM maps WHERE internal_name = t.<name> COLLATE
  BINARY)`. A name that matches only case-insensitively is UNRESOLVED; any unresolved row is printed
  (key + name), the transaction rolls back and the exit is non-zero. Nothing is guessed.

  Then, still inside the transaction, the name-form content hash (extract_world_seed --hash-names)
  is taken again - in the carried shape it maps every NEW id back to a name and checks it against
  the row's own name - and must equal the hash taken at the start, or the carry rolls back. After
  the commit: PRAGMA foreign_key_check must be empty and integrity_check 'ok'.

  It NEVER drops a name column: it leaves the "carried" shape (both columns), which an ordinary boot
  refuses by name, so a server cannot half-apply the reshape.

IT REFUSES TO RUN while a server can hold the file: if worldserver.exe or loginserver.exe is
running, if world.db or its -wal / -shm is open in any process (an exclusive open is refused), or if
BEGIN IMMEDIATE cannot take the write lock at once. The file is opened normally - never a copied
file, never immutable=1 - because the -wal sidecar can hold rows the main file does not.

Retired at P6 with the SQLite files.
"""

import argparse
import os
import sqlite3
import subprocess
import sys

# The extractor sits beside this script and owns the hash and the column list. Importing it must
# not leave a __pycache__ in src/.
sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import extract_world_seed as seed  # noqa: E402

REPO = seed.REPO
DEFAULT_DATA_DIR = os.path.join(REPO, "bin", "server", "data")
WORLD_FILE = "world.db"
SIDECARS = ("-wal", "-shm")
SERVER_PROCESSES = ("worldserver.exe", "loginserver.exe")
PARENT_TABLE = "maps"
PARENT_KEY = "id"
PARENT_NAME = "internal_name"

# A lock that is not free at once means something else is writing: refuse rather than wait.
NO_LOCK_WAIT_SECONDS = 0

# Win32 values for the exclusive-open probe (CreateFileW).
GENERIC_READ = 0x80000000
NO_SHARING = 0
OPEN_EXISTING = 3
FILE_ATTRIBUTE_NORMAL = 0x80
ERROR_FILE_NOT_FOUND = 2
ERROR_SHARING_VIOLATION = 32

SHAPE_OLD = "old (name only)"
SHAPE_CARRIED = "carried (name + id)"
SHAPE_REBUILT = "rebuilt (id only)"


def refuse(message):
    sys.exit("REFUSED: " + message)


def running_servers():
    if os.name != "nt":
        return []
    listing = subprocess.run(["tasklist", "/FO", "CSV", "/NH"], capture_output=True, text=True,
                             errors="replace", check=False).stdout.lower()
    return [name for name in SERVER_PROCESSES if '"%s"' % name in listing]


def held_by_another_process(path):
    """True when some process has `path` open: an open that shares nothing is then refused."""
    if os.name != "nt":
        return False
    import ctypes
    from ctypes import wintypes
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel32.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, wintypes.LPVOID,
                                     wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
    kernel32.CreateFileW.restype = wintypes.HANDLE
    kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
    invalid = wintypes.HANDLE(-1).value
    handle = kernel32.CreateFileW(path, GENERIC_READ, NO_SHARING, None, OPEN_EXISTING,
                                  FILE_ATTRIBUTE_NORMAL, None)
    if handle == invalid:
        error = ctypes.get_last_error()
        if error == ERROR_FILE_NOT_FOUND:
            return False
        if error == ERROR_SHARING_VIOLATION:
            return True
        refuse("could not probe %s (Win32 error %d)" % (path, error))
    kernel32.CloseHandle(handle)
    return False


def refuse_if_held(world_path):
    servers = running_servers()
    if servers:
        refuse("%s running - stop the dev servers first (a server holds world.db and rewrites it)"
               % ", ".join(servers))
    for path in [world_path] + [world_path + suffix for suffix in SIDECARS]:
        if held_by_another_process(path):
            refuse("%s is open in another process - close whatever holds it" % path)


def column_names(connection, table):
    return [row[1] for row in connection.execute('PRAGMA table_info("%s")' % table).fetchall()]


def shape_of(connection, table, name_column, id_column):
    columns = column_names(connection, table)
    has_name = name_column in columns
    has_id = id_column in columns
    if has_name and has_id:
        return SHAPE_CARRIED
    if has_name:
        return SHAPE_OLD
    if has_id:
        return SHAPE_REBUILT
    refuse("%s holds neither %s nor %s - not a world.db this script knows" % (table, name_column, id_column))


def exact_parent(name_expression):
    return ("(SELECT p.%s FROM %s p WHERE p.%s = %s COLLATE BINARY)"
            % (PARENT_KEY, PARENT_TABLE, PARENT_NAME, name_expression))


def unresolved_rows(connection, table, name_column):
    """[(row id, name, case-insensitive match or None)] for names that do not resolve BINARY-exact."""
    rows = connection.execute(
        'SELECT t.id, t."%s" FROM "%s" t WHERE %s IS NULL ORDER BY t.id'
        % (name_column, table, exact_parent('t."%s"' % name_column))).fetchall()
    result = []
    for row_id, name in rows:
        near = connection.execute(
            "SELECT %s FROM %s WHERE lower(%s) = lower(?)" % (PARENT_NAME, PARENT_TABLE, PARENT_NAME),
            (name,)).fetchone()
        result.append((row_id, name, near[0] if near else None))
    return result


def print_unresolved(table, name_column, rows):
    for row_id, name, near in rows:
        why = "matches %r only case-insensitively" % near if near else "is not in maps"
        print("  UNRESOLVED %s row %d: %s %r %s" % (table, row_id, name_column, name, why))


def name_form_hash(connection):
    connection.row_factory = sqlite3.Row
    digest = seed.content_hash(seed.collect_tables(connection, seed.FORM_NAME))
    connection.row_factory = None
    return digest


def dry_run(world_path):
    connection = sqlite3.connect(seed.read_only_uri(world_path), uri=True)
    unresolved_total = 0
    print("dry run (read-only) <- %s" % world_path)
    for table, pairs in seed.MAP_REFERENCES.items():
        rows = connection.execute('SELECT count(*) FROM "%s"' % table).fetchone()[0]
        for name_column, id_column in pairs:
            shape = shape_of(connection, table, name_column, id_column)
            if shape == SHAPE_REBUILT:
                print("  %-14s %-14s -> %-14s %7d row(s)  %s: nothing to carry"
                      % (table, name_column, id_column, rows, shape))
                continue
            missing = unresolved_rows(connection, table, name_column)
            unresolved_total += len(missing)
            print("  %-14s %-14s -> %-14s %7d row(s)  %s: %d resolve, %d unresolved"
                  % (table, name_column, id_column, rows, shape, rows - len(missing), len(missing)))
            print_unresolved(table, name_column, missing)
    connection.close()

    snapshot = seed.snapshot(world_path)
    print("content sha256 (name form) %s" % seed.content_hash(seed.collect_tables(snapshot, seed.FORM_NAME)))
    snapshot.close()
    if unresolved_total:
        sys.exit("%d unresolved row(s) - --apply would refuse" % unresolved_total)
    print("dry run clean - --apply would carry every row")


def carry_column(connection, table, name_column, id_column):
    shape = shape_of(connection, table, name_column, id_column)
    if shape == SHAPE_REBUILT:
        print("  %-14s %-14s skipped: %s" % (table, id_column, shape))
        return 0
    if shape == SHAPE_OLD:
        connection.execute('ALTER TABLE "%s" ADD COLUMN "%s" INTEGER' % (table, id_column))
    updated = connection.execute(
        'UPDATE "%s" SET "%s" = %s' % (table, id_column, exact_parent('"%s"."%s"' % (table, name_column)))).rowcount
    missing = unresolved_rows(connection, table, name_column)
    print("  %-14s %-14s -> %-14s %s: %d row(s) filled, %d unresolved"
          % (table, name_column, id_column, shape, updated, len(missing)))
    print_unresolved(table, name_column, missing)
    return len(missing)


def apply(world_path):
    connection = sqlite3.connect(world_path, timeout=NO_LOCK_WAIT_SECONDS, isolation_level=None)
    try:
        connection.execute("BEGIN IMMEDIATE")
    except sqlite3.OperationalError as error:
        connection.close()
        refuse("could not take the write lock on %s at once (%s) - something else holds it" % (world_path, error))

    committed = False
    try:
        try:
            before = name_form_hash(connection)
        except SystemExit as error:
            # Only a carried file whose ids disagree with its own names gets here: something wrote
            # to it after the carry, so the backup is the known-good state, not a re-fill.
            raise RuntimeError("no name-form hash before the carry (%s) - restore the backup set and "
                               "carry again" % error.code)
        print("apply -> %s" % world_path)
        print("  name-form hash before: %s" % before)
        unresolved = 0
        for table, pairs in seed.MAP_REFERENCES.items():
            for name_column, id_column in pairs:
                unresolved += carry_column(connection, table, name_column, id_column)
        if unresolved:
            raise RuntimeError("%d unresolved row(s) - rolled back, nothing written" % unresolved)

        after = name_form_hash(connection)
        print("  name-form hash after:  %s" % after)
        if after != before:
            raise RuntimeError("the name-form hash moved (%s -> %s) - rolled back, nothing written" % (before, after))
        connection.execute("COMMIT")
        committed = True
    except RuntimeError as error:
        print("FAIL: %s" % error)
    finally:
        if not committed:
            connection.execute("ROLLBACK")
        connection.close()
    if not committed:
        sys.exit(1)

    check = sqlite3.connect(seed.read_only_uri(world_path), uri=True)
    violations = check.execute("PRAGMA foreign_key_check").fetchall()
    integrity = check.execute("PRAGMA integrity_check").fetchall()
    check.close()
    if violations or integrity != [("ok",)]:
        sys.exit("FAIL after commit: foreign_key_check %d row(s), integrity_check %r - restore the backup set"
                 % (len(violations), integrity[:5]))
    print("  committed; foreign_key_check empty, integrity_check ok")
    print("carried: world.db is now in the carried shape - boot the P1 world server once with "
          "--allow-destructive-schema to rebuild it")


def main():
    parser = argparse.ArgumentParser(description="P1 one-shot carry of world.db map names to map ids")
    parser.add_argument("--data-dir", default=DEFAULT_DATA_DIR, help="directory holding world.db")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--dry-run", action="store_true", help="report counts read-only (the default)")
    mode.add_argument("--apply", action="store_true", help="carry the ids, one transaction")
    args = parser.parse_args()

    world_path = os.path.join(os.path.abspath(args.data_dir), WORLD_FILE)
    if not os.path.exists(world_path):
        refuse("no world.db at %s" % world_path)
    refuse_if_held(world_path)
    if args.apply:
        apply(world_path)
    else:
        dry_run(world_path)


if __name__ == "__main__":
    main()
