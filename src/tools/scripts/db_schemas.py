"""db_schemas.py - MySQL schema helpers for the verify scripts and PM tools (plan
.claude/design/plans/completed/mysql_transition.md sect. 7). Import it (no side
effects on import):

    import db_schemas
    connection = db_schemas.get_db_connection()                  # bin/server/worldserver.json "database" block
    names = db_schemas.new_verify_schema_names("boot")           # .world / .player / .gamedata / .logistics, <= 43 chars
    db_schemas.remove_stale_verify_schemas(24, connection)       # returns the lines it would print
    db_schemas.invoke_mysql("SELECT 1", schema=names.world, connection=connection)   # READ-ONLY by default
    db_schemas.invoke_mysql("INSERT ...", schema=names.world, connection=connection, allow_write=True)
    db_schemas.remove_verify_schemas([names.logistics, names.gamedata, names.player, names.world], connection)

or run it to prove itself (creates and drops a throwaway hb_verify_ set):

    python src/tools/scripts/db_schemas.py --self-test [--config <json>]

or run one query from another process (the command-line form of invoke_mysql;
tab-separated rows on stdout as UTF-8, the error on stderr and exit 1):

    python src/tools/scripts/db_schemas.py --query "SELECT 1" [--schema hb_world] [--allow-write] [--input-file <sql>] [--config <json>]

RULES IT HOLDS (unchanged from the PowerShell original):
  * invoke_mysql is READ-ONLY unless the caller passes allow_write: the session runs SET SESSION
    TRANSACTION READ ONLY (the server refuses a write with error 1792), and query text that changes a
    server setting or undoes read-only is refused before it is sent (comments stripped first). An input_file
    script is never scanned, so it is refused unless allow_write. allow_write refuses hb_prod_ schemas.
  * a verify schema is hb_verify_<tag>_<UTC yyyymmdd>t<hhmmss>_{world,player,gamedata,logistics}, <tag> 1-7 of
    [a-z0-9], so at most 43 characters and ALL LOWER CASE.
  * ONE shape is ever dropped or swept: that name, or the DEV opt-in's copy of it
    (<name>__pd_<yyyymmdd>t<hhmmss>z, at most 64). The live schemas and any other name are refused before a
    single statement runs. A set drops logistics -> gamedata -> player -> world. The one other shape swept
    is a LIVE schema's DEV opt-in copy (hb_world__pd_<stamp>z), dropped once it is older than 48 h.
  * every session on an hb_verify_ schema, and every hb_verify_ drop, runs SET SESSION sql_log_bin = 0.
  * the password reaches mysql.exe through MYSQL_PWD in the CHILD's environment only.
  * credentials come from arguments, else HB_DB_USER / HB_DB_PASSWORD, else the "database" block of a
    worldserver.json-shaped file, read as the servers read it (server_config.py).
"""

import argparse
import datetime
import os
import re
import shutil
import subprocess
import sys
from collections import namedtuple
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import server_config  # noqa: E402

REPO_ROOT = Path(__file__).resolve().parents[3]
DEFAULT_CONFIG = REPO_ROOT / "bin" / "server" / "worldserver.json"
MYSQL_BIN = Path(r"C:\Program Files\MySQL\MySQL Server 8.4\bin")
DEFAULT_HOST = "127.0.0.1"
DEFAULT_PORT = 3306
# A script's tag: 7 characters keeps the longest name (_logistics) to 43, so the DEV destructive opt-in's copy
# (<name>__pd_<16-char stamp>) still fits MySQL's 64-character identifier.
VERIFY_TAG_PATTERN = re.compile(r"^[a-z0-9]{1,7}$")
VERIFY_MAX_NAME_LENGTH = 43
VERIFY_MAX_COPY_LENGTH = 64
STAMP_FORMAT = "%Y%m%dt%H%M%S"
# THE ONLY SHAPE managed here. Group 1 is the name's own stamp, which also dates its __pd_ copy (group 3).
VERIFY_NAME_PATTERN = re.compile(r"^hb_verify_[a-z0-9]{1,8}_(\d{8}t\d{6})_(world|player|gamedata|logistics)(__pd_\d{8}t\d{6}z)?$", re.ASCII)
# Drop order: gamedata points at player and world, player at world; logistics points at none.
VERIFY_DROP_ORDER = ("_logistics", "_gamedata", "_player", "_world")
# A LIVE schema's DEV opt-in copy (hb_world__pd_<stamp>z); group 1 is the copy's own stamp.
LIVE_COPY_PATTERN = re.compile(r"^hb_(?:world|player|gamedata|logistics)__pd_(\d{8}t\d{6})z$", re.ASCII)
LIVE_COPY_KEEP_HOURS = 48
STALE_HOURS = 24
READ_ONLY_ERROR_PATTERN = "ERROR 1792"
READ_ONLY_REFUSED_PATTERN = re.compile(
	r"\bSET\s+(GLOBAL|PERSIST|PERSIST_ONLY|@@GLOBAL|@@PERSIST)\b|\bREAD\s+WRITE\b|\b(transaction|tx)_read_only\b"
	r"|(^|;)\s*(FLUSH|KILL|RESET|SHUTDOWN|RESTART|INSTALL|UNINSTALL|PURGE|CLONE|SOURCE)\b"
	r"|\bINTO\s+(OUTFILE|DUMPFILE)\b|(^|;|\n)\s*\\", re.IGNORECASE)
