"""db_snapshot.py - MySQL schema snapshots, the companion to backup.py (which is file-only; plan
.claude/design/plans/completed/mysql_transition.md sect. 5.6). For hand work: take one
before touching a schema, restore it to roll back.

    python db_snapshot.py save    --label <name> --schemas <schema...>
    python db_snapshot.py list
    python db_snapshot.py restore --set <set-name> --schema <target> [--from <dumped schema>] [--force]
    python db_snapshot.py orphans --schema <schema>
    python db_snapshot.py selftest
    (every action takes --db-config <json> for the "database" block; default bin/server/worldserver.json)

A set is <repo>\\.claude\\.backups\\<yyyyMMdd-HHmmss>-<label>\\ - the same naming and folder as backup.py, so
`backup.py list` shows it and `backup.py purge --set <name>` removes it (and the 48-hour purge rule covers it).
Each schema is dumped to mysql\\<schema>.sql by
  mysqldump --single-transaction --routines --triggers --set-gtid-purged=OFF
(one consistent InnoDB snapshot per schema, no CREATE DATABASE / USE, so it restores under any name).
manifest.txt lines are "MYSQL|<schema>|mysql\\<schema>.sql"; backup.py restore ignores them, since a schema is
restored here, never as a file.

RESTORE is for a local DEV server only (HB-0141). The schema names are the same in every channel, so a name
cannot tell DEV from PROD; the server and each schema's database_environment stamp do. A restore is refused -
and --force does not override it - when:
  * the connection's host is not loopback (a remote server may be TEST or PROD);
  * the target's stamp, or the dump's own stamp, names a channel other than DEV;
  * the target holds tables but no stamp (an hb_verify_ scratch target is exempt from this one);
  * the target is a retired hb_prod_* name.
Beyond that it refuses an existing target that holds tables unless --force (the dump's DROP TABLE IF EXISTS
replaces the tables it holds; tables it does not hold are left). An hb_verify_ target's session runs
sql_log_bin = 0.

AFTER a restore the foreign keys are checked for orphan rows (HB-0142): the dump replays FOREIGN_KEY_CHECKS = 0,
so a restored set can hold a row whose parent is gone. Every key that starts or ends in the restored schema is
read from information_schema and each child row is looked up in its parent, none hardcoded. Orphans make the
restore fail (it has already been applied); a parent table that does not exist is reported, not failed.
`orphans` runs the same read-only check on any schema.
"""

import argparse
import re
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import backup  # noqa: E402
import db_schemas  # noqa: E402
from db_schemas import DbError, invoke_mysql  # noqa: E402

DUMP_FOLDER = "mysql"
SET_STAMP_FORMAT = "%Y%m%d-%H%M%S"
LABEL_PATTERN = re.compile(r"^[A-Za-z0-9_.-]+$")
# A restore only ever targets this channel; the stamp table and the pattern for a dump's stamp rows are
# Schemata's database_environment (id, channel, created_at).
ALLOWED_CHANNEL = "DEV"
STAMP_TABLE = "database_environment"
STAMP_TUPLE_PATTERN = re.compile(r"\(\d+,'([^']*)',-?\d+\)")
# Hosts a DEV server can be reached on; any other host may be TEST or PROD.
LOOPBACK_HOSTS = ("127.0.0.1", "localhost", "::1")
# The retired per-channel name, kept refused in case an old dump or habit names one.
LEGACY_PROD_PATTERN = re.compile(r"^hb_prod_")
# Scratch schemas: a restore into one must use a name the sweep (db_schemas.VERIFY_NAME_PATTERN) can drop.
VERIFY_PREFIX = "hb_verify_"
# All lower case: the server lowercases names (lower_case_table_names = 1) and the facade admits [a-z0-9_].
SCHEMA_PATTERN = re.compile(r"^[a-z0-9_]+$")
CREATE_DATABASE = "CREATE DATABASE {} CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_bin"
CREATE_DATABASE_IF_MISSING = "CREATE DATABASE IF NOT EXISTS {} CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_bin"


def assert_schema_name(name: str) -> None:
	if not SCHEMA_PATTERN.match(name):
		raise DbError(f"refusing schema name '{name}'")


