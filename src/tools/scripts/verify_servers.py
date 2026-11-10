"""verify_servers.py - server plumbing shared by the verify scripts on MySQL (plan
.claude/design/plans/completed/mysql_transition.md sect. 7). Import it (no side
effects on import):

    import verify_servers as vs
    connection = vs.db_schemas.get_db_connection()
    names = vs.db_schemas.new_verify_schema_names("boot")
    vs.write_verify_server_config(dir / "worldserver.json", world_settings, names, connection)
    run = vs.invoke_verify_server_pair(dir, world_exe, login_exe, run_seconds=2)
    ...
    vs.stop_verify_servers(); vs.db_schemas.remove_verify_schemas([...], connection)

WHY A PAIR. Under MySQL the two servers each own schemas (login: player; world: world + gamedata + logistics)
and each waits, bounded, for the other's: the login server waits for world, the world server waits for
player. So a serving world needs a login server beside it, and "world first, then login once it listens"
DEADLOCKS - the world never listens before player exists. Both start together; the order does not matter.
Once all schemas are built, either server boots alone, which the refusal steps rely on.

Every process started here is tracked; stop_verify_servers stops those and nothing else (a running
worldserver / loginserver may be the dev pair or the user's).
"""

import json
import math
import re
import subprocess
import sys
import time
from pathlib import Path
from types import SimpleNamespace

sys.path.insert(0, str(Path(__file__).resolve().parent))
import db_schemas  # noqa: E402,F401  (re-exported for callers: vs.db_schemas)

REPO_ROOT = Path(__file__).resolve().parents[3]
SCRIPTS_DIR = Path(__file__).resolve().parent

# The contract's bounded schema wait (c2_contract.md sect. 1.4), written into every verify json.
READY_WAIT_SECONDS = 300
# A cold boot seeds the world (the 0004 baseline, ~53k rows) before either server listens; the bound
# is the schema wait itself plus the seed's own margin.
BOOT_TIMEOUT_SECONDS = 600
POLL_SECONDS = 0.2
EXIT_WAIT_SECONDS = 5

# Log lines the scripts assert on - one place, so a wording change is one edit.
WORLD_LISTENING = "world: game port listening on port {0}"
LOGIN_LISTENING = "login server listening on port {0}"
LINK_VERIFIED = "login link verified"
LINK_AGREED = "agreed with the world server"
LINK_MISMATCH = "hb_schema mismatch"

EXPECTED_COLLATION = "utf8mb4_0900_bin"
EXPECTED_CHANNEL = "DEV"
LEADING_SCAN_LINES = 40
BASELINE_PATTERN = re.compile(r"^--\s*baseline\s*$", re.MULTILINE)
CONTENT_SHA_PATTERN = re.compile(r"^--\s*content sha256:\s*([0-9a-f]{64})\s*$")
FIRST_ERROR_PATTERN = re.compile(r"^.*\[ERROR\].*$", re.MULTILINE)

_started = []


class VerifyFail(Exception):
	"""A verification step failed; the message is what the script prints after FAIL:."""


def write_verify_json(path, value) -> None:
	"""UTF-8 without a BOM."""
	Path(path).write_text(json.dumps(value, indent="\t"), encoding="utf-8", newline="\n")


def new_verify_database_block(names, connection, ready_wait_seconds=READY_WAIT_SECONDS) -> dict:
	"""The json "database" block both servers read (plan sect. 6), naming this run's hb_verify_ schemas."""
	return {
		"host": connection["host"],
		"port": connection["port"],
		"user": connection["user"],
		"password": connection["password"],
		"ready_wait_seconds": ready_wait_seconds,
		"schemas": {"world": names.world, "player": names.player, "gamedata": names.gamedata, "logistics": names.logistics},
	}


