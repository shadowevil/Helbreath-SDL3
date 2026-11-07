"""world_boot_verify.py - auto-test for the map registry, spawn validation, the schemas' migration history
and the world seed's content.

Boots the world server against a fresh, isolated set of MySQL schemas, with an explicit config whose
assets_dir points at a staged server run dir. Confirms the world map registry seeds, the active map
('travelerzone') loads from its compiled .map, the starting map's initial spawn point resolves to a valid
(walkable, in-bounds) tile, every schema is built from the model with its stamp and data migrations
recorded, and the world schema's CONTENT hashes to the value its seed's header states. Reads the servers'
log files rather than stdout. Exits non-zero on failure.

ON MYSQL (plan sect. 7). The run owns hb_verify_boot_<UTC stamp>_{world,player,gamedata}. The LOGIN server
runs beside the world: the world waits (bounded) for player, which only the login server ensures, so a
world alone never serves. Both start together. Every hb_verify_ schema older than 24 h is swept first and
this run's are dropped at the end, on failure too.

The servers MUST be given --run-seconds: run(0) never returns, so a bare launch hangs this script instead of
failing. --run-seconds counts from each server's loop start, after its schema waits. Release compiles
--run-seconds out (DEF_CLAUDE_TESTING), so there the script waits for both listening lines, holds 2 s, and
stops the pair itself (HB-0140).

THE PowerShell ORIGINAL REPORTED PASS ON A SERVER THAT NEVER SERVED, until 2026-09-08. Two defects combined:
  * it configured port 12201 and let interserver_port default to 12301 - the two ports the dev pair holds,
    so beside the running dev servers the test server could not bind (bug 0011);
  * EVERY LINE IT ASSERTED ON IS LOGGED DURING CONSTRUCTION, before run() binds anything. So the bind failed,
    run() returned 1, and every assertion still passed.
Both halves stay fixed below - ports that miss the dev pair, and an assertion on a line that only exists
AFTER both listeners bind, plus a blanket check for any ERROR line.

    python world_boot_verify.py [--configuration Debug|Release] [--no-build]
"""

import argparse
import re
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import verify_servers as vs  # noqa: E402
from verify_servers import VerifyFail, say  # noqa: E402

db = vs.db_schemas
REPO_ROOT = vs.REPO_ROOT
SCRIPTS_DIR = Path(__file__).resolve().parent

# Ports chosen to miss the dev pair (12100 / 12201 / 12301) and every other verify script.
LOGIN_PORT = 12192
GAME_PORT = 12292
INTERSERVER_PORT = 12392
HOLD_SECONDS = 2
SPAWN_LINE = r"initial spawn \(134,37\) dir 4 is valid"
RELEASE_LINE = r"release:\s*\S"