def get_dump_channels(path) -> list:
	"""The channels named by the stamp rows in a dump (an empty list when the dump holds no stamp table)."""
	channels = []
	insert = f"INSERT INTO `{STAMP_TABLE}` VALUES"
	with open(path, "r", encoding="utf-8", errors="replace", newline="") as handle:
		for line in handle:
			if line.startswith(insert):
				channels += STAMP_TUPLE_PATTERN.findall(line)
	return channels


def get_schema_stamps(schema: str, connection: dict) -> list:
	"""The channels stamped in a schema (an empty list when it has no stamp table, or does not exist)."""
	has = int(invoke_mysql(f"SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA = '{schema}' AND TABLE_NAME = '{STAMP_TABLE}'",
		connection=connection)[0])
	if has == 0:
		return []
	return invoke_mysql(f"SELECT channel FROM {STAMP_TABLE} ORDER BY id", schema=schema, connection=connection)


def get_restore_refusal(schema, server_host, tables, stamps, dump_channels):
	"""Why a restore into schema must not run, or None. Pure: no server. --force never overrides this."""
	if LEGACY_PROD_PATTERN.search(schema):
		return "a hb_prod_* schema is never restored by this tool"
	if schema.startswith(VERIFY_PREFIX) and not db_schemas.VERIFY_NAME_PATTERN.match(schema):
		return f"a {VERIFY_PREFIX}* name must match {db_schemas.VERIFY_NAME_PATTERN.pattern}, or the stale-schema sweep can never drop it (HB-0599)"
	if server_host.lower() not in LOOPBACK_HOSTS:
		return f"the server is '{server_host}', not a local DEV server - a remote server may be TEST or PROD"
	for channel in dump_channels:
		if channel != ALLOWED_CHANNEL:
			return f"the dump is stamped for the '{channel}' channel, this tool restores {ALLOWED_CHANNEL} only"
	for channel in stamps:
		if channel != ALLOWED_CHANNEL:
			return f"the schema is stamped for the '{channel}' channel, this tool restores {ALLOWED_CHANNEL} only"
	if tables > 0 and len(stamps) == 0 and not db_schemas.VERIFY_NAME_PATTERN.match(schema):
		return f"it holds {tables} table(s) but no {STAMP_TABLE} stamp, so its channel is unknown"
	return None


def format_identifier(name: str) -> str:
	return "`" + name.replace("`", "``") + "`"


def get_orphan_rows(schema: str, connection: dict) -> list:
	"""Every foreign key that starts or ends in schema, each as (label, orphans): the number of child rows whose
	parent is missing (-1 when the parent table does not exist). Read-only. A row with a NULL key column is not
	checked, as the server does not."""
	keys = invoke_mysql(
		"SELECT k.TABLE_SCHEMA, k.TABLE_NAME, GROUP_CONCAT(k.COLUMN_NAME ORDER BY k.ORDINAL_POSITION), k.REFERENCED_TABLE_SCHEMA, "
		"k.REFERENCED_TABLE_NAME, GROUP_CONCAT(k.REFERENCED_COLUMN_NAME ORDER BY k.ORDINAL_POSITION) "
		"FROM information_schema.KEY_COLUMN_USAGE k WHERE k.REFERENCED_TABLE_SCHEMA IS NOT NULL "
		f"AND (k.TABLE_SCHEMA = '{schema}' OR k.REFERENCED_TABLE_SCHEMA = '{schema}') "
		"GROUP BY k.TABLE_SCHEMA, k.TABLE_NAME, k.CONSTRAINT_NAME, k.REFERENCED_TABLE_SCHEMA, k.REFERENCED_TABLE_NAME "
		"ORDER BY 1, 2, 4, 5", connection=connection)
	if not keys:
		return []
	parents = sorted({key.split("\t")[3] for key in keys})
	existing = invoke_mysql("SELECT CONCAT(TABLE_SCHEMA, '.', TABLE_NAME) FROM information_schema.TABLES WHERE TABLE_SCHEMA IN ('"
		+ "', '".join(parents) + "')", connection=connection)
	results = []
	selects = []
	for key in keys:
		child_schema, child_table, child_columns, parent_schema, parent_table, parent_columns = key.split("\t")
		child_list = child_columns.split(",")
		parent_list = parent_columns.split(",")
		label = f"{child_schema}.{child_table}({child_columns}) -> {parent_schema}.{parent_table}({parent_columns})"
		if f"{parent_schema}.{parent_table}" not in existing:
			results.append((label, -1))
			continue
		present = " AND ".join(f"c.{format_identifier(c)} IS NOT NULL" for c in child_list)
		joined = " AND ".join(f"p.{format_identifier(p)} = c.{format_identifier(c)}" for p, c in zip(parent_list, child_list))
		selects.append("SELECT (SELECT COUNT(*) FROM {0}.{1} c WHERE {2} AND NOT EXISTS (SELECT 1 FROM {3}.{4} p WHERE {5})) AS n, '{6}' AS label".format(
			format_identifier(child_schema), format_identifier(child_table), present,
			format_identifier(parent_schema), format_identifier(parent_table), joined, label.replace("'", "''")))
	if selects:
		# One mysql session for every key; each row carries its own label, so the order does not matter.
		for line in invoke_mysql(" UNION ALL ".join(selects), connection=connection):
			count, label = line.split("\t", 1)
			results.append((label, int(count)))
	return results


