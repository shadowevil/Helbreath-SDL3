"""db_migrate_verify.py - auto-test for the database schema + data-migration system, ALL THREE SCHEMAS, on
MySQL (plan .claude/design/plans/completed/mysql_transition.md sect. 7; contract .claude/scratch/sql/c2_contract.md
sect. 1-4).

THE SYSTEM THIS TESTS. Schema is code-first (Schemata, hb_schema library). The login server ensures
`player`; the world server ensures `world` and `gamedata`; each waits, bounded, for the other's. A fresh
schema is created at utf8mb4_0900_bin, stamped with the build channel (database_environment), BUILT FROM
THE C++ MODEL, with the retired SQLite-era `schema_migrations` table absent (HB-0227), and then runs its
`data/` migrations from the newest `-- baseline` file onward - their history is Schemata's own
`__schemata_migrations`. The cross-schema references are REAL foreign keys (X1-X11, X13). There is no
`PRAGMA user_version` any more, and no SQLite chain can reach a MySQL schema.

WHAT EACH STEP PROVES

  1  static lints - the frozen legacy chain (numbering, headers, and a CHECKSUM of every file against
     db_legacy_chain.sha256 beside this script) AND the live data migrations (unique prefix, leading-block
     headers, a phase line is `-- phase: before_schema` or `after_columns`). The chain is no longer run, so
     the lint is the only thing that keeps it honest.
  2  build both servers.
  3  a cold pair boot on fresh hb_verify_ schemas: both SERVE with no ERROR, and all four are built from the
     model - collation, stamp, the retired schema_migrations table absent, the data migrations derived from
     the files.
  4  an unchanged reboot is a no-op: no DDL (table CREATE_TIMEs), no history row, no fingerprint change.
  5  the cross-schema keys: X1-X11 + X13-X34 in information_schema.REFERENTIAL_CONSTRAINTS with the agreed
     ON DELETE and nothing else crossing schemas; one refused orphan insert per schema pair; two cascades.
  6  a destructive model drift in player is refused BY NAME on an ordinary boot (schema untouched, no copy),
     and under the DEV opt-in (login --allow-destructive-schema) applied after a `__pd_` copy that keeps the
     old shape and rows; the history is kept.
  7  drift detection - an EDITED, already-applied data migration is refused (fatal, by design) naming it,
     and restoring the file boots again with the schema untouched. A DELETED applied data migration is
     refused by name the same way (HB-0143).
  8  duplicate-prefix abort - two data migrations at one NNNN refuse the boot.
  9  the name guard - a name outside the admitted set (the live hb_world / hb_player / hb_gamedata, or
     hb_verify_*) is refused BEFORE connecting.
 10  the LIVE upgrade (HB-0518): the live hb_world / hb_player / hb_gamedata are dumped (read only) into
     hb_verify_upgrade_<stamp>_* copies, their cross-schema keys re-pointed at the copies, and the pair boots
     on them. An ordinary boot first: when the model change is destructive it must be refused, and the DEV
     opt-in (--allow-destructive-schema, both servers) must then serve. Every data migration a fresh schema
     runs must end recorded. The copies and their __pd_ copies are dropped, on failure too. The live
     schemas are only ever read.

Every expected value is derived from stage/server/db/, never hardcoded. Assertions read the schemas and the
exit codes; a log line is asserted only where the point is that something is NAMED.

The run owns hb_verify_migrate_<UTC stamp>_{world,player,gamedata,logistics} (+ the `__pd_` copy step 6
makes) and hb_verify_upgrade_<UTC stamp>_* (step 10, + its `__pd_` copies). Every hb_verify_ schema older
than 24 h is swept first, and this run's are dropped at the end, on failure too.

    python db_migrate_verify.py [--configuration Debug] [--no-build]
    python db_migrate_verify.py --lint-only                    step 1 alone: no build, no MySQL, nothing written
    python db_migrate_verify.py --chain-manifest <path>        check the chain against another manifest
    python db_migrate_verify.py --write-chain-manifest         write the manifest once; refuses if it exists

THE CHAIN MANIFEST. A stored sha256 per file rather than `git diff` against a frozen commit: it works in any
checkout, it catches an ADDED or DELETED chain file as well as an edit, and it names each one. Each file is
hashed in its committed form - CRLF folded to LF - because `* text=auto` checks .sql out with whatever
endings the machine uses. The chain is frozen, so the manifest never changes either.

Requires a debug/testing build: `--run-seconds` is wrapped in DEF_CLAUDE_TESTING.

PORTS ARE DELIBERATELY NOT THE DEV SERVERS' PORTS (bug 0011): the dev pair holds 12100 / 12201 / 12301. And
every assertion that a boot succeeded is on a line printed AFTER the listeners bind, plus the absence of any
ERROR line.
"""

import argparse
import hashlib
import re
import shutil
import sys
import time
from pathlib import Path
from types import SimpleNamespace

sys.path.insert(0, str(Path(__file__).resolve().parent))
import verify_servers as vs  # noqa: E402
from verify_servers import VerifyFail, say  # noqa: E402

db = vs.db_schemas
REPO_ROOT = vs.REPO_ROOT
SCRIPTS_DIR = Path(__file__).resolve().parent
DEFAULT_MANIFEST = SCRIPTS_DIR / "db_legacy_chain.sha256"
ASSETS = REPO_ROOT / "stage"
TEST_DIR = REPO_ROOT / "build" / "dbtest"

# Ports chosen to miss the dev pair (12100 login, 12201 game, 12301 inter-server) - see the header.
LOGIN_PORT = 12190
WORLD_GAME_PORT = 12291
WORLD_INTERSERVER_PORT = 12391

# The model column step 6 adds behind the model's back: a real schema a newer model no longer has.
DRIFT_TABLE = "accounts"
DRIFT_COLUMN = "verify_drift_probe"
# A port nothing listens on: if the name guard ever let a refused name through, the connect fails instead of
# creating a stray schema on the DEV server.
DEAD_PORT = 9
GUARD_PREFIX = "hb_prod_verifyguard"
# Step 10's source: the live schemas, the same names in every channel (only ever read).
LIVE_SCHEMAS = {"world": "hb_world", "player": "hb_player", "gamedata": "hb_gamedata"}
# Load order for the copies: parents first (player points into world, gamedata into both).
UPGRADE_ORDER = ("world", "player", "gamedata")
# MySQL's "Cannot add or update a child row: a foreign key constraint fails".
FOREIGN_KEY_REFUSAL = "ERROR 1452"
PROBE_NAME = "vprobe"
FINISHED_EARLY = "db_migrate_verify: finished early"