def run(args) -> int:
	configuration = args.configuration
	bin_dir = REPO_ROOT / "build" / "bin" / vs.PLATFORM / configuration.lower()
	world_exe = bin_dir / "worldserver.exe"
	login_exe = bin_dir / "loginserver.exe"
	test_dir = REPO_ROOT / "build" / "worldtest"
	exit_code = 1
	connection = None
	names = None
	try:
		# The world server reads the compiled map; make sure it exists (Phase A output).
		vs.require_staged_map()
		if args.no_build:
			say(f"[1/5] using the existing worldserver + loginserver build ({configuration})")
		else:
			say(f"[1/5] building worldserver + loginserver ({configuration})")
			vs.build_projects(args.msbuild, ["server\\server.vcxproj", "loginserver\\loginserver.vcxproj"], configuration)
		for exe in (world_exe, login_exe):
			if not exe.exists():
				raise VerifyFail(f"{exe} not found")

		say("[2/5] booting the pair against fresh hb_verify_ schemas")
		connection = db.get_db_connection()
		for line in db.remove_stale_verify_schemas(24, connection):
			say(f"      {line}")
		names = db.new_verify_schema_names("boot")
		say(f"      schemas {names.world}, _player, _gamedata")

		vs.fresh_run_dir(test_dir)
		# stage the server's OWN assets (db migrations + its own .map copy + the MySQL DLLs) into the throwaway run dir
		vs.deploy_server_assets(test_dir)

		world = {"bind_address": "127.0.0.1", "port": GAME_PORT, "interserver_port": INTERSERVER_PORT, "max_players": 50,
			"assets_dir": str(test_dir)}
		login = {"bind_address": "127.0.0.1", "port": LOGIN_PORT, "max_connections": 10,
			"password_pepper": "00112233445566778899aabbccddeeff",
			"machine_salt": "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff", "assets_dir": str(test_dir), "world_address": "127.0.0.1",
			"world_interserver_port": INTERSERVER_PORT, "world_game_port": GAME_PORT}
		world_config = test_dir / "worldserver.json"
		vs.write_verify_server_config(world_config, world, names, connection)
		vs.write_verify_server_config(test_dir / "loginserver.json", login, names, connection)

		started = time.monotonic()
		if configuration == "Release":
			# Release has no --run-seconds (DEF_CLAUDE_TESTING), so the script stops the pair once both serve (HB-0140).
			result = vs.invoke_verify_server_pair_until_serving(test_dir, world_exe, login_exe, GAME_PORT, LOGIN_PORT, HOLD_SECONDS)
			if result.died:
				raise VerifyFail("a server exited during the 2 s hold after both were serving")
			if result.wait_state == "exited":
				raise VerifyFail("a server exited before serving (first ERROR: %s)" % vs.get_verify_first_error(result.world_log + result.login_log))
		else:
			result = vs.invoke_verify_server_pair(test_dir, world_exe, login_exe, run_seconds=HOLD_SECONDS)
		say("      cold boot to serving + 2 s hold: %.1f s" % (time.monotonic() - started))
		if result.timed_out:
			raise VerifyFail(f"the pair did not exit within {vs.BOOT_TIMEOUT_SECONDS} s of a cold boot (stopped)")

		say("[3/5] checking the pair served, registry + spawn validation")
		log = result.world_log
		if log == "":
			raise VerifyFail(f"no worldserver.log produced in {test_dir}")
		# THE ASSERTION WHOSE ABSENCE PRODUCED THE FALSE PASS. This line is printed inside run(), after both
		# listeners bind; everything below it is logged during construction and cannot distinguish a serving
		# server from one that constructed and returned 1.
		if vs.WORLD_LISTENING.format(GAME_PORT) not in log:
			raise VerifyFail(f"world server never reached a SERVING state (exit {result.world_exit}; first ERROR: {vs.get_verify_first_error(log)})")
		if vs.LOGIN_LISTENING.format(LOGIN_PORT) not in result.login_log:
			raise VerifyFail(f"login server never reached a SERVING state (exit {result.login_exit}; first ERROR: {vs.get_verify_first_error(result.login_log)})")
		sides = (("world", log), ("login", result.login_log))
		for side, text in sides:
			first_error = vs.get_verify_first_error(text)
			if first_error is not None:
				raise VerifyFail(f"{side} server logged an ERROR: {first_error}")
		# A login and world exe built from different source states refuse their link at WARN level, which the ERROR
		# scan above misses (2026-10-07: a stale loginserver passed here and broke the dev pair).
		for side, text in sides:
			mismatch = re.search(r"hb_schema mismatch[^\r\n]*", text)
			if mismatch:
				raise VerifyFail(f"{side} server refused the world link: {mismatch.group(0)}")
		# The per-map and spawn lines are DEBUG-level, so Release proves the load by the INFO total instead.
		if configuration == "Debug":
			if "map 'travelerzone' loaded" not in log:
				raise VerifyFail("active map 'travelerzone' not loaded from registry")
			if not re.search(SPAWN_LINE, log):
				raise VerifyFail("starting spawn did not validate at (134,37)")
		elif not re.search(r"map service: (\d+) of \1 map\(s\) loaded", log):
			raise VerifyFail("not every active map loaded from registry")

		say("[4/5] checking world + gamedata + player + logistics: stamp, collation, no retired table, data migrations")
		# Schema is code-first (Schemata): a fresh schema is built from the C++ model with its environment stamp and
		# no retired schema_migrations table (HB-0227), then runs its data migrations from the newest `-- baseline`
		# file onward. Expected values are derived from the files, never hardcoded.
		for kind in ("world", "gamedata", "player", "logistics"):
			chain = REPO_ROOT / "stage" / "server" / "db" / kind
			data_dir = chain / "data"
			steps = sorted(chain.glob("*.sql")) + (sorted(data_dir.glob("*.sql")) if data_dir.exists() else [])
			for step in steps:
				if not re.search(r"^--\s*release:\s*\S", vs.get_verify_leading_comments(step), re.MULTILINE):
					raise VerifyFail(f"{kind}/{step.name} has no '-- release:' header in its LEADING comment block")
			ids = vs.get_verify_data_migration_ids(data_dir)
			problem = vs.get_verify_schema_problem(getattr(names, kind), ids, connection)
			if problem is not None:
				raise VerifyFail(problem)
			say("      %-9s built from the model, stamped %s, %d data migration(s) recorded" % (kind, vs.EXPECTED_CHANNEL, len(ids)))
		if "declares no" in (log + result.login_log):
			raise VerifyFail("a migration was applied without a release declaration")

		say("[5/5] world content hash == the newest data migration's header (baseline onward)")
		seed = vs.get_verify_seed_header(REPO_ROOT / "stage" / "server" / "db" / "world" / "data")
		if seed is None:
			raise VerifyFail("no -- baseline world seed under stage/server/db/world/data")
		if not seed.content_sha256:
			raise VerifyFail(f"{seed.file.name} states no '-- content sha256:' header")
		hashed = subprocess.run([sys.executable, str(SCRIPTS_DIR / "extract_world_seed.py"), "--hash", "--mysql", names.world,
			"--config", str(world_config)], capture_output=True, text=True, errors="replace")
		hash_output = (hashed.stdout + hashed.stderr).splitlines()
		summary = [line for line in hash_output if re.match(r"^content sha256 ([0-9a-f]{64}) ", line)]
		if hashed.returncode != 0 or len(summary) != 1:
			raise VerifyFail(f"extract_world_seed.py --hash --mysql {names.world} failed (exit {hashed.returncode}): {' | '.join(hash_output[-3:])}")
		parsed = re.match(r"^content sha256 ([0-9a-f]{64}) \((\d+ table\(s\), \d+ row\(s\))\)", summary[0])
		measured = parsed.group(1)
		counts = parsed.group(2) if parsed else ""
		if measured != seed.content_sha256:
			raise VerifyFail(f"world content hash {measured} != {seed.id}'s header {seed.content_sha256} - the seed did not land whole")
		say(f"      {seed.id}: {measured} ({counts})")

		map_claim = "'travelerzone' active and loaded, initial spawn (134,37) valid" if configuration == "Debug" else "every active map loaded (spawn check is Debug-only)"
		say(f"PASS: world + login REACHED A SERVING STATE with no errors, registry seeded, {map_claim}, world/gamedata/player/logistics "
			f"built from the model, stamped and with their data migrations recorded, world content hash equals {seed.id}'s header")
		exit_code = 0
	except Exception as error:
		say(f"FAIL: {error}")
	finally:
		vs.stop_verify_servers()
		if names is not None and not vs.drop_run_schemas(names, connection, "      "):
			exit_code = 1
	return exit_code


def main() -> int:
	vs.setup_console()
	parser = argparse.ArgumentParser(description="Boot the world + login pair on fresh hb_verify_ schemas and verify registry, spawn, schemas and seed hash.")
	parser.add_argument("--configuration", choices=["Debug", "Release"], default="Debug")
	parser.add_argument("--msbuild", default=vs.DEFAULT_MSBUILD)
	# use the existing build output (a build of helbreath.slnx is a critical section - one at a time)
	parser.add_argument("--no-build", action="store_true")
	return run(parser.parse_args())


if __name__ == "__main__":
	sys.exit(main())