def assert_no_orphans(schema: str, connection: dict, out: list) -> None:
	"""Checks schema's keys, appends the printed lines to out, and raises when a row has no parent."""
	results = get_orphan_rows(schema, connection)
	orphaned = [r for r in results if r[1] > 0]
	unchecked = [r for r in results if r[1] < 0]
	out.append("orphan check on {0}: {1} foreign key(s) read, {2} checked, {3} orphaned, {4} not checkable".format(
		schema, len(results), len(results) - len(unchecked), len(orphaned), len(unchecked)))
	for label, _ in unchecked:
		out.append(f"  not checked (the parent table does not exist): {label}")
	for label, count in orphaned:
		out.append(f"  ORPHANS: {count} row(s) with no parent: {label}")
	if orphaned:
		raise DbError(f"orphan check on '{schema}': {len(orphaned)} foreign key(s) hold rows whose parent is missing (a restore, if one ran, has already been applied)")


def emit(lines) -> None:
	for line in lines:
		print(line)


def save_snapshot(label, schemas, connection) -> list:
	"""Dump each schema into a new set; returns the lines to print (the last is 'saved set: <name> ...')."""
	if not label:
		raise DbError("save requires --label")
	if not LABEL_PATTERN.match(label):
		raise DbError(f"label '{label}' must be letters, digits, '_', '-' or '.'")
	if not schemas:
		raise DbError("save requires --schemas")
	for name in schemas:
		assert_schema_name(name)
	set_name = f"{time.strftime(SET_STAMP_FORMAT)}-{label}"
	set_dir = backup.BACKUP_ROOT / set_name
	dump_dir = set_dir / DUMP_FOLDER
	dump_dir.mkdir(parents=True, exist_ok=True)
	manifest = []
	lines = []
	for name in schemas:
		target = dump_dir / f"{name}.sql"
		db_schemas.invoke_mysql_process("mysqldump.exe", ["--default-character-set=utf8mb4", "--single-transaction", "--routines",
			"--triggers", "--set-gtid-purged=OFF", f"--result-file={target}", name], connection)
		manifest.append(f"MYSQL|{name}|{DUMP_FOLDER}\\{name}.sql")
		lines.append("  {0} -> {1} ({2} bytes)".format(name, f"{DUMP_FOLDER}\\{name}.sql", target.stat().st_size))
	# UTF-8 with BOM and CRLF, as PowerShell's Out-File wrote it (and backup.py writes its own)
	with open(set_dir / backup.MANIFEST_NAME, "w", encoding="utf-8-sig", newline="") as handle:
		handle.write("".join(line + "\r\n" for line in manifest))
	lines.append(f"saved set: {set_name} ({len(schemas)} schema(s))")
	return lines