def write_verify_server_config(path, settings, names, connection, ready_wait_seconds=READY_WAIT_SECONDS) -> None:
	"""A server json: settings plus the "database" block."""
	config = dict(settings)
	config["database"] = new_verify_database_block(names, connection, ready_wait_seconds)
	write_verify_json(path, config)


def deploy_server_assets(destination) -> None:
	"""Stage the server's OWN assets (db migrations + its .map copy + the MySQL DLLs) into destination, exactly
	as the real bin/server deploy does (deploy_assets.py)."""
	result = subprocess.run([sys.executable, str(SCRIPTS_DIR / "deploy_assets.py"), "--side", "server", "--dest", str(destination)],
		capture_output=True, text=True)
	if result.returncode != 0:
		raise VerifyFail(f"deploy_assets.py failed ({result.returncode}): {(result.stdout + result.stderr).strip()[-300:]}")


def start_verify_server(exe, directory, arguments=(), log_name=None):
	"""Start a server hidden, in directory, and track it. Its old log is deleted first so a stale line can
	never satisfy a wait."""
	exe = Path(exe)
	if not exe.exists():
		raise VerifyFail(f"missing {exe} - build it first")
	if log_name:
		log = Path(directory) / log_name
		if log.exists():
			log.unlink()
	process = subprocess.Popen([str(exe)] + [str(a) for a in arguments], cwd=str(directory),
		creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0), stdin=subprocess.DEVNULL,
		stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
	_started.append(process)
	return process


def _stop(process) -> None:
	if process.poll() is None:
		try:
			process.kill()
		except OSError:
			pass
		try:
			process.wait(EXIT_WAIT_SECONDS)
		except subprocess.TimeoutExpired:
			pass


def stop_verify_servers() -> None:
	"""Stop every process this run started that is still running - and only those."""
	for process in _started:
		_stop(process)


def wait_verify_exit(processes, timeout_seconds=BOOT_TIMEOUT_SECONDS) -> bool:
	"""Wait for every process to exit; False (and the survivors stopped) on a timeout."""
	deadline = time.monotonic() + timeout_seconds
	for process in processes:
		left = max(0.0, deadline - time.monotonic())
		try:
			process.wait(left)
		except subprocess.TimeoutExpired:
			for other in processes:
				_stop(other)
			return False
	return True


def _log_has(log_file, pattern) -> bool:
	try:
		text = Path(log_file).read_text(encoding="utf-8", errors="replace")
	except OSError:
		return False
	return re.search(pattern, text) is not None


def wait_verify_log_line(log_file, pattern, processes=(), timeout_seconds=BOOT_TIMEOUT_SECONDS) -> str:
	"""Wait until log_file holds a line matching pattern (a regex). Returns 'found', 'exited' (any of
	processes exited first) or 'timeout'."""
	deadline = time.monotonic() + timeout_seconds
	while time.monotonic() < deadline:
		if _log_has(log_file, pattern):
			return "found"
		for process in processes:
			if process.poll() is not None:
				# One last look: the line may have landed just before the exit.
				return "found" if _log_has(log_file, pattern) else "exited"
		time.sleep(POLL_SECONDS)
	return "timeout"


def read_verify_log(path) -> str:
	try:
		return Path(path).read_text(encoding="utf-8-sig", errors="replace")
	except OSError:
		return ""


def get_verify_first_error(log):
	"""The first [ERROR] line of a log, or None."""
	match = FIRST_ERROR_PATTERN.search(log)
	return match.group(0).strip() if match else None


def invoke_verify_server_pair(directory, world_exe, login_exe, run_seconds=2, world_arguments=(), login_arguments=(),
		timeout_seconds=BOOT_TIMEOUT_SECONDS):
	"""Boot login + world together with --run-seconds and wait for both to exit on their own."""
	seconds = str(run_seconds)
	world = start_verify_server(world_exe, directory, ["--run-seconds", seconds] + list(world_arguments), "worldserver.log")
	login = start_verify_server(login_exe, directory, ["--run-seconds", seconds] + list(login_arguments), "loginserver.log")
	finished = wait_verify_exit([world, login], timeout_seconds + int(math.ceil(float(run_seconds))))
	return SimpleNamespace(timed_out=not finished, world_exit=world.returncode, login_exit=login.returncode,
		world_log=read_verify_log(Path(directory) / "worldserver.log"), login_log=read_verify_log(Path(directory) / "loginserver.log"))