# The agreed cross-schema keys (plan sect. 2.6, contract sect. 3.1; Q3 rulings). X12 does not exist.
CROSS_SCHEMA_KEYS = [
	("X1", "player", "player_items", "item_id", "world", "items", "id", "NO ACTION"),
	("X2", "player", "character_position", "map_id", "world", "maps", "id", "NO ACTION"),
	("X3", "player", "character_spells", "spell_id", "world", "spells", "id", "CASCADE"),
	("X4", "gamedata", "buyback_history", "character_id,account_id", "player", "characters", "id,account_id", "CASCADE"),
	("X5", "gamedata", "buyback_history", "account_id", "player", "accounts", "id", "CASCADE"),
	("X6", "gamedata", "buyback_history", "item_id", "world", "items", "id", "CASCADE"),
	("X15", "gamedata", "buyback_history", "shop_id", "world", "shops", "id", "CASCADE"),
	("X7", "gamedata", "ground_items", "item_id", "world", "items", "id", "CASCADE"),
	("X8", "gamedata", "ground_items", "map_id", "world", "maps", "id", "CASCADE"),
	("X9", "gamedata", "ground_items", "owner_character_id", "player", "characters", "id", "NO ACTION"),
	("X10", "gamedata", "spawned_creatures", "spawn_id", "world", "creature_spawns", "id", "CASCADE"),
	("X11", "gamedata", "spawned_creatures", "creature_id", "world", "creatures", "id", "CASCADE"),
	("X13", "gamedata", "sky_state", "map_id", "world", "maps", "id", "CASCADE"),
	("X14", "player", "character_masteries", "mastery_id", "world", "masteries", "id", "CASCADE"),
	("X16", "player", "characters", "archetype_id", "world", "archetypes", "id", "NO ACTION"),
	("X17", "player", "character_professions", "profession_id", "world", "professions", "id", "CASCADE"),
	("X18", "player", "placed_gameobjects", "gameobject_id", "world", "gameobjects", "id", "CASCADE"),
	("X19", "player", "placed_gameobjects", "map_id", "world", "maps", "id", "CASCADE"),
	("X20", "player", "placed_gameobjects", "source_item_id", "world", "items", "id", "NO ACTION"),
	("X21", "gamedata", "rock_tile_cooldowns", "map_id", "world", "maps", "id", "CASCADE"),
	("X22", "gamedata", "rock_clusters", "map_id", "world", "maps", "id", "CASCADE"),
	("X23", "gamedata", "rock_nodes", "gameobject_id", "world", "gameobjects", "id", "CASCADE"),
	("X24", "gamedata", "rock_respawns", "map_id", "world", "maps", "id", "CASCADE"),
	("X25", "player", "character_jail", "map_id", "world", "maps", "id", "NO ACTION"),
	("X26", "player", "character_recipes", "recipe_id", "world", "recipes", "id", "CASCADE"),
	("X27", "gamedata", "ground_items", "item_provenance_id", "player", "item_provenance", "id", "NO ACTION"),
	("X28", "gamedata", "buyback_history", "item_provenance_id", "player", "item_provenance", "id", "NO ACTION"),
	("X29", "gamedata", "special_ability_timers", "character_id", "player", "characters", "id", "CASCADE"),
	("X30", "player", "stack_balances", "item_id", "world", "items", "id", "CASCADE"),
	("X31", "player", "stack_ledger_types", "item_id", "world", "items", "id", "CASCADE"),
	("X32", "gamedata", "ground_items", "placed_by_character_id", "player", "characters", "id", "SET NULL"),
	("X33", "player", "ledger_audits", "item_id", "world", "items", "id", "CASCADE"),
	("X34", "gamedata", "season_map_state", "map_id", "world", "maps", "id", "CASCADE"),
]

RELEASE_HEADER = re.compile(r"^\s*--\s*release:\s*\S", re.MULTILINE)
PHASE_LINE = re.compile(r"^\s*--\s*phase:\s*(.*)$", re.MULTILINE)
PHASES = ("before_schema", "after_columns")
MANIFEST_LINE = re.compile(r"^([0-9a-f]{64})  (\S+)$")
PREFIX_PATTERN = re.compile(r"^(\d{4})_")


def fail(message):
	raise VerifyFail(message)


def get_chain_file_hash(path) -> str:
	"""sha256 of a chain file in its committed form (CRLF -> LF), lowercase hex."""
	return hashlib.sha256(Path(path).read_bytes().replace(b"\r\n", b"\n")).hexdigest()


def read_chain_manifest(path) -> dict:
	"""The manifest: '<sha256>  <db>/<file>' per line, '#' comments. Returns path -> hash."""
	entries = {}
	for line in re.split(r"\r?\n", Path(path).read_text(encoding="utf-8-sig")):
		trimmed = line.strip()
		if trimmed == "" or trimmed.startswith("#"):
			continue
		match = MANIFEST_LINE.match(trimmed)
		if not match:
			fail(f"chain manifest {path} has a malformed line: {trimmed}")
		entries[match.group(2)] = match.group(1)
	return entries


def get_error_naming(log, text):
	"""An [ERROR] entry of log that contains text, or None. An entry is its stamped line plus the continuation
	lines under it (a Schemata refusal lists each operation on a line of its own)."""
	entries = []
	for line in re.split(r"\r?\n", log):
		if re.match(r"^\[\d{4}-", line) or not entries:
			entries.append(line)
		else:
			entries[-1] += " " + line.strip()
	for entry in entries:
		if "[ERROR]" in entry and text in entry:
			return entry.strip()
	return None


def assert_refused(run, listening, what, case):
	"""A boot that must be REFUSED: non-zero exit, never served, and an ERROR line naming what."""
	if run.timed_out:
		fail(f"{case} - the server neither refused nor exited (stopped after the timeout)")
	if listening in run.log:
		fail(f"{case} - the server SERVED; it must refuse")
	if run.exit == 0:
		fail(f"{case} - the server exited 0; a refusal must exit non-zero")
	line = get_error_naming(run.log, what)
	if line is None:
		fail(f"{case} - refused (exit {run.exit}) but no ERROR line names '{what}'; first ERROR: {vs.get_verify_first_error(run.log)}")
	return line


def assert_served(run, listening, case):
	"""A boot that must SERVE: listening line and no ERROR line."""
	if run.timed_out:
		fail(f"{case} - the server did not exit within the timeout (stopped)")
	if listening not in run.log:
		fail(f"{case} - never reached a SERVING state (exit {run.exit}); first ERROR: {vs.get_verify_first_error(run.log)}")
	first_error = vs.get_verify_first_error(run.log)
	if first_error is not None:
		fail(f"{case} - logged an ERROR: {first_error}")