# SQL comments are removed (replaced by a space) before matching, so SET/**/GLOBAL cannot hide a word break.
SQL_COMMENT_PATTERN = re.compile(r"/\*.*?\*/|--[ \t][^\n]*|#[^\n]*", re.DOTALL)
# The WRITE path never touches a production schema, by name or by a USE in the text.
PROD_SCHEMA_PATTERN = re.compile(r"\bhb_prod_", re.IGNORECASE)
SCHEMA_NAME_PATTERN = re.compile(r"^[a-z0-9_]+$")

SchemaNames = namedtuple("SchemaNames", ["world", "player", "gamedata", "logistics"])


class DbError(Exception):
	pass


def utc_now() -> datetime.datetime:
	return datetime.datetime.now(datetime.timezone.utc).replace(tzinfo=None)


def format_stamp(moment: datetime.datetime) -> str:
	return moment.strftime(STAMP_FORMAT)


def parse_stamp(text: str) -> datetime.datetime:
	return datetime.datetime.strptime(text, STAMP_FORMAT)


def get_mysql_tool(name: str) -> str:
	path = MYSQL_BIN / name
	if path.exists():
		return str(path)
	found = shutil.which(name)
	if found is None:
		raise DbError(f"{name} not found in {MYSQL_BIN} or on PATH")
	return found


def get_db_connection(config=None, host=None, port=0, user=None, password=None) -> dict:
	"""Host, port, user and password as a dict. The password is held, never printed."""
	config = config or DEFAULT_CONFIG
	# comments allowed, and <name>.local.json laid over the file, as the servers read it
	data = server_config.get_server_config(config)
	block = data.get("database") if isinstance(data, dict) else None
	result = {"host": DEFAULT_HOST, "port": DEFAULT_PORT, "user": None, "password": None}
	if block:
		if block.get("host"):
			result["host"] = str(block["host"])
		if block.get("port"):
			result["port"] = int(block["port"])
		if block.get("user"):
			result["user"] = str(block["user"])
		if block.get("password") is not None:
			result["password"] = str(block["password"])
	if os.environ.get("HB_DB_USER"):
		result["user"] = os.environ["HB_DB_USER"]
	if os.environ.get("HB_DB_PASSWORD") is not None:
		result["password"] = os.environ["HB_DB_PASSWORD"]
	if host:
		result["host"] = host
	if port and port > 0:
		result["port"] = port
	if user:
		result["user"] = user
	if password is not None:
		result["password"] = password
	if not result["user"] or result["password"] is None:
		raise DbError(f'no MySQL credentials: pass user/password, set HB_DB_USER/HB_DB_PASSWORD, or add a "database" block to {config}')
	return result


def assert_verify_name(name: str) -> None:
	match = VERIFY_NAME_PATTERN.match(name)
	if not match:
		raise DbError(f"refusing '{name}': only names matching {VERIFY_NAME_PATTERN.pattern} are managed here")
	limit = VERIFY_MAX_COPY_LENGTH if match.group(3) else VERIFY_MAX_NAME_LENGTH
	if len(name) > limit:
		raise DbError(f"refusing '{name}': {len(name)} characters, the limit is {limit}")