def show_snapshots() -> list:
	root = backup.BACKUP_ROOT
	sets = []
	if root.exists():
		sets = sorted((d for d in root.iterdir() if d.is_dir() and (d / DUMP_FOLDER).exists()), key=lambda d: d.name)
	if not sets:
		return ["(no schema snapshot sets)"]
	lines = []
	for directory in sets:
		dumps = ["{0} ({1} bytes)".format(f.stem, f.stat().st_size) for f in sorted((directory / DUMP_FOLDER).glob("*.sql"), key=lambda f: f.name)]
		lines.append("{0}  {1}".format(directory.name, ", ".join(dumps)))
	return lines


def restore_snapshot(set_name, schema, from_schema, force, connection, out=None) -> list:
	"""Restore a dump into schema; the lines to print go to out (and are returned), so they survive a raise."""
	lines = out if out is not None else []
	if not set_name:
		raise DbError("restore requires --set")
	if not schema:
		raise DbError("restore requires --schema (the schema to restore into)")
	assert_schema_name(schema)
	dump_dir = backup.BACKUP_ROOT / set_name / DUMP_FOLDER
	if not dump_dir.exists():
		raise DbError(f"no schema snapshot set: {set_name}")
	dumps = sorted(dump_dir.glob("*.sql"), key=lambda f: f.name)
	dump = None
	if from_schema:
		assert_schema_name(from_schema)
		dump = next((d for d in dumps if d.stem == from_schema), None)
	elif any(d.stem == schema for d in dumps):
		dump = next(d for d in dumps if d.stem == schema)
	elif len(dumps) == 1:
		dump = dumps[0]
	if dump is None:
		raise DbError("set {0} holds {1} - name the one to restore with --from".format(set_name, ", ".join(d.stem for d in dumps)))
	# The rules that need no server first, so a remote or PROD-stamped restore never even connects.
	dump_channels = get_dump_channels(dump)
	refusal = get_restore_refusal(schema, connection["host"], 0, [], dump_channels)
	if refusal is not None:
		raise DbError(f"refusing to restore into '{schema}': {refusal}")
	no_binlog = schema.startswith(VERIFY_PREFIX)
	tables = int(invoke_mysql(f"SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA = '{schema}'",
		connection=connection, no_binlog=no_binlog)[0])
	stamps = get_schema_stamps(schema, connection)
	refusal = get_restore_refusal(schema, connection["host"], tables, stamps, dump_channels)
	if refusal is not None:
		raise DbError(f"refusing to restore into '{schema}': {refusal}")
	if tables > 0 and not force:
		raise DbError(f"refusing to restore into '{schema}': it holds {tables} table(s) - pass --force to replace them")
	invoke_mysql(CREATE_DATABASE_IF_MISSING.format(f"`{schema}`"),
		connection=connection, allow_write=True, no_binlog=no_binlog)
	invoke_mysql(schema=schema, input_file=str(dump), connection=connection, allow_write=True, no_binlog=no_binlog)
	lines.append(f"restored {dump.stem} from set {set_name} into {schema}")
	assert_no_orphans(schema, connection, lines)
	return lines