def as_run(exit_code, log):
	return SimpleNamespace(timed_out=False, exit=exit_code, log=log)


def new_probe_insert(connection, schema, table, values) -> str:
	"""One INSERT for a probe row: the given column literals, and a filler for every other NOT NULL column
	without a default (integers 1, reals 0, text 'vprobe'), read from information_schema so a model change does
	not break the probe."""
	columns = db.invoke_mysql(
		"SELECT COLUMN_NAME, DATA_TYPE, IFNULL(CHARACTER_MAXIMUM_LENGTH, 0), IS_NULLABLE, "
		"IF(COLUMN_DEFAULT IS NULL, 0, 1), EXTRA FROM information_schema.COLUMNS "
		f"WHERE TABLE_SCHEMA = '{schema}' AND TABLE_NAME = '{table}' ORDER BY ORDINAL_POSITION", connection=connection)
	if not columns:
		fail(f"{schema}.{table} has no columns - it does not exist")
	names = []
	literals = []
	for line in columns:
		name, data_type, max_length, nullable, has_default, extra = line.split("\t")
		if name in values:
			names.append(f"`{name}`")
			literals.append(values[name])
			continue
		if nullable != "NO" or has_default == "1" or re.search("auto_increment|GENERATED", extra, re.IGNORECASE):
			continue
		names.append(f"`{name}`")
		if re.search("int$", data_type, re.IGNORECASE):
			literals.append("1")
		elif re.match("^(double|float|decimal|real)$", data_type, re.IGNORECASE):
			literals.append("0")
		else:
			text = PROBE_NAME
			if int(max_length) > 0 and len(text) > int(max_length):
				text = text[:int(max_length)]
			literals.append(f"'{text}'")
	return "INSERT INTO `{0}`.`{1}` ({2}) VALUES ({3})".format(schema, table, ", ".join(names), ", ".join(literals))


def assert_orphan_refused(connection, schema, sql, case) -> str:
	"""An insert that must be refused by a foreign key; returns the refusal."""
	try:
		db.invoke_mysql(sql, schema=schema, connection=connection, allow_write=True)
	except db.DbError as error:
		message = str(error)
		if FOREIGN_KEY_REFUSAL not in message:
			fail(f"{case} - refused, but not by a foreign key: {message}")
		match = re.search(r"CONSTRAINT `([^`]+)`", message)
		if match:
			return f"{FOREIGN_KEY_REFUSAL} by {match.group(1)}"
		return re.sub(r"^.*?(ERROR 1452)", r"\1", message)
	fail(f"{case} - the orphan row was ACCEPTED; the cross-schema key is not enforced")


def get_schema_state(connection, schema) -> str:
	"""Everything an unchanged boot must leave alone in one schema: Schemata's meta (the fingerprint) and
	history, our history and stamp, and each table's CREATE_TIME (an ALTER that rebuilds a table moves it)."""
	state = db.invoke_mysql(f"SELECT TABLE_NAME, CREATE_TIME FROM information_schema.TABLES WHERE TABLE_SCHEMA = '{schema}' ORDER BY TABLE_NAME",
		connection=connection)
	for table in ("__schemata_meta", "__schemata_migrations", "database_environment"):
		exists = vs.invoke_verify_scalar(f"SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA = '{schema}' AND TABLE_NAME = '{table}'",
			connection=connection)
		if int(exists) == 1:
			state.append(f"-- {table}")
			state += db.invoke_mysql(f"SELECT * FROM `{table}` ORDER BY 1", schema=schema, connection=connection)
	return "\n".join(state)


def sql_files(directory):
	directory = Path(directory)
	if not directory.exists():
		return []
	return sorted((f for f in directory.iterdir() if f.is_file() and f.suffix.lower() == ".sql"), key=lambda f: f.name.lower())