def invoke_verify_server_pair_until_serving(directory, world_exe, login_exe, world_port, login_port, hold_seconds=2,
		timeout_seconds=BOOT_TIMEOUT_SECONDS):
	"""For a build without --run-seconds (Release compiles it out with DEF_CLAUDE_TESTING): boot login + world,
	wait until both log their listening line, keep them up hold_seconds, then stop them. The exit codes are
	those of a forced stop, so callers judge the logs only."""
	directory = Path(directory)
	world = start_verify_server(world_exe, directory, [], "worldserver.log")
	login = start_verify_server(login_exe, directory, [], "loginserver.log")
	pair = [world, login]
	waits = [(directory / "worldserver.log", WORLD_LISTENING.format(world_port)),
		(directory / "loginserver.log", LOGIN_LISTENING.format(login_port))]
	# One deadline for both waits, as the Debug path has one bound for the whole run.
	deadline = time.monotonic() + timeout_seconds
	state = "found"
	for log_file, text in waits:
		left = max(1, int(deadline - time.monotonic()))
		state = wait_verify_log_line(log_file, re.escape(text), pair, left)
		if state != "found":
			break
	# A server that dies during the hold has already logged its listening line, so the hold watches the processes.
	died = False
	if state == "found":
		hold_end = time.monotonic() + hold_seconds
		while not died and time.monotonic() < hold_end:
			died = world.poll() is not None or login.poll() is not None
			time.sleep(POLL_SECONDS)
		died = died or world.poll() is not None or login.poll() is not None
	stop_verify_servers()
	return SimpleNamespace(timed_out=(state == "timeout"), wait_state=state, died=died, world_exit=world.returncode,
		login_exit=login.returncode, world_log=read_verify_log(directory / "worldserver.log"),
		login_log=read_verify_log(directory / "loginserver.log"))


def invoke_verify_server_alone(directory, exe, log_name, arguments=(), timeout_seconds=BOOT_TIMEOUT_SECONDS):
	"""Boot ONE server and wait for it to exit (a refusal exits at once; a boot runs --run-seconds)."""
	process = start_verify_server(exe, directory, arguments, log_name)
	finished = wait_verify_exit([process], timeout_seconds)
	return SimpleNamespace(timed_out=not finished, exit=process.returncode, log=read_verify_log(Path(directory) / log_name))


def invoke_verify_scalar(query, schema=None, connection=None):
	"""One value from one query (the first column of the first row), or None."""
	lines = db_schemas.invoke_mysql(query, schema=schema, connection=connection)
	if not lines:
		return None
	return lines[0].split("\t")[0]


def test_verify_schema_exists(name, connection) -> bool:
	found = invoke_verify_scalar(f"SELECT COUNT(*) FROM information_schema.SCHEMATA WHERE SCHEMA_NAME = '{name}'", connection=connection)
	return int(found) == 1


def get_verify_leading_comments(path) -> str:
	"""The run of blank / -- lines at the very top of a migration file, as the loader's parse_header reads it."""
	leading = []
	for line in re.split(r"\r?\n", Path(path).read_text(encoding="utf-8-sig", errors="replace")):
		trimmed = line.strip()
		if trimmed == "":
			continue
		if not trimmed.startswith("--"):
			break
		leading.append(trimmed)
	return "\n".join(leading)


def _sql_files(directory):
	directory = Path(directory)
	if not directory.exists():
		return []
	return sorted((f for f in directory.iterdir() if f.is_file() and f.suffix.lower() == ".sql"), key=lambda f: f.name.lower())