def self_test(connection: dict) -> int:
	failures = 0

	def check(condition, what):
		nonlocal failures
		if condition:
			print(f"  pass  {what}")
		else:
			print(f"  FAIL  {what}")
			failures += 1

	def raises(function, *args, **kwargs):
		try:
			function(*args, **kwargs)
		except DbError as error:
			return str(error)
		return None

	def create_schema(name):
		invoke_mysql(CREATE_DATABASE.format(f"`{name}`"), connection=connection, allow_write=True, no_binlog=True)

	def saved_name(lines):
		return next(line for line in lines if line.startswith("saved set:")).split()[2]

	names = db_schemas.new_verify_schema_names("snaptst")
	source = names.world
	copy = names.player
	stamped = names.gamedata
	orphan_names = db_schemas.new_verify_schema_names("snaporp")
	scratch = [source, copy, stamped, orphan_names.world, orphan_names.player]
	set_name = None
	extra_sets = []
	try:
		create_schema(source)
		invoke_mysql(";\n".join([
			"CREATE TABLE parent (id BIGINT PRIMARY KEY, name VARCHAR(16) NOT NULL) COLLATE utf8mb4_0900_bin",
			"CREATE TABLE child (id BIGINT PRIMARY KEY, parent_id BIGINT NOT NULL, ratio DOUBLE NOT NULL, KEY ix (parent_id), CONSTRAINT fk_child_parent FOREIGN KEY (parent_id) REFERENCES parent (id) ON DELETE CASCADE) COLLATE utf8mb4_0900_bin",
			"CREATE TRIGGER trg_parent_lower BEFORE INSERT ON parent FOR EACH ROW SET NEW.name = LOWER(NEW.name)",
			"CREATE FUNCTION answer() RETURNS INT DETERMINISTIC RETURN 42",
			"INSERT INTO parent VALUES (1, 'CAFÉ'), (2, 'Two')",
			"INSERT INTO child VALUES (1, 1, 0.1), (2, 2, 1e-05)"]), schema=source, connection=connection, allow_write=True)

		saved = save_snapshot("snaptest", [source], connection)
		emit(f"  {line}" for line in saved)
		set_name = saved_name(saved)

		check(raises(restore_snapshot, set_name, "hb_prod_world", source, True, connection) is not None, "restore into hb_prod_world is refused")
		check(raises(restore_snapshot, set_name, source, source, False, connection) is not None, "restore over a non-empty schema needs --force")

		emit(f"  {line}" for line in restore_snapshot(set_name, copy, source, False, connection))
		probe = ("SELECT (SELECT GROUP_CONCAT(HEX(name) ORDER BY id) FROM parent), (SELECT GROUP_CONCAT(ratio ORDER BY id) FROM child), answer(), "
			"(SELECT COUNT(*) FROM information_schema.TRIGGERS WHERE TRIGGER_SCHEMA = DATABASE()), "
			"(SELECT COUNT(*) FROM information_schema.REFERENTIAL_CONSTRAINTS WHERE CONSTRAINT_SCHEMA = DATABASE())")
		before = " ".join(invoke_mysql(probe, schema=source, connection=connection))
		after = " ".join(invoke_mysql(probe, schema=copy, connection=connection))
		if before == after and re.search(r"42.*1.*1$", after):
			print(f"  pass  restored copy matches: rows, DOUBLEs, routine, trigger, foreign key ({after})")
		else:
			print(f"  FAIL  restored copy differs: source '{before}' copy '{after}'")
			failures += 1

		invoke_mysql("DELETE FROM child WHERE id = 2", schema=source, connection=connection, allow_write=True)
		restore_snapshot(set_name, source, source, True, connection)
		again = " ".join(invoke_mysql(probe, schema=source, connection=connection))
		if again == before:
			print("  pass  --force restore over the drifted source puts it back")
		else:
			print(f"  FAIL  --force restore left '{again}', expected '{before}'")
			failures += 1

		# HB-0141: the channel guard. The rules first, as pure cases (no server, no PROD to touch) ...
		verify_shaped = names.world
		cases = [
			("live schema on the local DEV server, stamped DEV", "hb_world", "127.0.0.1", 10, ["DEV"], ["DEV"], False),
			("an empty, unstamped target", "hb_world", "127.0.0.1", 0, [], ["DEV"], False),
			("localhost is a DEV host", "hb_world", "localhost", 10, ["DEV"], [], False),
			("::1 is a DEV host", "hb_world", "::1", 10, ["DEV"], [], False),
			("a scratch hb_verify_ target with tables and no stamp", verify_shaped, "127.0.0.1", 3, [], [], False),
			("a dump with no stamp table", "hb_world", "127.0.0.1", 10, ["DEV"], [], False),
			("a remote host", "hb_world", "db.example.com", 10, ["DEV"], ["DEV"], True),
			("a remote IP", "hb_world", "10.0.0.5", 0, [], [], True),
			("a target stamped PROD", "hb_world", "127.0.0.1", 10, ["PROD"], ["DEV"], True),
			("a target stamped TEST", "hb_world", "127.0.0.1", 10, ["TEST"], ["DEV"], True),
			("a target with a DEV and a PROD stamp row", "hb_world", "127.0.0.1", 10, ["DEV", "PROD"], [], True),
			("a lower-case channel is not DEV", "hb_world", "127.0.0.1", 10, ["dev"], [], True),
			("a dump stamped PROD into a DEV schema", "hb_world", "127.0.0.1", 10, ["DEV"], ["PROD"], True),
			("a dump stamped PROD into an empty target", "hb_world", "127.0.0.1", 0, [], ["PROD"], True),
			("a live schema holding tables but no stamp", "hb_player", "127.0.0.1", 4, [], ["DEV"], True),
			("a scratch target stamped PROD", verify_shaped, "127.0.0.1", 3, ["PROD"], [], True),
			("the retired hb_prod_world name", "hb_prod_world", "127.0.0.1", 0, [], ["DEV"], True),
			("a hb_verify_ name without a stamp the sweep can never drop", "hb_verify_hb0594_world", "127.0.0.1", 0, [], ["DEV"], True)]
		for what, case_schema, case_host, case_tables, case_stamps, case_dump, expect_refused in cases:
			reason = get_restore_refusal(case_schema, case_host, case_tables, case_stamps, case_dump)
			check((reason is not None) == expect_refused, "guard: {0} -> {1}".format(what, "refused" if expect_refused else "allowed"))

		# ... then against the server: a scratch schema stamped PROD refuses a --force restore and keeps its
		# tables, and a dump taken from it is refused as a source.
		create_schema(stamped)
		invoke_mysql(";\n".join([
			"CREATE TABLE database_environment (id BIGINT PRIMARY KEY, channel VARCHAR(16) NOT NULL, created_at BIGINT NOT NULL) COLLATE utf8mb4_0900_bin",
			"INSERT INTO database_environment VALUES (1, 'PROD', 1)",
			"CREATE TABLE keepme (id BIGINT PRIMARY KEY) COLLATE utf8mb4_0900_bin",
			"INSERT INTO keepme VALUES (7)"]), schema=stamped, connection=connection, allow_write=True)
		check(",".join(get_schema_stamps(stamped, connection)) == "PROD", "Get-SchemaStamps reads the PROD stamp of the scratch schema")
		message = raises(restore_snapshot, set_name, stamped, source, True, connection) or ""
		kept = invoke_mysql("SELECT (SELECT COUNT(*) FROM keepme), (SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA = DATABASE())",
			schema=stamped, connection=connection)[0]
		check("stamped for the 'PROD' channel" in message and kept == "1\t2", f"a -Force restore into a schema stamped PROD is refused and leaves it alone ({kept})")

		saved = save_snapshot("snapprod", [stamped], connection)
		prod_set = saved_name(saved)
		extra_sets.append(prod_set)
		dump_path = backup.BACKUP_ROOT / prod_set / DUMP_FOLDER / f"{stamped}.sql"
		check(",".join(get_dump_channels(dump_path)) == "PROD", "Get-DumpChannels reads the PROD stamp out of a real mysqldump file")
		source_dump = backup.BACKUP_ROOT / set_name / DUMP_FOLDER / f"{source}.sql"
		check(len(get_dump_channels(source_dump)) == 0, "Get-DumpChannels finds nothing in a dump without a stamp table")
		message = raises(restore_snapshot, prod_set, orphan_names.world, stamped, False, connection) or ""
		created = invoke_mysql(f"SELECT COUNT(*) FROM information_schema.SCHEMATA WHERE SCHEMA_NAME = '{orphan_names.world}'", connection=connection)[0]
		check("dump is stamped for the 'PROD' channel" in message and created == "0", "a dump stamped PROD is refused into a fresh target before anything is created")

		# HB-0142: the orphan check. A parent schema and a child schema with real cross-schema keys (one
		# composite), rows a server would have refused inserted with the checks off, as a restore does.
		parent = orphan_names.world
		child = orphan_names.player
		create_schema(parent)
		create_schema(child)
		invoke_mysql(";\n".join([
			"CREATE TABLE owner (id BIGINT PRIMARY KEY, sub BIGINT NOT NULL, UNIQUE KEY ux (id, sub)) COLLATE utf8mb4_0900_bin",
			"INSERT INTO owner VALUES (1, 10), (2, 20)"]), schema=parent, connection=connection, allow_write=True)
		invoke_mysql(";\n".join([
			"SET FOREIGN_KEY_CHECKS = 0",
			f"CREATE TABLE pair (id BIGINT PRIMARY KEY, a BIGINT NULL, b BIGINT NULL, KEY ix (a, b), CONSTRAINT fk_pair FOREIGN KEY (a, b) REFERENCES `{parent}`.owner (id, sub)) COLLATE utf8mb4_0900_bin",
			f"CREATE TABLE single (id BIGINT PRIMARY KEY, owner_id BIGINT NOT NULL, KEY ix (owner_id), CONSTRAINT fk_single FOREIGN KEY (owner_id) REFERENCES `{parent}`.owner (id)) COLLATE utf8mb4_0900_bin",
			f"CREATE TABLE lost (id BIGINT PRIMARY KEY, gone_id BIGINT NOT NULL, KEY ix (gone_id), CONSTRAINT fk_lost FOREIGN KEY (gone_id) REFERENCES `{parent}`.gone (id)) COLLATE utf8mb4_0900_bin",
			"INSERT INTO pair VALUES (1, 1, 10), (2, 2, 20), (3, NULL, NULL), (4, 1, 99), (5, NULL, 10)",
			"INSERT INTO single VALUES (1, 1), (2, 77)",
			"INSERT INTO lost VALUES (1, 5)"]), schema=child, connection=connection, allow_write=True)
		pair_key = f"{child}.pair(a,b) -> {parent}.owner(id,sub)"
		single_key = f"{child}.single(owner_id) -> {parent}.owner(id)"
		lost_key = f"{child}.lost(gone_id) -> {parent}.gone(id)"
		for side in (child, parent):
			found = dict(get_orphan_rows(side, connection))
			side_name = "child" if side == child else "parent"
			check(len(found) == 3 and found.get(pair_key) == 1 and found.get(single_key) == 1 and found.get(lost_key) == -1,
				f"orphan check from the {side_name} side: composite key 1 orphan (NULL parts unchecked), single key 1 orphan, missing parent table not checkable")
		report = []
		thrown = raises(assert_no_orphans, child, connection, report) or ""
		check("2 foreign key" in thrown and "ORPHANS: 1 row" in "|".join(report), "Assert-NoOrphans reports the orphans and throws")
		invoke_mysql("DELETE FROM pair WHERE id = 4; DELETE FROM single WHERE id = 2", schema=child, connection=connection, allow_write=True)
		report = []
		thrown = raises(assert_no_orphans, child, connection, report)
		check(thrown is None and "0 orphaned, 1 not checkable" in "|".join(report),
			"with the orphan rows gone the check passes (the missing parent table is reported, not failed)")
	finally:
		left = [n for n in db_schemas.get_verify_schemas(connection) if n in scratch]
		if left:
			emit(f"  {line}" for line in db_schemas.remove_verify_schemas(left, connection))
		for name in [set_name] + extra_sets:
			if name:
				backup.purge(name)
	if failures:
		raise DbError(f"db_snapshot self-test: {failures} failure(s)")
	print("db_snapshot self-test: all passed")
	return 0