def lint_chain(args, state) -> None:
	"""Step 1: the frozen legacy chain and the live data migrations of all three schemas, then the manifest."""
	say("[1/10] static lints - the frozen legacy chain and the live data migrations, all three schemas")
	kinds = ("player", "world", "gamedata")
	# logistics is newer than the frozen legacy chain: it has data migrations and a model, no chain to lint.
	state.built_kinds = kinds + ("logistics",)
	state.legacy_count = {}
	state.data_ids = {}      # data migration ids that a FRESH schema runs (newest baseline onward)
	chain_hashes = {}        # '<kind>/<file>' -> committed-form sha256, for the chain manifest check

	for kind in kinds:
		directory = REPO_ROOT / "stage" / "server" / "db" / kind
		if not directory.exists():
			fail(f"{kind} migration directory missing at {directory}")
		files = sql_files(directory)
		if not files:
			fail(f"no {kind} legacy migrations found under {directory}")

		seen = {}
		versions = []
		for file in files:
			match = PREFIX_PATTERN.match(file.name)
			if not match:
				fail(f"{kind}/{file.name} does not start with a 4-digit NNNN_ prefix")
			version = int(match.group(1))
			if version in seen:
				fail(f"{kind} has two migrations at version {version}: {seen[version]} and {file.name}")
			seen[version] = file.name
			versions.append(version)
			chain_hashes[f"{kind}/{file.name}"] = get_chain_file_hash(file)
			if not RELEASE_HEADER.search(vs.get_verify_leading_comments(file)):
				fail(f"{kind}/{file.name} has no '-- release:' header in its LEADING comment block")

		ordered = sorted(versions)
		for i in range(1, len(ordered)):
			if ordered[i] != ordered[i - 1] + 1:
				fail(f"{kind} has a numbering gap between {ordered[i - 1]} and {ordered[i]}")
		if ordered[0] != 1:
			fail(f"{kind} does not start at 0001 (starts at {ordered[0]})")
		state.legacy_count[kind] = len(files)

		# The live data migrations: a shared NNNN prefix is refused by the loader, a header below the first
		# statement is recorded 'unspecified' (a warning at boot), and a phase line is `-- phase: before_schema`
		# or `-- phase: after_columns` (Schemata rc.23, HB-0665; no line = after_schema).
		data_dir = directory / "data"
		data = sql_files(data_dir)
		prefixes = {}
		for step in data:
			match = PREFIX_PATTERN.match(step.name)
			if not match:
				fail(f"{kind}/data/{step.name} does not start with a 4-digit NNNN_ prefix")
			if match.group(1) in prefixes:
				fail(f"{kind}/data has two migrations at prefix {match.group(1)}: {prefixes[match.group(1)]} and {step.name}")
			prefixes[match.group(1)] = step.name
			leading = vs.get_verify_leading_comments(step)
			if not RELEASE_HEADER.search(leading):
				fail(f"{kind}/data/{step.name} has no '-- release:' header in its LEADING comment block")
			for phase in PHASE_LINE.finditer(leading):
				if phase.group(1).strip() not in PHASES:
					fail(f"{kind}/data/{step.name} has '-- phase: {phase.group(1).strip()}' - a phase line is '-- phase: before_schema' or '-- phase: after_columns'")
		state.data_ids[kind] = vs.get_verify_data_migration_ids(data_dir)
		say("      {0:<9} legacy chain 0001..{1:04d} ({2} files, frozen), {3} data migration(s), {4} run on a fresh schema".format(
			kind, ordered[-1], len(files), len(data), len(state.data_ids[kind])))

	state.data_ids["logistics"] = vs.get_verify_data_migration_ids(REPO_ROOT / "stage" / "server" / "db" / "logistics" / "data")

	# HB-0553: the newest world data migration (baseline onward) must state its '-- content sha256:'; the value
	# is checked against the booted schema in step 3.
	world_data_dir = REPO_ROOT / "stage" / "server" / "db" / "world" / "data"
	header_problem = vs.get_verify_world_header_problem(world_data_dir)
	if header_problem is not None:
		fail(header_problem)
	say("      world content hash header present in {0}".format(vs.get_verify_seed_header(world_data_dir).file.name))

	# The frozen chain's bytes: every file must match the manifest, and the manifest must list every file.
	manifest_path = Path(args.chain_manifest)
	chain_paths = sorted(chain_hashes)
	if args.write_chain_manifest:
		if manifest_path.exists():
			fail(f"{manifest_path} already exists - the chain is frozen, so its manifest is never rewritten")
		lines = [
			"# db_legacy_chain.sha256 - the frozen legacy migration chain, stage/server/db/<db>/NNNN_*.sql.",
			"# Checked by db_migrate_verify.py step 1. sha256 of each file with CRLF folded to LF (its",
			"# committed form). NEVER edit this file: the chain is frozen, a schema change goes in the model."]
		lines += [f"{chain_hashes[path]}  {path}" for path in chain_paths]
		manifest_path.write_bytes(("\n".join(lines) + "\n").encode("utf-8"))
		say(f"      wrote {len(chain_paths)} chain checksum(s) -> {manifest_path}")
		raise VerifyFail(FINISHED_EARLY)
	if not manifest_path.exists():
		fail(f"no chain manifest at {manifest_path} - the frozen chain cannot be checked")
	manifest = read_chain_manifest(manifest_path)
	problems = []
	for path in chain_paths:
		if path not in manifest:
			problems.append(f"ADDED    stage/server/db/{path} (not in the manifest)")
		elif manifest[path] != chain_hashes[path]:
			problems.append(f"EDITED   stage/server/db/{path}")
	for path in sorted(manifest):
		if path not in chain_hashes:
			problems.append(f"DELETED  stage/server/db/{path}")
	if problems:
		for problem in problems:
			say(f"      {problem}")
		fail("the frozen legacy chain changed ({0} file(s) above) - restore each from git (git checkout -- <path>); the chain never changes, a schema change goes in the C++ model".format(len(problems)))
	say("      legacy chain checksums: {0} file(s) match {1}".format(len(chain_paths), manifest_path.name))

	if args.lint_only:
		say("PASS (lint only): step 1 passed; steps 2-10 not run")
		raise VerifyFail(FINISHED_EARLY)


def run(args) -> int:
	state = SimpleNamespace(connection=None, names=None, upgrade=None, copies=[], json_connection=None,
		built_kinds=(), legacy_count={}, data_ids={})
	exit_code = 1
	try:
		exit_code = steps(args, state)
	except VerifyFail as error:
		if str(error) == FINISHED_EARLY:
			exit_code = 0
		else:
			say(f"FAIL: {error}")
	except Exception as error:  # the PowerShell original reported every failure the same way
		say(f"FAIL: {error}")
	finally:
		vs.stop_verify_servers()
		if state.names is not None:
			try:
				names = state.names
				connection = state.connection
				# the __pd_ copies too: anything under this run's player prefix that the steps left behind
				left = db.invoke_mysql(pd_copy_query(names.player), connection=connection)
				for line in db.remove_verify_schemas([names.logistics, names.gamedata, names.player, names.world] + left, connection):
					say(f"      {line}")
				if state.upgrade is not None:
					# step 10's copies and any __pd_ copy a DEV opt-in boot made of them
					upgrade_left = []
					for kind in ("logistics", "gamedata", "player", "world"):
						name = getattr(state.upgrade, kind)
						upgrade_left += db.invoke_mysql(pd_copy_query(name), connection=connection)
						if vs.test_verify_schema_exists(name, connection):
							upgrade_left.append(name)
					if upgrade_left:
						for line in db.remove_verify_schemas(upgrade_left, connection):
							say(f"      {line}")
			except Exception as error:
				say(f"FAIL: could not drop this run's schemas: {error}")
				exit_code = 1
	return exit_code


def pd_copy_query(name) -> str:
	return "SHOW DATABASES LIKE '{0}\\_\\_pd\\_%'".format(name.replace("_", "\\_"))


