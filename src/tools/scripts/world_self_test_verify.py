"""world_self_test_verify.py - Phase D auto-test for spawn validation + reservations.

Runs the world server's in-process self-test (--self-test, debug/testing only), which exercises the
spawn-validation logic (initial-point resolves and is walkable; unknown map, out-of-bounds, and blocked
tiles are rejected) and the reservation table (reserve, per-account supersede, single-use claim, cancel,
TTL sweep) without networking. Reads the server log and asserts every check passed. Exits non-zero on failure.

ON MYSQL (plan sect. 7). The run gets its own hb_verify_wself_<UTC stamp>_{world,player,gamedata} names; a
--self-test boot is WORLD-ONLY (c2_decisions.md): it ensures world and attaches nothing else, so it needs no
login server and must leave player and gamedata uncreated - asserted below. Every hb_verify_ schema older
than 24 h is swept first, and this run's are dropped at the end, on failure too.

    python world_self_test_verify.py [--configuration Debug] [--no-build]
"""

import argparse
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import check_self_test_fixture_ids as fixture_ids  # noqa: E402
import verify_servers as vs  # noqa: E402
from verify_servers import VerifyFail, say  # noqa: E402

db = vs.db_schemas
REPO_ROOT = vs.REPO_ROOT
SELF_TEST_PORT = 12293  # misses the dev pair (12201): the self-test binds nothing today, but a copy of this config must not collide
MAX_PLAYERS = 50


def run(args) -> int:
	exe = REPO_ROOT / "build" / "bin" / vs.PLATFORM / args.configuration.lower() / "worldserver.exe"
	test_dir = REPO_ROOT / "build" / "worldselftest"
	exit_code = 1
	connection = None
	names = None
	try:
		vs.require_staged_map()
		problems = fixture_ids.check(REPO_ROOT)  # HB-0667: a stray or duplicate fixture id fails before the run
		if problems:
			raise VerifyFail("self-test fixture ids: " + "; ".join(problems))
		if args.no_build:
			say(f"[1/3] using the existing worldserver build ({args.configuration})")
		else:
			say(f"[1/3] building worldserver ({args.configuration})")
			vs.build_projects(args.msbuild, ["server\\server.vcxproj"], args.configuration)
			# the PowerShell original named the failure 'worldserver build failed'
		if not exe.exists():
			raise VerifyFail(f"worldserver.exe not found at {exe}")

		say("[2/3] running world self-test on fresh hb_verify_ schemas")
		connection = db.get_db_connection()
		for line in db.remove_stale_verify_schemas(24, connection):
			say(f"      {line}")
		names = db.new_verify_schema_names("wself")
		say(f"      schemas {names.world} (+ _player, _gamedata named, never created)")

		vs.fresh_run_dir(test_dir)
		# stage the server's OWN assets (db migrations + its own .map copy + the MySQL DLLs) into the throwaway run dir
		vs.deploy_server_assets(test_dir)

		settings = {"bind_address": "127.0.0.1", "port": SELF_TEST_PORT, "max_players": MAX_PLAYERS, "assets_dir": str(test_dir)}
		vs.write_verify_server_config(test_dir / "worldserver.json", settings, names, connection)

		result = vs.invoke_verify_server_alone(test_dir, exe, "worldserver.log", ["--self-test"])
		if result.timed_out:
			raise VerifyFail(f"the self-test did not finish within {vs.BOOT_TIMEOUT_SECONDS} s (stopped)")

		say("[3/3] checking self-test results")
		log = result.log
		if log == "":
			raise VerifyFail(f"no worldserver.log produced in {test_dir}")
		failed_lines = [line.strip() for line in log.splitlines() if "self-test FAIL" in line]
		if failed_lines:
			for line in failed_lines:
				say(f"      {line}")
			raise VerifyFail(f"{len(failed_lines)} self-test check(s) failed (listed above; full log: {test_dir / 'worldserver.log'})")
		if "world self-test PASSED" not in log:
			raise VerifyFail(f"self-test did not report PASSED (exit {result.exit}); first ERROR: {vs.get_verify_first_error(log)}")
		if not vs.test_verify_schema_exists(names.world, connection):
			raise VerifyFail(f"the self-test boot did not create {names.world}")
		for other in (names.player, names.gamedata, names.logistics):
			if vs.test_verify_schema_exists(other, connection):
				raise VerifyFail(f"a world-only --self-test boot created {other} - it must ensure world alone")

		say("PASS: world spawn-validation and reservation self-test passed (world-only boot: world ensured, player, gamedata and logistics untouched)")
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
	parser = argparse.ArgumentParser(description="World server --self-test verification on fresh hb_verify_ schemas.")
	parser.add_argument("--configuration", choices=["Debug"], default="Debug")
	parser.add_argument("--msbuild", default=vs.DEFAULT_MSBUILD)
	# use the existing build output (a build of helbreath.slnx is a critical section - one at a time)
	parser.add_argument("--no-build", action="store_true")
	return run(parser.parse_args())


if __name__ == "__main__":
	sys.exit(main())