def new_verify_schema_names(script: str, utc_moment=None) -> SchemaNames:
	"""hb_verify_<tag>_<UTC yyyymmdd>t<hhmmss>_{world,player,gamedata,logistics}, all lower case. Creates nothing."""
	if not VERIFY_TAG_PATTERN.match(script):
		raise DbError(f"script tag '{script}' must be 1-7 lowercase letters or digits")
	prefix = f"hb_verify_{script}_{format_stamp(utc_moment or utc_now())}"
	names = SchemaNames(f"{prefix}_world", f"{prefix}_player", f"{prefix}_gamedata", f"{prefix}_logistics")
	for name in names:
		assert_verify_name(name)
	return names


def invoke_mysql_process(tool, arguments, connection, input_text=None, input_file=None) -> str:
	"""mysql.exe or mysqldump.exe with the password in the child's MYSQL_PWD only. Input is UTF-8 bytes:
	a string, a file, or both (the string first). Returns stdout; raises DbError on a non-zero exit."""
	command = [get_mysql_tool(tool), f"--host={connection['host']}", f"--port={connection['port']}",
		f"--user={connection['user']}"] + list(arguments)
	environment = dict(os.environ)
	environment["MYSQL_PWD"] = connection["password"]
	data = b""
	if input_text:
		data += input_text.encode("utf-8")
	if input_file:
		data += Path(input_file).read_bytes()
	process = subprocess.run(command, input=data, capture_output=True, env=environment,
		creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
	if process.returncode != 0:
		raise DbError(f"{tool} exited {process.returncode}: {process.stderr.decode('utf-8', 'replace').strip()}")
	return process.stdout.decode("utf-8", "replace")


def invoke_mysql(query=None, schema=None, input_file=None, connection=None, no_binlog=False, with_header=False, allow_write=False) -> list:
	"""Run SQL through mysql.exe --default-character-set=utf8mb4 and return the output lines (tab-separated,
	no header unless with_header). READ-ONLY unless allow_write: the session starts SET SESSION TRANSACTION
	READ ONLY, so the server refuses any write (error 1792), and query text that changes a server setting or
	turns read-only off is refused here (comments stripped first; client meta-commands, source and INTO OUTFILE
	too); input_file needs allow_write; allow_write refuses any hb_prod_ schema. An hb_verify_ schema, or no_binlog, runs SET SESSION sql_log_bin = 0."""
	if not query and not input_file:
		raise DbError("invoke_mysql needs query and/or input_file")
	if not allow_write and input_file:
		# A file runs after SET SESSION TRANSACTION READ ONLY and could undo it; the stricter choice is to not run
		# unscanned files read-only at all.
		raise DbError("invoke_mysql is read-only: refusing input_file - pass allow_write if it is meant")
	if not allow_write and query:
		# Both texts are scanned: stripping alone would let a '#' or '--' inside a string literal hide the rest of the line.
		refused = READ_ONLY_REFUSED_PATTERN.search(SQL_COMMENT_PATTERN.sub(" ", query)) or READ_ONLY_REFUSED_PATTERN.search(query)
		if refused:
			raise DbError(f"invoke_mysql is read-only: refusing '{refused.group(0).strip()}' - pass allow_write if it is meant")
	if allow_write:
		if (schema and PROD_SCHEMA_PATTERN.match(schema)) or (query and PROD_SCHEMA_PATTERN.search(query)):
			raise DbError("invoke_mysql refuses to write to an hb_prod_ schema (name or text); a production write is never made from this helper")
	if connection is None:
		connection = get_db_connection()
	arguments = ["--default-character-set=utf8mb4", "--batch"]
	if not with_header:
		arguments.append("--skip-column-names")
	if schema:
		if not SCHEMA_NAME_PATTERN.match(schema):
			raise DbError(f"refusing schema name '{schema}'")
		arguments.append(f"--database={schema}")
		if schema.startswith("hb_verify_"):
			no_binlog = True
	text = ""
	if no_binlog:
		text = "SET SESSION sql_log_bin = 0;\n"
	if not allow_write:
		text += "SET SESSION TRANSACTION READ ONLY;\n"
	if query:
		text += query.rstrip() + "\n"
		if not text.rstrip().endswith(";"):
			text = text.rstrip() + ";\n"
	try:
		output = invoke_mysql_process("mysql.exe", arguments, connection, input_text=text, input_file=input_file)
	except DbError as error:
		if not allow_write and READ_ONLY_ERROR_PATTERN in str(error):
			raise DbError(f"invoke_mysql is read-only and this statement writes - pass allow_write if it is meant. {error}") from error
		raise
	return [line for line in re.split(r"\r?\n", output) if line != ""]


def remove_verify_schemas(names, connection=None) -> list:
	"""DROP DATABASE IF EXISTS for each name, logistics -> gamedata -> player -> world. Anything not matching the
	verify shape is refused before a single drop runs. Returns the 'dropped <name>' lines."""
	names = list(names)
	for name in names:
		assert_verify_name(name)
	if connection is None:
		connection = get_db_connection()
	ordered = []
	for suffix in VERIFY_DROP_ORDER:
		ordered += sorted(n for n in names if n.endswith(suffix))
	ordered += sorted(n for n in names if n not in ordered)
	lines = []
	for name in ordered:
		invoke_mysql(f"DROP DATABASE IF EXISTS `{name}`", no_binlog=True, allow_write=True, connection=connection)
		lines.append(f"dropped {name}")
	return lines


def get_verify_schemas(connection=None) -> list:
	"""Every schema on the server whose name starts hb_verify_ (not all of them are the verify shape)."""
	return invoke_mysql("SHOW DATABASES LIKE 'hb\\_verify\\_%'", connection=connection)


def select_stale_verify_schemas(names, older_than_hours=STALE_HOURS, utc_moment=None, report=False) -> list:
	"""Of names, the verify-shaped ones whose UTC name stamp is older than older_than_hours. Anything not the
	verify shape is never selected; with report it is named on stderr. Pure: no server."""
	cutoff = (utc_moment or utc_now()) - datetime.timedelta(hours=older_than_hours)
	stale = []
	for name in names:
		match = VERIFY_NAME_PATTERN.match(name)
		if not match:
			if report:
				print(f"WARNING: schema '{name}' is not the verify shape - left alone", file=sys.stderr)
			continue
		if parse_stamp(match.group(1)) < cutoff:
			stale.append(name)
	return stale


def remove_stale_verify_schemas(older_than_hours=STALE_HOURS, connection=None) -> list:
	"""Drop every verify-shaped schema whose UTC name stamp is older than older_than_hours. Returns the lines
	to print. A name that is not the verify shape is reported and left alone - nothing is guessed."""
	if connection is None:
		connection = get_db_connection()
	stale = select_stale_verify_schemas(get_verify_schemas(connection), older_than_hours, report=True)
	if not stale:
		lines = [f"no verify schema older than {older_than_hours} h"]
	else:
		lines = remove_verify_schemas(stale, connection)
	return lines + remove_stale_live_copies(connection=connection)


def get_live_copies(connection=None) -> list:
	"""Every schema on the server whose name starts with a live schema's __pd_ copy prefix."""
	return invoke_mysql("SHOW DATABASES WHERE `Database` REGEXP '^hb_(world|player|gamedata|logistics)__pd_'", connection=connection)


def select_stale_live_copies(names, older_than_hours=LIVE_COPY_KEEP_HOURS, utc_moment=None) -> list:
	"""Of names, the live-copy-shaped ones whose UTC stamp is older than older_than_hours. Pure: no server."""
	cutoff = (utc_moment or utc_now()) - datetime.timedelta(hours=older_than_hours)
	stale = []
	for name in names:
		match = LIVE_COPY_PATTERN.match(name)
		if match and parse_stamp(match.group(1)) < cutoff:
			stale.append(name)
	return stale


def remove_stale_live_copies(older_than_hours=LIVE_COPY_KEEP_HOURS, connection=None) -> list:
	"""Drop each live schema's DEV opt-in copy older than older_than_hours. Returns the lines to print."""
	if connection is None:
		connection = get_db_connection()
	lines = []
	for name in select_stale_live_copies(get_live_copies(connection), older_than_hours):
		if not LIVE_COPY_PATTERN.match(name):
			raise DbError(f"refusing '{name}': not a live schema's __pd_ copy")
		invoke_mysql(f"DROP DATABASE IF EXISTS `{name}`", no_binlog=True, allow_write=True, connection=connection)
		lines.append(f"dropped {name} (destructive-boot copy older than {older_than_hours} h)")
	return lines


def self_test(config=None) -> int:
	connection = get_db_connection(config=config)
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

	names = new_verify_schema_names("selftst")
	check(len(names.logistics) <= 43, f"a 7-character tag keeps names <= 43 chars ({names.logistics}, {len(names.logistics)})")
	for tag in ("a_script_name_too_long", "ninechars", "eightchr", "Boot", "bo_ot"):
		check(raises(new_verify_schema_names, tag) is not None, f"tag '{tag}' is refused (tags are 1-7 of [a-z0-9])")
	copy = f"{names.gamedata}__pd_{format_stamp(utc_now())}z"
	match = VERIFY_NAME_PATTERN.match(copy)
	check(raises(assert_verify_name, copy) is None and len(copy) <= 64 and bool(match) and match.group(1) in names.gamedata,
		f"a __pd_ copy is managed and dated by its source's stamp ({len(copy)} chars)")

	protected = ["hb_world", "hb_player", "hb_gamedata", "hb_logistics", "hb_dev_world", "hb_test_world", "hb_prod_world",
		"hb_verify_world", "hb_verify_boot_world", "hb_verify_ninechars_20200101t000000_world",
		"hb_verify_boot_20200101t000000_world_x", "xhb_verify_boot_20200101t000000_world"]
	old = new_verify_schema_names("selftst", utc_now() - datetime.timedelta(hours=30))
	selected = select_stale_verify_schemas(protected + [old.world, names.world], 24)
	check(",".join(selected) == old.world, f"the sweep selects only the stale verify name out of {len(protected)} protected names + 2 verify names")

	now = utc_now()
	fresh_copy = "hb_world__pd_%sz" % format_stamp(now - datetime.timedelta(hours=1))
	stale_copy = "hb_player__pd_%sz" % format_stamp(now - datetime.timedelta(hours=LIVE_COPY_KEEP_HOURS + 1))
	copy_misses = ["hb_world", "hb_player", "hb_gamedata", f"{old.world}__pd_20200101t000000z", "hb_world__pd_20200101t000000",
		"xhb_world__pd_20200101t000000z", "hb_dev_world__pd_20200101t000000z"]
	copy_selected = select_stale_live_copies(copy_misses + [fresh_copy, stale_copy], utc_moment=now)
	check(",".join(copy_selected) == stale_copy,
		f"the live-copy sweep selects only the copy older than {LIVE_COPY_KEEP_HOURS} h out of {len(copy_misses)} near misses + 2 copies")
	for name in protected:
		matched = bool(VERIFY_NAME_PATTERN.match(name))
		refused = raises(remove_verify_schemas, [names.world, name], connection) is not None
		check((not matched) and refused, f"{name} is never matched and never dropped")

	created = [names.world, names.player, names.gamedata, names.logistics, old.world]
	try:
		for name in created:
			invoke_mysql(f"CREATE DATABASE `{name}` CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_bin", no_binlog=True, allow_write=True, connection=connection)
		listed = get_verify_schemas(connection)
		check(len([c for c in created if c in listed]) == 5, "five throwaway schemas created")

		invoke_mysql("CREATE TABLE t (id BIGINT PRIMARY KEY, s VARCHAR(16)) COLLATE utf8mb4_0900_bin; INSERT INTO t VALUES (1, 'caf\u00e9')",
			schema=names.world, connection=connection, allow_write=True)
		row = invoke_mysql("SELECT id, s, HEX(s), @@SESSION.sql_log_bin FROM t", schema=names.world, connection=connection)
		fields = row[0].split("\t") if row else []
		check(row == ["1\tcaf\u00e9\t636166C3A9\t0"], f"utf8mb4 round trip and sql_log_bin = 0 in a verify session (hex {fields[2:3]}, sql_log_bin {fields[3:4]})")

		check(invoke_mysql("SELECT COUNT(*) FROM t", schema=names.world, connection=connection)[0] == "1", "a SELECT runs read-only by default")
		writes = {
			"INSERT": "INSERT INTO t VALUES (2, 'x')",
			"UPDATE": "UPDATE t SET s = 'x'",
			"DELETE": "DELETE FROM t",
			"DDL": "CREATE TABLE u (id INT)",
			"DROP": "DROP TABLE t",
			"temporary table": "CREATE TEMPORARY TABLE tt (id INT)",
		}
		for kind, sql in writes.items():
			hint = raises(invoke_mysql, sql, schema=names.world, connection=connection)
			check(hint is not None and "pass allow_write" in hint and "ERROR 1792" in hint, f"write '{kind}' is refused by the read-only session, with the allow_write hint")
		for unsafe in ("SET GLOBAL net_read_timeout = @@GLOBAL.net_read_timeout", "SET SESSION TRANSACTION READ WRITE",
				"SET SESSION transaction_read_only = 0", "SET @@GLOBAL.net_read_timeout = @@GLOBAL.net_read_timeout", "SELECT 1; FLUSH TABLES"):
			message = raises(invoke_mysql, unsafe, connection=connection)
			check(message is not None and "is read-only: refusing" in message, f"'{unsafe}' is refused client-side")
		for unsafe in ("SET/**/GLOBAL net_read_timeout = 1", "SET SESSION TRANSACTION READ/**/WRITE", "SELECT '#'; SET GLOBAL net_read_timeout = 1",
				"SELECT 1 -- x\n\\T out.txt", "source evil.sql", "SELECT 1 INTO OUTFILE 'x.txt'", "SELECT 1 INTO DUMPFILE 'x.txt'"):
			message = raises(invoke_mysql, unsafe, connection=connection)
			check(message is not None and "is read-only: refusing" in message, f"'{unsafe!r}' is refused client-side (comments, meta-commands, outfile)")
		message = raises(invoke_mysql, input_file=__file__, connection=connection)
		check(message is not None and "refusing input_file" in message, "an input_file without allow_write is refused (it would be unscanned)")
		for kwargs in ({"query": "SELECT 1", "schema": "hb_prod_world"}, {"query": "USE hb_prod_world; DELETE FROM t"}, {"query": "DROP DATABASE hb_prod_player"}):
			message = raises(invoke_mysql, connection=connection, allow_write=True, **kwargs)
			check(message is not None and "hb_prod_" in message, f"a write naming hb_prod_ is refused ({kwargs})")
		check(invoke_mysql("SELECT COUNT(*), MIN(id), MAX(id) FROM t", schema=names.world, connection=connection)[0] == "1\t1\t1", "no refused write changed a row")
		invoke_mysql("INSERT INTO t VALUES (2, 'ok')", schema=names.world, connection=connection, allow_write=True)
		check(invoke_mysql("SELECT COUNT(*) FROM t", schema=names.world, connection=connection)[0] == "2", "allow_write lets the same INSERT through")
		invoke_mysql("DELETE FROM t WHERE id = 2", schema=names.world, connection=connection, allow_write=True)

		remove_stale_verify_schemas(24, connection)
		listed = get_verify_schemas(connection)
		check(old.world not in listed and names.world in listed, "stale sweep drops the 30 h old schema only")

		dropped = remove_verify_schemas([names.world, names.player, names.gamedata, names.logistics], connection)
		check(",".join(dropped) == f"dropped {names.logistics},dropped {names.gamedata},dropped {names.player},dropped {names.world}",
			"set drops logistics -> gamedata -> player -> world")
	finally:
		left = [n for n in get_verify_schemas(connection) if n in created]
		if left:
			remove_verify_schemas(left, connection)
	left = [n for n in get_verify_schemas(connection) if n in created]
	check(not left, "nothing the self-test created is left")
	if failures:
		raise DbError(f"db_schemas self-test: {failures} failure(s)")
	print("db_schemas self-test: all passed")
	return 0


def run_query(args) -> int:
	try:
		lines = invoke_mysql(args.query, schema=args.schema, input_file=args.input_file,
			connection=get_db_connection(config=args.config), allow_write=args.allow_write, with_header=args.with_header)
	except DbError as error:
		print(f"db_schemas.py: {error}", file=sys.stderr)
		return 1
	sys.stdout.buffer.write("".join(line + "\n" for line in lines).encode("utf-8"))
	return 0


def main() -> int:
	parser = argparse.ArgumentParser(description="MySQL schema helpers for the verify scripts (import it, run the self-test, or run one query).")
	parser.add_argument("--self-test", action="store_true", help="create and drop a throwaway hb_verify_ set to prove the helpers")
	parser.add_argument("--config", help="server json to read the database block from")
	parser.add_argument("--query", help="run this SQL (read-only unless --allow-write) and print the rows")
	parser.add_argument("--schema", help="database to run --query against")
	parser.add_argument("--input-file", help="a SQL script appended after --query")
	parser.add_argument("--allow-write", action="store_true", help="let --query / --input-file write")
	parser.add_argument("--with-header", action="store_true", help="keep the column-name header row")
	args = parser.parse_args()
	if args.query or args.input_file:
		return run_query(args)
	if not args.self_test:
		parser.print_help()
		return 0
	try:
		return self_test(args.config)
	except DbError as error:
		print(f"FAIL: {error}")
		return 1


if __name__ == "__main__":
	sys.exit(main())
