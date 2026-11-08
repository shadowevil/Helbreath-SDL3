"""handoff_verify.py - Phase E integration test for the enter-game handshake.

Stands up the login + world servers against a fresh, isolated set of MySQL schemas, then runs the headless
handoff_probe through the full client->login flow: account create -> login -> character create -> enter game.
Asserts the inter-server link verified both servers' hb_schema hash, the probe reports a successful handoff
(a ticket + world endpoint), the world server reserved a slot, and the login server granted entry. Exits
non-zero on failure. Debug/testing build only.

ON MYSQL (plan sect. 7). The run owns hb_verify_handoff_<UTC stamp>_{world,player,gamedata}. The login server
ensures player and the world server ensures world + gamedata, each waiting (bounded) for the other's, so the
two start TOGETHER and this script waits for both "listening" lines - a cold seed takes longer than any fixed
sleep. Every hb_verify_ schema older than 24 h is swept first and this run's are dropped at the end, on
failure too.

    python handoff_verify.py [--server-config Debug|Release] [--probe-config Debug|Release]
                             [--expect admitted|build_mismatch] [--no-build]

HB-0573 build gate. The two sides are configured independently so the Release/Debug matrix can be proven in
real binaries: --expect admitted is the full handshake above; --expect build_mismatch asserts the opposite -
the login server refuses the probe's first request (warning logged, with no seed value in any log), the
probe never completes the handoff and the world server never admits a player. A Release server needs a
Release probe from the SAME seed (build_release.py, then a lone Release handoff_probe build).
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

# PORTS THAT MISS THE DEV PAIR (12100 / 12201 / 12301). The PowerShell original used to configure exactly
# those, so it could not run beside the running dev servers - bug 0011. On 2026-09-09 its own servers died
# with winsock 10048 and the probe then connected to the LIVE login server, created 'probehero' and entered
# the real world. The probe's port is argv[5] of handoff_probe, defaulting to the compile-time constant.
LOGIN_PORT = 12194
WORLD_GAME_PORT = 12294
WORLD_INTERSERVER_PORT = 12394
# The servers' own backstop, so a crashed script never leaves them up; they are stopped explicitly.
SERVER_BACKSTOP_SECONDS = 900
# The login server dials the world once both listen; the hello round trip is immediate.
LINK_TIMEOUT_SECONDS = 30
PROBE_ARGS = ["127.0.0.1", "probe", "probe123", "probehero"]


# What a refused request leaves in the login log (loginserver app.cpp build_gate_reply); the seed is never in it.
REFUSAL_WARNING = "refused - build mismatch"
RELEASE_SEED_HEADER = REPO_ROOT / "build" / "generated" / "release_seed_generated.h"
SEED_PATTERN = re.compile(r"release_seed\s*=\s*0x([0-9a-fA-F]+)")


def seed_spellings():
	"""The live Release seed as it could appear in a log: hex (either case, bare or 0x) and decimal."""
	if not RELEASE_SEED_HEADER.exists():
		return []
	match = SEED_PATTERN.search(RELEASE_SEED_HEADER.read_text(encoding="ascii", errors="replace"))
	if not match:
		return []
	value = int(match.group(1), 16)
	digits = match.group(1).lower()
	return [digits, "0x" + digits, str(value)]


class _RefusalVerified(Exception):
	"""Ends the run early on a passed --expect build_mismatch check, so the cleanup in run() still decides the exit."""


def bin_dir_for(configuration) -> Path:
	return REPO_ROOT / "build" / "bin" / vs.PLATFORM / configuration.lower()


def run(args) -> int:
	server_config = args.server_config
	probe_config = args.probe_config
	expect_admitted = args.expect == "admitted"
	label = f"servers {server_config}, probe {probe_config}"
	server_dir = bin_dir_for(server_config)
	test_dir = REPO_ROOT / "build" / "handofftest"
	world = server_dir / "worldserver.exe"
	login = server_dir / "loginserver.exe"
	probe = bin_dir_for(probe_config) / "handoff_probe.exe"
	exit_code = 1
	connection = None
	names = None
	try:
		vs.require_staged_map()
		if args.no_build:
			say(f"[1/5] using the existing builds ({label}), expecting {args.expect}")
		else:
			say(f"[1/5] building ({label}), expecting {args.expect}")
			vs.build_projects(args.msbuild, ["server\\server.vcxproj", "loginserver\\loginserver.vcxproj"], server_config)
			vs.build_projects(args.msbuild, ["tools\\handoff_probe\\handoff_probe.vcxproj"], probe_config)
		for exe in (world, login, probe):
			if not exe.exists():
				raise VerifyFail(f"{exe} not found")

		say("[2/5] preparing isolated run directory + hb_verify_ schema names")
		connection = db.get_db_connection()
		for line in db.remove_stale_verify_schemas(24, connection):
			say(f"      {line}")
		names = db.new_verify_schema_names("handoff")
		say(f"      schemas {names.world}, _player, _gamedata")
		vs.fresh_run_dir(test_dir)
		# stage the server's OWN assets (db migrations + its own .map copy + the MySQL DLLs) into the throwaway run dir
		vs.deploy_server_assets(test_dir)

		login_settings = {"bind_address": "127.0.0.1", "port": LOGIN_PORT, "max_connections": 10,
			"password_pepper": "00112233445566778899aabbccddeeff",
			"machine_salt": "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff", "assets_dir": str(test_dir), "world_address": "127.0.0.1",
			"world_interserver_port": WORLD_INTERSERVER_PORT, "world_game_port": WORLD_GAME_PORT}
		world_settings = {"bind_address": "127.0.0.1", "port": WORLD_GAME_PORT, "interserver_port": WORLD_INTERSERVER_PORT,
			"max_players": 50, "assets_dir": str(test_dir)}
		vs.write_verify_server_config(test_dir / "loginserver.json", login_settings, names, connection)
		vs.write_verify_server_config(test_dir / "worldserver.json", world_settings, names, connection)

		say("[3/5] starting both servers (cold schemas) and waiting for them to serve")
		world_log_file = test_dir / "worldserver.log"
		login_log_file = test_dir / "loginserver.log"
		started = time.monotonic()
		world_proc = vs.start_verify_server(world, test_dir, ["--run-seconds", SERVER_BACKSTOP_SECONDS], "worldserver.log")
		login_proc = vs.start_verify_server(login, test_dir, ["--run-seconds", SERVER_BACKSTOP_SECONDS], "loginserver.log")
		both = [world_proc, login_proc]
		waits = (("world", world_log_file, re.escape(vs.WORLD_LISTENING.format(WORLD_GAME_PORT))),
			("login", login_log_file, re.escape(vs.LOGIN_LISTENING.format(LOGIN_PORT))))
		for side, log_file, pattern in waits:
			state = vs.wait_verify_log_line(log_file, pattern, both)
			if state != "found":
				raise VerifyFail(f"the {side} server did not serve ({state}); first ERROR: {vs.get_verify_first_error(vs.read_verify_log(log_file))}")
		say("      both listening after %.1f s" % (time.monotonic() - started))

		# The login -> world link exchanges interserver_hello both ways and compares the hb_schema hashes.
		state = vs.wait_verify_log_line(world_log_file, re.escape(vs.LINK_VERIFIED), both, LINK_TIMEOUT_SECONDS)
		if state != "found":
			for log_file in (world_log_file, login_log_file):
				for line in vs.read_verify_log(log_file).splitlines():
					if vs.LINK_MISMATCH in line:
						raise VerifyFail(f"the inter-server link was refused: {line.strip()}")
			raise VerifyFail(f"the inter-server link never verified ({state} within {LINK_TIMEOUT_SECONDS} s)")
		verified = next(line for line in vs.read_verify_log(world_log_file).splitlines() if vs.LINK_VERIFIED in line).strip()
		say("      world: " + re.sub(r"^.*?(login link verified)", r"\1", verified))
		# ...and the login server's half of the same exchange.
		state = vs.wait_verify_log_line(login_log_file, re.escape(vs.LINK_AGREED), both, LINK_TIMEOUT_SECONDS)
		if state != "found":
			raise VerifyFail(f"the login server never logged its hb_schema agreement ({state} within {LINK_TIMEOUT_SECONDS} s)")
		say("      login: hb_schema agreed with the world server")

		say("[4/5] running the probe")
		probe_exit = subprocess.run([str(probe)] + PROBE_ARGS + [str(LOGIN_PORT)], cwd=str(test_dir),
			stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode
		vs.stop_verify_servers()

		say("[5/5] checking results")
		probe_log = vs.read_verify_log(test_dir / "handoff_probe.log")
		world_log = vs.read_verify_log(world_log_file)
		login_log = vs.read_verify_log(login_log_file)

		if not expect_admitted:
			# The probe's own log, its socket state and the server logs together show a refusal that closed the link.
			if probe_exit == 0:
				raise VerifyFail("handoff_probe exited 0 although a refusal was expected")
			if "HANDOFF OK" in probe_log or "SPAWNED" in probe_log:
				raise VerifyFail("the probe got through although a refusal was expected")
			refusals = [line.strip() for line in login_log.splitlines() if REFUSAL_WARNING in line]
			if not refusals:
				raise VerifyFail(f"the login server logged no '{REFUSAL_WARNING}' warning")
			if "enter-game granted" in login_log or "preload reserved" in world_log or "player entered" in world_log:
				raise VerifyFail("a refused client still reached the world")
			for spelling in seed_spellings():
				if spelling in (probe_log + world_log + login_log).lower():
					raise VerifyFail("a release seed value appears in a log")
			say(f"      probe exit {probe_exit}; login: {refusals[0]}")
			say(f"      {len(refusals)} refusal warning(s); no seed value in any log; the probe never completed the handoff")
			say(f"PASS: build gate refused the client ({label}) with build_mismatch")
			exit_code = 0
			raise _RefusalVerified()

		if probe_exit != 0:
			raise VerifyFail(f"handoff_probe exited {probe_exit} (handshake did not complete)")

		if "HANDOFF OK" not in probe_log:
			raise VerifyFail("probe did not report HANDOFF OK")
		if "preload reserved" not in world_log:
			raise VerifyFail("world server did not reserve a slot")
		if "enter-game granted" not in login_log:
			raise VerifyFail("login server did not grant entry")
		if "SPAWNED" not in probe_log:
			raise VerifyFail("probe did not get spawned into the world")
		if "player entered" not in world_log:
			raise VerifyFail("world server did not admit the player")
		if vs.LINK_MISMATCH in (world_log + login_log):
			raise VerifyFail("an hb_schema mismatch was logged")

		# The character landed in this run's player schema, not anywhere else.
		character = vs.invoke_verify_scalar("SELECT COUNT(*) FROM characters WHERE name = 'probehero'", schema=names.player, connection=connection)
		if int(character) != 1:
			raise VerifyFail(f"probehero is not in {names.player} ({character} row(s))")

		say(f"PASS ({label}): full enter-game handshake (link verified -> login authorized -> world reserved -> ticket issued -> client connected -> player spawned)")
		exit_code = 0
	except _RefusalVerified:
		pass # the refusal branch passed; the finally below still drops the schemas
	except Exception as error:
		say(f"FAIL: {error}")
	finally:
		vs.stop_verify_servers()
		if names is not None and not vs.drop_run_schemas(names, connection, "      "):
			exit_code = 1
	return exit_code


def main() -> int:
	vs.setup_console()
	parser = argparse.ArgumentParser(description="Login + world enter-game handshake verification on fresh hb_verify_ schemas.")
	parser.add_argument("--server-config", choices=["Debug", "Release"], default="Debug")
	parser.add_argument("--probe-config", choices=["Debug", "Release"], default="Debug")
	parser.add_argument("--expect", choices=["admitted", "build_mismatch"], default="admitted")
	parser.add_argument("--msbuild", default=vs.DEFAULT_MSBUILD)
	# use the existing build output (a build of helbreath.slnx is a critical section - one at a time)
	parser.add_argument("--no-build", action="store_true")
	return run(parser.parse_args())


if __name__ == "__main__":
	sys.exit(main())