def main() -> int:
	parser = argparse.ArgumentParser(description="MySQL schema snapshots: save, list, restore, orphans, selftest.")
	parser.add_argument("action", choices=["save", "restore", "list", "orphans", "selftest"])
	parser.add_argument("--label")
	parser.add_argument("--schemas", nargs="*", default=[])
	parser.add_argument("--set", dest="set_name")
	parser.add_argument("--schema")
	parser.add_argument("--from", dest="from_schema")
	parser.add_argument("--force", action="store_true")
	parser.add_argument("--db-config")
	args = parser.parse_args()
	try:
		if args.action == "list":
			emit(show_snapshots())
			return 0
		connection = db_schemas.get_db_connection(config=args.db_config)
		if args.action == "save":
			emit(save_snapshot(args.label, args.schemas, connection))
		elif args.action == "orphans":
			if not args.schema:
				raise DbError("orphans requires --schema")
			assert_schema_name(args.schema)
			lines = []
			try:
				assert_no_orphans(args.schema, connection, lines)
			finally:
				emit(lines)
		elif args.action == "restore":
			lines = []
			try:
				restore_snapshot(args.set_name, args.schema, args.from_schema, args.force, connection, lines)
			finally:
				emit(lines)
		else:
			return self_test(connection)
	except DbError as error:
		print(f"FAIL: {error}", file=sys.stderr)
		return 1
	return 0


if __name__ == "__main__":
	sys.exit(main())