def steps(args, state) -> int:
	configuration = args.configuration
	bin_dir = REPO_ROOT / "build" / "bin" / vs.PLATFORM / configuration.lower()
	login_exe = bin_dir / "loginserver.exe"
	world_exe = bin_dir / "worldserver.exe"

	lint_chain(args, state)
	built_kinds = state.built_kinds
	data_ids = state.data_ids

	# -----------------------------------------------------------------------------------------------
	if args.no_build:
		say(f"[2/10] using the existing loginserver + worldserver build ({configuration})")
	else:
		say(f"[2/10] building loginserver + worldserver ({configuration})")
		vs.build_projects(args.msbuild, ["loginserver\\loginserver.vcxproj", "server\\server.vcxproj"], configuration)
	if not login_exe.exists():
		fail(f"loginserver.exe not found at {login_exe}")
	if not world_exe.exists():
		fail(f"worldserver.exe not found at {world_exe}")

	# -----------------------------------------------------------------------------------------------
	say("[3/10] a cold pair boot on fresh hb_verify_ schemas - all three built from the model")

	connection = db.get_db_connection()
	state.connection = connection
	state.json_connection = connection
	for line in db.remove_stale_verify_schemas(24, connection):
		say(f"      {line}")
	names = db.new_verify_schema_names("migrate")
	state.names = names
	say(f"      schemas {names.world}, _player, _gamedata")

	vs.fresh_run_dir(TEST_DIR)
	vs.deploy_server_assets(TEST_DIR)

	login_settings = {
		"bind_address": "127.0.0.1",
		"port": LOGIN_PORT,
		"max_connections": 10,
		"password_pepper": "00112233445566778899aabbccddeeff",
		"machine_salt": "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff",
		"assets_dir": str(TEST_DIR),
		"world_address": "127.0.0.1",
		"world_interserver_port": WORLD_INTERSERVER_PORT,
		"world_game_port": WORLD_GAME_PORT,
	}

	def write_world_json(use_names):
		settings = {
			"bind_address": "127.0.0.1",
			"port": WORLD_GAME_PORT,
			"interserver_port": WORLD_INTERSERVER_PORT,
			"max_players": 50,
			"assets_dir": str(TEST_DIR),
		}
		vs.write_verify_server_config(TEST_DIR / "worldserver.json", settings, use_names, state.json_connection)

	def alone(exe, log_name, arguments):
		return vs.invoke_verify_server_alone(TEST_DIR, exe, log_name, arguments)

	vs.write_verify_server_config(TEST_DIR / "loginserver.json", login_settings, names, connection)
	write_world_json(names)

	world_listening = vs.WORLD_LISTENING.format(WORLD_GAME_PORT)
	login_listening = vs.LOGIN_LISTENING.format(LOGIN_PORT)

	started = time.monotonic()
	pair = vs.invoke_verify_server_pair(TEST_DIR, world_exe, login_exe, run_seconds=2)
	say("      cold pair boot + 2 s run: {0:.1f} s".format(time.monotonic() - started))
	if pair.timed_out:
		fail(f"the cold pair did not exit within {vs.BOOT_TIMEOUT_SECONDS} s (stopped)")
	assert_served(as_run(pair.world_exit, pair.world_log), world_listening, "world server, cold boot")
	assert_served(as_run(pair.login_exit, pair.login_log), login_listening, "login server, cold boot")
	if "declares no" in pair.world_log + pair.login_log:
		fail("a migration was applied without a release declaration")
	for kind in built_kinds:
		problem = vs.get_verify_schema_problem(getattr(names, kind), data_ids[kind], connection)
		if problem is not None:
			fail(problem)
		say("      {0:<9} built from the model, stamped {1}, {2} data migration(s) recorded".format(kind, vs.EXPECTED_CHANNEL, len(data_ids[kind])))
	hash_problem = vs.get_verify_world_hash_problem(REPO_ROOT / "stage" / "server" / "db" / "world" / "data", names.world,
		TEST_DIR / "worldserver.json")
	if hash_problem is not None:
		fail(hash_problem)
	say("      world content hash equals the newest data migration's header")

	# -----------------------------------------------------------------------------------------------
	say("[4/10] an unchanged reboot of the pair is a no-op")

	before = {kind: get_schema_state(connection, getattr(names, kind)) for kind in built_kinds}
	pair = vs.invoke_verify_server_pair(TEST_DIR, world_exe, login_exe, run_seconds=1)
	if pair.timed_out:
		fail("the warm pair did not exit within the timeout (stopped)")
	assert_served(as_run(pair.world_exit, pair.world_log), world_listening, "world server, warm boot")
	assert_served(as_run(pair.login_exit, pair.login_log), login_listening, "login server, warm boot")
	for kind in built_kinds:
		if get_schema_state(connection, getattr(names, kind)) != before[kind]:
			fail(f"{getattr(names, kind)} changed on an unchanged reboot (DDL, history or fingerprint) - the ensure pass is not idempotent")
	say("      no DDL, no history row, no fingerprint change in any schema")

	# -----------------------------------------------------------------------------------------------
	say("[5/10] cross-schema keys: X1-X11, X13-X34, one refused orphan per schema pair, two cascades")

	kind_of = {names.world: "world", names.player: "player", names.gamedata: "gamedata", names.logistics: "logistics"}
	found = {}
	key_rows = db.invoke_mysql(
		"SELECT k.TABLE_SCHEMA, k.TABLE_NAME, k.CONSTRAINT_NAME, GROUP_CONCAT(k.COLUMN_NAME ORDER BY k.ORDINAL_POSITION), "
		"k.REFERENCED_TABLE_SCHEMA, k.REFERENCED_TABLE_NAME, GROUP_CONCAT(k.REFERENCED_COLUMN_NAME ORDER BY k.ORDINAL_POSITION), r.DELETE_RULE "
		"FROM information_schema.KEY_COLUMN_USAGE k JOIN information_schema.REFERENTIAL_CONSTRAINTS r "
		"ON r.CONSTRAINT_SCHEMA = k.CONSTRAINT_SCHEMA AND r.CONSTRAINT_NAME = k.CONSTRAINT_NAME AND r.TABLE_NAME = k.TABLE_NAME "
		f"WHERE k.TABLE_SCHEMA IN ('{names.world}', '{names.player}', '{names.gamedata}') "
		"AND k.REFERENCED_TABLE_SCHEMA IS NOT NULL AND k.REFERENCED_TABLE_SCHEMA <> k.TABLE_SCHEMA "
		"GROUP BY k.TABLE_SCHEMA, k.TABLE_NAME, k.CONSTRAINT_NAME, k.REFERENCED_TABLE_SCHEMA, k.REFERENCED_TABLE_NAME, r.DELETE_RULE",
		connection=connection)
	for row in key_rows:
		schema, table, constraint, columns, ref_schema, ref_table, ref_columns, rule = row.split("\t")
		child_kind = kind_of.get(schema)
		parent_kind = kind_of.get(ref_schema)
		if parent_kind is None:
			fail(f"{schema}.{table} key {constraint} points OUTSIDE this run's schemas, at {ref_schema}.{ref_table}")
		found[f"{child_kind}|{table}|{columns}|{parent_kind}|{ref_table}|{ref_columns}"] = (constraint, rule)
	for key_id, child_kind, table, columns, parent_kind, ref_table, ref_columns, rule in CROSS_SCHEMA_KEYS:
		lookup = f"{child_kind}|{table}|{columns}|{parent_kind}|{ref_table}|{ref_columns}"
		if lookup not in found:
			fail(f"{key_id} missing: no key {child_kind}.{table}({columns}) -> {parent_kind}.{ref_table}({ref_columns})")
		if found[lookup][1] != rule:
			fail(f"{key_id} {found[lookup][0]} is ON DELETE {found[lookup][1]}, agreed {rule}")
	if len(key_rows) != len(CROSS_SCHEMA_KEYS):
		fail(f"{len(key_rows)} cross-schema key(s) found, {len(CROSS_SCHEMA_KEYS)} agreed - an unagreed key crosses schemas")
	say(f"      {len(CROSS_SCHEMA_KEYS)} cross-schema keys present with the agreed ON DELETE, none other")

	def scalar(query, schema=None):
		return vs.invoke_verify_scalar(query, schema=schema, connection=connection)

	def write(schema, sql):
		db.invoke_mysql(sql, schema=schema, connection=connection, allow_write=True)

	def probe(schema, table, values):
		return new_probe_insert(connection, schema, table, values)

	missing_item = int(scalar(f"SELECT COALESCE(MAX(id), 0) + 1000000 FROM `{names.world}`.`items`"))
	missing_map = int(scalar(f"SELECT COALESCE(MAX(id), 0) + 1000000 FROM `{names.world}`.`maps`"))
	item = scalar(f"SELECT MIN(id) FROM `{names.world}`.`items`")
	if item is None or item == "NULL":
		fail(f"{names.world}.items is empty - the seed did not land")
	now = int(time.time())
	quoted = f"'{PROBE_NAME}'"

	write(names.player, probe(names.player, "accounts", {"name": quoted, "created_at": str(now)}))
	account = scalar(f"SELECT id FROM accounts WHERE name = '{PROBE_NAME}'", names.player)

	refusal = assert_orphan_refused(connection, names.player,
		probe(names.player, "player_items", {"account_id": account, "character_id": "NULL", "item_id": str(missing_item)}), "player -> world (X1)")
	say(f"      player -> world   refused: {refusal}")
	# A probe shop of its own: a seeded shop is named by npc_offerings (NO ACTION), so it cannot be deleted for the X15 cascade.
	write(names.world, probe(names.world, "shops", {"internal_name": quoted}))
	shop = scalar(f"SELECT id FROM shops WHERE internal_name = '{PROBE_NAME}'", names.world)
	missing_shop = int(scalar(f"SELECT COALESCE(MAX(id), 0) + 1000000 FROM `{names.world}`.`shops`"))
	refusal = assert_orphan_refused(connection, names.gamedata,
		probe(names.gamedata, "buyback_history", {"account_id": str(missing_item), "character_id": str(missing_item), "shop_id": shop, "item_id": item}),
		"gamedata -> player (X4/X5)")
	say(f"      gamedata -> player refused: {refusal}")
	refusal = assert_orphan_refused(connection, names.gamedata, probe(names.gamedata, "sky_state", {"map_id": str(missing_map)}), "gamedata -> world (X13)")
	say(f"      gamedata -> world refused: {refusal}")

	write(names.player, probe(names.player, "characters", {"account_id": account, "name": quoted, "created_at": str(now)}))
	character = scalar(f"SELECT id FROM characters WHERE name = '{PROBE_NAME}'", names.player)
	refusal = assert_orphan_refused(connection, names.gamedata,
		probe(names.gamedata, "buyback_history", {"account_id": account, "character_id": character, "shop_id": str(missing_shop), "item_id": item, "sold_at": str(now)}),
		"gamedata -> world shops (X15)")
	say(f"      gamedata -> world shops refused: {refusal}")
	write(names.gamedata, probe(names.gamedata, "buyback_history", {"account_id": account, "character_id": character, "shop_id": shop, "item_id": item, "sold_at": str(now)}))
	held = scalar(f"SELECT COUNT(*) FROM `{names.gamedata}`.`buyback_history` WHERE character_id = {character}")
	if int(held) != 1:
		fail(f"the cascade probe's buy-back row was not written ({held} row(s))")
	write(names.player, f"DELETE FROM characters WHERE id = {character}")
	held = scalar(f"SELECT COUNT(*) FROM `{names.gamedata}`.`buyback_history` WHERE character_id = {character}")
	if int(held) != 0:
		fail(f"deleting character {character} left {held} buy-back row(s) in gamedata - X4 did not cascade")
	say(f"      delete character {character} -> its buy-back row gone from gamedata (X4 CASCADE)")
	write(names.player, probe(names.player, "characters", {"account_id": account, "name": quoted, "created_at": str(now)}))
	character = scalar(f"SELECT id FROM characters WHERE name = '{PROBE_NAME}'", names.player)
	write(names.gamedata, probe(names.gamedata, "buyback_history", {"account_id": account, "character_id": character, "shop_id": shop, "item_id": item, "sold_at": str(now)}))
	write(names.world, f"DELETE FROM shops WHERE id = {shop}")
	held = scalar(f"SELECT COUNT(*) FROM `{names.gamedata}`.`buyback_history` WHERE shop_id = {shop}")
	if int(held) != 0:
		fail(f"deleting shop {shop} left {held} buy-back row(s) in gamedata - X15 did not cascade")
	say(f"      delete shop {shop} -> its buy-back row gone from gamedata (X15 CASCADE)")

	# -----------------------------------------------------------------------------------------------
	say("[6/10] a destructive drift in player: refused by name, then applied under the DEV opt-in after a __pd_ copy")

	# A schema an OLDER model built: one column the current model does not have. The recorded model
	# fingerprint is removed too, as a model change would leave it stale - otherwise the matching
	# fingerprint lets the ensure skip reading the live schema, which is its documented fast path.
	write(names.player, f"ALTER TABLE `{DRIFT_TABLE}` ADD COLUMN `{DRIFT_COLUMN}` BIGINT NULL; "
		f"UPDATE `{DRIFT_TABLE}` SET `{DRIFT_COLUMN}` = 7; DELETE FROM __schemata_meta")
	history_before = ",".join(vs.get_verify_applied_data_migrations(names.player, connection))
	rows_before = int(scalar(f"SELECT COUNT(*) FROM `{DRIFT_TABLE}`", names.player))

	def has_column(schema):
		return int(scalar("SELECT COUNT(*) FROM information_schema.COLUMNS WHERE TABLE_SCHEMA = '%s' AND TABLE_NAME = '%s' AND COLUMN_NAME = '%s'"
			% (schema, DRIFT_TABLE, DRIFT_COLUMN)))

	copy_query = pd_copy_query(names.player)

	# (1) An ordinary boot of the login server (world and gamedata are ready, so it boots alone) refuses.
	result = alone(login_exe, "loginserver.log", ["--run-seconds", "1"])
	line = assert_refused(result, login_listening, DRIFT_COLUMN, "destructive drift, ordinary boot")
	if has_column(names.player) != 1:
		fail("the refused boot dropped the column anyway")
	if len(db.invoke_mysql(copy_query, connection=connection)) != 0:
		fail("the refused boot made a __pd_ copy - only the DEV opt-in copies")
	say(f"      ordinary boot refused, schema untouched: {line[:120]}")

	# (2) The DEV opt-in, on the server that owns player, copies the schema and then applies the drop.
	result = alone(login_exe, "loginserver.log", ["--run-seconds", "1", "--allow-destructive-schema"])
	assert_served(result, login_listening, "destructive drift, DEV opt-in")
	state.copies = db.invoke_mysql(copy_query, connection=connection)
	if len(state.copies) != 1:
		fail(f"the DEV opt-in left {len(state.copies)} __pd_ copies of {names.player}, expected 1")
	copy = state.copies[0]
	if copy not in result.log:
		fail(f"the __pd_ copy {copy} is not named in the login log")
	if has_column(names.player) != 0:
		fail("the DEV opt-in did not drop the drifted column")
	if has_column(copy) != 1:
		fail(f"the copy {copy} does not keep the old shape ({DRIFT_COLUMN} missing)")
	copy_rows = int(scalar(f"SELECT COUNT(*) FROM `{copy}`.`{DRIFT_TABLE}` WHERE `{DRIFT_COLUMN}` = 7"))
	if copy_rows != rows_before:
		fail(f"the copy holds {copy_rows} {DRIFT_TABLE} row(s) with the old column, the schema had {rows_before}")
	if ",".join(vs.get_verify_applied_data_migrations(names.player, connection)) != history_before:
		fail("the DEV opt-in rewrote the data migration history")
	problem = vs.get_verify_schema_problem(names.player, data_ids["player"], connection)
	if problem is not None:
		fail(f"after the DEV opt-in: {problem}")
	say(f"      DEV opt-in: copied to {copy} ({copy_rows} row(s), old shape), column dropped, history kept")
	for line in db.remove_verify_schemas(state.copies, connection):
		say(f"      {line}")
	state.copies = []

	# -----------------------------------------------------------------------------------------------
	say("[7/10] drift detection - an EDITED applied data migration must be refused by name")

	# The data migration's CONTENT hash is what Schemata records and compares (contract sect. 4.1), so any
	# byte edit of an applied file is refused, fatally. The edit is made to the copy in the throwaway run
	# dir, never in stage/. The world server boots alone: player and gamedata are ready.
	if not data_ids["world"]:
		fail("world has no data migration to edit")
	victim_id = data_ids["world"][-1]
	victim = TEST_DIR / "db" / "world" / "data" / f"{victim_id}.sql"
	original = ASSETS / "server" / "db" / "world" / "data" / f"{victim_id}.sql"
	if not victim.exists():
		fail(f"could not find world data migration {victim_id} in the staged run dir to corrupt")
	world_before = get_schema_state(connection, names.world)
	with open(victim, "ab") as handle:
		handle.write("\nDELETE FROM `items` WHERE `id` < 0;\r\n".encode("utf-8"))
	result = alone(world_exe, "worldserver.log", ["--run-seconds", "2"])
	assert_refused(result, world_listening, victim_id, "edited applied data migration")
	if get_schema_state(connection, names.world) != world_before:
		fail("the refused boot changed the world schema")
	say(f"      edit to {victim_id} refused by name, boot aborted, schema untouched")

	# Restoring the original bytes must let the schema open again: the refusal changed nothing.
	shutil.copyfile(original, victim)
	result = alone(world_exe, "worldserver.log", ["--run-seconds", "2"])
	assert_served(result, world_listening, "restored data migration")
	say("      restored file boots again, no ERROR")

	# HB-0143: a DELETED applied data migration is refused by name too (Schemata's refuse_missing, rc.15). With the
	# newest baseline gone the older one becomes the list, and the missing id is still refused first.
	victim.unlink()
	result = alone(world_exe, "worldserver.log", ["--run-seconds", "2"])
	line = assert_refused(result, world_listening, victim_id, "deleted applied data migration")
	if f"no file for {victim_id}" not in result.log:
		fail(f"the deleted migration {victim_id} was refused, but not listed as a recorded migration with no file: {line}")
	if get_schema_state(connection, names.world) != world_before:
		fail("the boot refused for a deleted migration changed the world schema")
	say(f"      delete of {victim_id} refused by name, boot aborted, schema untouched")
	shutil.copyfile(original, victim)
	result = alone(world_exe, "worldserver.log", ["--run-seconds", "2"])
	assert_served(result, world_listening, "restored deleted data migration")
	say("      restored file boots again, no ERROR")

	# -----------------------------------------------------------------------------------------------
	say("[8/10] duplicate-prefix abort - two data migrations at one NNNN must refuse")

	dup_prefix = victim_id[:4]
	dup_path = TEST_DIR / "db" / "world" / "data" / f"{dup_prefix}_duplicate_probe.sql"
	dup_path.write_text("-- release: 0.0.1-alpha\n-- duplicate-prefix probe written by db_migrate_verify.py\nDELETE FROM `items` WHERE `id` < 0;\n",
		encoding="utf-8-sig", newline="")
	result = alone(world_exe, "worldserver.log", ["--run-seconds", "2"])
	assert_refused(result, world_listening, dup_prefix, "duplicate data-migration prefix")
	dup_path.unlink()
	say(f"      duplicate prefix {dup_prefix} refused and boot aborted")

	# -----------------------------------------------------------------------------------------------
	say("[9/10] the name guard - a schema name outside the admitted set is refused before connecting")

	guard = db.SchemaNames(f"{GUARD_PREFIX}_world", f"{GUARD_PREFIX}_player", f"{GUARD_PREFIX}_gamedata", f"{GUARD_PREFIX}_logistics")
	state.json_connection = {"host": connection["host"], "port": DEAD_PORT, "user": connection["user"], "password": connection["password"]}
	write_world_json(guard)
	result = alone(world_exe, "worldserver.log", ["--run-seconds", "2"])
	line = assert_refused(result, world_listening, guard.world, "schema name outside the admitted set")
	if re.search(r"Can't connect|\b2003\b", result.log):
		fail("the guard let the name reach a connect attempt - it must refuse BEFORE connecting")
	for name in guard:
		if vs.test_verify_schema_exists(name, connection):
			fail(f"{name} exists on the server")
	say(f"      refused before connecting: {line[:120]}")
	state.json_connection = connection
	write_world_json(names)

	# -----------------------------------------------------------------------------------------------
	say("[10/10] the live upgrade - copies of the live schemas booted by this build")

	upgrade = db.new_verify_schema_names("upgrade")
	state.upgrade = upgrade
	say(f"      copies {upgrade.world}, _player, _gamedata")
	for kind in UPGRADE_ORDER:
		live = LIVE_SCHEMAS[kind]
		if not vs.test_verify_schema_exists(live, connection):
			fail(f"the live schema {live} does not exist - nothing to upgrade")
		dump_file = TEST_DIR / f"upgrade_{kind}.sql"
		# --hex-blob: BINARY columns (HB-0886 tokens and digests) dump as hex, so the dump stays valid UTF-8.
		db.invoke_mysql_process("mysqldump.exe", ["--default-character-set=utf8mb4", "--single-transaction", "--set-gtid-purged=OFF",
			"--hex-blob", f"--result-file={dump_file}", live], connection)
		# Cross-schema keys name their parent schema: point them at the copies, never at the live schemas.
		text = dump_file.read_bytes().decode("utf-8")
		for other in UPGRADE_ORDER:
			text = text.replace(f"`{LIVE_SCHEMAS[other]}`.", f"`{getattr(upgrade, other)}`.")
		dump_file.write_bytes(text.encode("utf-8"))
		db.invoke_mysql(f"CREATE DATABASE `{getattr(upgrade, kind)}` CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_bin",
			connection=connection, allow_write=True, no_binlog=True)
		db.invoke_mysql(schema=getattr(upgrade, kind), input_file=str(dump_file), connection=connection, allow_write=True)
		dump_file.unlink()
		live_ids = vs.get_verify_applied_data_migrations(getattr(upgrade, kind), connection)
		say("      {0:<9} copied from {1}: {2} data migration(s) already recorded".format(kind, live, len(live_ids)))
	leaked = scalar("SELECT COUNT(*) FROM information_schema.KEY_COLUMN_USAGE WHERE TABLE_SCHEMA IN "
		f"('{upgrade.world}', '{upgrade.player}', '{upgrade.gamedata}') AND REFERENCED_TABLE_SCHEMA IN ('hb_world', 'hb_player', 'hb_gamedata')")
	if int(leaked) != 0:
		fail(f"a copy still holds {leaked} key column(s) pointing at a live schema")

	write_world_json(upgrade)
	vs.write_verify_server_config(TEST_DIR / "loginserver.json", login_settings, upgrade, connection)
	pair = vs.invoke_verify_server_pair(TEST_DIR, world_exe, login_exe, run_seconds=2)
	if pair.timed_out:
		fail("the upgrade pair did not exit within the timeout (stopped)")
	served = world_listening in pair.world_log and login_listening in pair.login_log
	if served:
		assert_served(as_run(pair.world_exit, pair.world_log), world_listening, "world server, live upgrade")
		assert_served(as_run(pair.login_exit, pair.login_log), login_listening, "login server, live upgrade")
		say("      an ordinary boot upgrades the live schemas: no DEV opt-in needed")
	else:
		# The owner's refusal, from either log: the other server only logs its wait for that schema running out, which
		# can come first in the text (HB-0898: login refuses player at once, the world's wait ERROR is 300 s later).
		# A refusal runs over several lines (the ways through, DEV opt-in included), read up to the next log line.
		logs = pair.world_log + "\n" + pair.login_log
		start = logs.find("schema refused")
		if start >= 0:
			end = logs.find("\n[", start)
			refusal = logs[start:end if end >= 0 else len(logs)]
		else:
			refusal = vs.get_verify_first_error(logs) or ""
		if "destructive" not in refusal:
			fail(f"the live upgrade was refused, and not as destructive: {refusal}")
		say(f"      an ordinary boot refuses (destructive): {refusal[:140]}")
		pair = vs.invoke_verify_server_pair(TEST_DIR, world_exe, login_exe, run_seconds=2,
			world_arguments=["--allow-destructive-schema"], login_arguments=["--allow-destructive-schema"])
		if pair.timed_out:
			fail("the opt-in upgrade pair did not exit within the timeout (stopped)")
		assert_served(as_run(pair.world_exit, pair.world_log), world_listening, "world server, live upgrade, DEV opt-in")
		assert_served(as_run(pair.login_exit, pair.login_log), login_listening, "login server, live upgrade, DEV opt-in")
		say("      the DEV opt-in upgrades them: the live boot needs --allow-destructive-schema")
	for kind in built_kinds:
		recorded = vs.get_verify_applied_data_migrations(getattr(upgrade, kind), connection)
		missing = [i for i in data_ids[kind] if i not in recorded]
		if missing:
			fail(f"{getattr(upgrade, kind)} did not apply {', '.join(missing)}")
		say("      {0:<9} upgraded: {1} data migration(s) recorded, none pending".format(kind, len(recorded)))
	write_world_json(names)

	# -----------------------------------------------------------------------------------------------
	total = state.legacy_count["player"] + state.legacy_count["world"] + state.legacy_count["gamedata"]
	say("")
	say("PASS: all four schemas built from the model ({0} frozen chain files linted), stamped, data migrations applied, reboot a no-op, {1} cross-schema keys enforced (orphans refused, cascade works), destructive drift refused then copied and applied under the DEV opt-in, edited migration refused, deleted migration refused, duplicate prefixes refused, names outside the admitted set refused before connecting, the live schemas' copies upgraded by this build".format(
		total, len(CROSS_SCHEMA_KEYS)))
	return 0


def main() -> int:
	vs.setup_console()
	parser = argparse.ArgumentParser(description="Auto-test for the database schema + data-migration system, all schemas, on MySQL.")
	parser.add_argument("--configuration", choices=["Debug"], default="Debug")
	parser.add_argument("--msbuild", default=vs.DEFAULT_MSBUILD)
	parser.add_argument("--lint-only", action="store_true", help="step 1 alone: no build, no MySQL, nothing written")
	parser.add_argument("--chain-manifest", default=str(DEFAULT_MANIFEST), help="check the chain against another manifest")
	parser.add_argument("--write-chain-manifest", action="store_true", help="write the manifest once; refuses if it exists")
	# use the existing build output (a build of helbreath.slnx is a critical section - one at a time)
	parser.add_argument("--no-build", action="store_true")
	return run(parser.parse_args())


if __name__ == "__main__":
	sys.exit(main())