def get_verify_data_migration_ids(data_directory) -> list:
	"""The data migration ids a FRESH schema runs: the newest -- baseline file onward."""
	data = _sql_files(data_directory)
	first = 0
	for index, file in enumerate(data):
		if BASELINE_PATTERN.search(get_verify_leading_comments(file)):
			first = index
	return [f.stem for f in data[first:]]


def get_verify_applied_data_migrations(schema, connection) -> list:
	"""The data migration ids Schemata's history records as applied in a schema (none when it has no history table yet)."""
	table = invoke_verify_scalar("SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA = '%s' "
		"AND TABLE_NAME = '__schemata_migrations'" % schema, connection=connection)
	if int(table) == 0:
		return []
	return db_schemas.invoke_mysql("SELECT id FROM __schemata_migrations ORDER BY id", schema=schema, connection=connection)


def get_verify_schema_problem(schema, data_ids, connection):
	"""What a schema built from the model must hold (c2_contract.md sect. 1.3, 3.2, 4.1): the default collation,
	the environment stamp, no retired schema_migrations table, and exactly the expected data migrations
	recorded in Schemata's history. None when it holds, else the first problem."""
	collation = invoke_verify_scalar(f"SELECT DEFAULT_COLLATION_NAME FROM information_schema.SCHEMATA WHERE SCHEMA_NAME = '{schema}'", connection=connection)
	if collation is None:
		return f"{schema} does not exist"
	if collation != EXPECTED_COLLATION:
		return f"{schema} default collation is {collation}, expected {EXPECTED_COLLATION}"

	stamp = db_schemas.invoke_mysql("SELECT id, channel, created_at FROM database_environment ORDER BY id", schema=schema, connection=connection)
	if len(stamp) != 1:
		return f"{schema} database_environment holds {len(stamp)} row(s), expected 1"
	fields = stamp[0].split("\t")
	if fields[0] != "1" or fields[1] != EXPECTED_CHANNEL or int(fields[2]) <= 0:
		return f"{schema} environment stamp is ({stamp[0].replace(chr(9), ', ')}), expected (1, {EXPECTED_CHANNEL}, <unix seconds>)"

	retired = invoke_verify_scalar(f"SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA = '{schema}' AND TABLE_NAME = 'schema_migrations'", connection=connection)
	if int(retired) != 0:
		return f"{schema} still holds the retired schema_migrations table (HB-0227)"

	applied = get_verify_applied_data_migrations(schema, connection)
	expected = sorted(data_ids, key=str.lower)
	if ",".join(applied) != ",".join(expected):
		return f"{schema} records data migration(s) [{', '.join(applied)}], expected [{', '.join(expected)}]"
	return None


def get_verify_seed_header(data_directory):
	"""The content hash a fresh <kind> database must hold: the '-- content sha256:' of the NEWEST data migration
	from the newest -- baseline onward (HB-0331). One that states none yields content_sha256 None naming that
	file. Returns SimpleNamespace(file, id, content_sha256) or None."""
	baseline = None
	for file in _sql_files(data_directory):
		head = file.read_text(encoding="utf-8-sig", errors="replace").splitlines()[:LEADING_SCAN_LINES]
		leading = []
		for line in head:
			trimmed = line.strip()
			if trimmed == "":
				continue
			if not trimmed.startswith("--"):
				break
			leading.append(trimmed)
		is_baseline = any(re.match(r"^--\s*baseline\s*$", line) for line in leading)
		if not is_baseline and baseline is None:
			continue
		content_hash = None
		for line in leading:
			match = CONTENT_SHA_PATTERN.match(line)
			if match:
				content_hash = match.group(1)
		baseline = SimpleNamespace(file=file, id=file.stem, content_sha256=content_hash)
	return baseline


def get_verify_world_header_problem(world_data_directory):
	"""None when the newest world data migration (baseline onward) states a '-- content sha256:' header,
	else a message naming the file (HB-0553: a migration without one passed db_migrate_verify and failed
	world_boot_verify)."""
	seed = get_verify_seed_header(world_data_directory)
	if seed is None:
		return f"no -- baseline world seed under {world_data_directory}"
	if not seed.content_sha256:
		return f"{seed.file.name} states no '-- content sha256:' header"
	return None


def get_verify_world_hash_problem(world_data_directory, world_schema, config_path):
	"""None when the world content hash measured on `world_schema` (extract_world_seed.py --hash --mysql)
	equals the newest data migration's header, else a message. `config_path` is a worldserver.json that
	names the schema's database connection."""
	problem = get_verify_world_header_problem(world_data_directory)
	if problem is not None:
		return problem
	seed = get_verify_seed_header(world_data_directory)
	hashed = subprocess.run([sys.executable, str(SCRIPTS_DIR / "extract_world_seed.py"), "--hash", "--mysql", world_schema,
		"--config", str(config_path)], capture_output=True, text=True, errors="replace")
	output = (hashed.stdout + hashed.stderr).splitlines()
	summary = [re.match(r"^content sha256 ([0-9a-f]{64}) ", line) for line in output]
	summary = [match for match in summary if match]
	if hashed.returncode != 0 or len(summary) != 1:
		return f"extract_world_seed.py --hash --mysql {world_schema} failed (exit {hashed.returncode}): {' | '.join(output[-3:])}"
	measured = summary[0].group(1)
	if measured != seed.content_sha256:
		return f"world content hash {measured} != {seed.id}'s header {seed.content_sha256} - the seed did not land whole"
	return None


# ---- helpers shared by the verify scripts' main() flows -------------------------------------------------

DEFAULT_MSBUILD = r"C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe"
PLATFORM = "x64"


def setup_console() -> None:
	"""Server logs may carry non-ASCII; never let a print take the script down (cp1252 console)."""
	for stream in (sys.stdout, sys.stderr):
		try:
			stream.reconfigure(errors="replace")
		except Exception:
			pass


def say(text: str) -> None:
	print(text, flush=True)


def require_staged_map() -> None:
	if not (REPO_ROOT / "stage" / "shared" / "maps" / "travelerzone.map").exists():
		raise VerifyFail("stage/shared/maps/travelerzone.map missing - run map_convert_verify.ps1 first")


# 2 projects x 6 compilers: a bare /m lagged the user's machine; keep builds under 50% of RAM (user, 2026-11-04;
# environment/2.1-build.md)
BUILD_WORKER_FLAGS = ["/m:2", "/p:CL_MPCount=6"]


def build_projects(msbuild, projects, configuration) -> None:
	"""MSBuild each src-relative project; raises VerifyFail('build failed: <project>') on a non-zero exit."""
	for project in projects:
		code = subprocess.call([str(msbuild), str(REPO_ROOT / "src" / project), f"/p:Configuration={configuration}",
			f"/p:Platform={PLATFORM}", f"/p:SolutionDir={REPO_ROOT}\\", *BUILD_WORKER_FLAGS, "/v:minimal", "/nologo",
			"/nodeReuse:false"])
		if code != 0:
			raise VerifyFail(f"build failed: {project}")


def drop_run_schemas(names, connection, indent):
	"""Drop this run's schemas and print each line prefixed with indent; returns False when the drop failed."""
	try:
		for line in db_schemas.remove_verify_schemas([names.logistics, names.gamedata, names.player, names.world], connection):
			say(f"{indent}{line}")
	except Exception as error:
		say(f"FAIL: could not drop this run's schemas: {error}")
		return False
	return True


def fresh_run_dir(path) -> Path:
	"""Empty, recreate and return path (the throwaway run directory)."""
	import shutil
	path = Path(path)
	if path.exists():
		shutil.rmtree(path)
	path.mkdir(parents=True, exist_ok=True)
	return path
