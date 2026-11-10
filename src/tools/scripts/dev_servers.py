"""dev_servers.py - keeps the login + world servers running for local play.

    python src/tools/scripts/dev_servers.py [--configuration Debug|Release] [--no-deploy] [--allow-destructive-schema] [--reorder-columns] [--accept-changed-migration ID ...]

Runs both servers against the persistent bin/server config + databases (so accounts/characters
survive restarts), monitors them, and auto-restarts the pair whenever either exits - so you never
have to relaunch them by hand. It runs COPIES of the freshly built binaries (copied into bin/server)
rather than the build/bin originals, so a rebuild is never blocked by a running server. To deploy a
new build, just restart this supervisor. Starting a fresh instance force-closes any prior supervisor
(tracked via supervisor.pid) and any leftover servers first, so it always becomes the sole owner.

Crash handling: a one-off exit is logged (with the dead server's last log lines) and the pair is
restarted after a short backoff. A crash LOOP (3 exits within 30s) is treated as a real fault: the
supervisor logs both servers' tails and exits, so the problem gets looked at instead of hammering a
broken build. Everything is written to bin/server/supervisor.log.

A REFUSED CONFIG (exit code 78: a syntax error, wrong type or out-of-range value in a server json or its
.local.json override) is not restarted at all: the supervisor logs the server's "config REFUSED" lines
and exits at the first one, since no restart can fix a file (HB-0262).

MySQL (plan P4): both servers need the MySQL server named by the "database" block of
bin/server/worldserver.json, and the three client DLLs deploy_assets copies into bin/server. Without
either, both exit at once and the pair would crash-loop in ~6 s with nothing in this log to say why -
so both are checked BEFORE anything is stopped or started, and MySQL again before every restart; a
failure logs one clear line and exits. The two servers start together: each waits, bounded by
database.ready_wait_seconds, for the other's schemas (login: world then gamedata; world: player), so
neither listens until all three are ready and no start order is needed.

--no-deploy restarts the copies already in bin/server without copying the build over them: use it when
build/bin holds another agent's unverified server build and the live pair must not pick it up.

--allow-destructive-schema passes --allow-destructive-schema to the FIRST start only, for a boot that must drop
columns (the DEV opt-in; the server keeps a __pd_ copy first). Restarts after that run without it.
--reorder-columns likewise passes --reorder-columns to the FIRST start only, to move existing columns to the
declared order (a new column placed mid-table).
--accept-changed-migration ID (repeatable) passes each id to the FIRST world start only (DEV): that completed
migration, whose file changed, has its new checksum recorded and is never re-run (HB-0879, Schemata SCH-0062). Every
other changed migration is still refused. The login server never gets it.

--server-dir / --bin-dir exist so the supervisor can be exercised against a scratch folder; leave them off.
Windows only (tasklist / taskkill, kernel32).
"""

import argparse
import ctypes
import os
import re
import shutil
import socket
import subprocess
import sys
import time
from datetime import datetime
from pathlib import Path

import deploy_assets
import server_config

REPO_ROOT = Path(__file__).resolve().parents[3]

# A server that refuses its config exits with this code (shared/util/config.h config_refused_exit_code).
CONFIG_REFUSED_EXIT_CODE = 78
# The MySQL client runtime the servers load.
MYSQL_DLLS = deploy_assets.SERVER_RUNTIME_DLLS
MYSQL_CONNECT_TIMEOUT_SECONDS = 3.0
DEFAULT_DATABASE_HOST = "127.0.0.1"
DEFAULT_DATABASE_PORT = 3306
SERVER_NAMES = ("worldserver", "loginserver")
# a supervisor recorded in supervisor.pid is only killed while its process is still one of these (PID-reuse guard)
SUPERVISOR_HOST_NAMES = ("powershell.exe", "pwsh.exe", "python.exe", "pythonw.exe", "py.exe")
# ... and only while its command line runs this supervisor (dev_servers.py, or the retired dev_servers.ps1)
SUPERVISOR_SCRIPT_STEM = "dev_servers."
LOG_TAIL_LINES = 15
POLL_SECONDS = 1.0
SETTLE_SECONDS = 0.5
PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
PATH_BUFFER_CHARS = 1024
CREATE_NO_WINDOW = 0x08000000
UINT32_RANGE = 1 << 32
INT32_MAX = (1 << 31) - 1
# The generated hb_schema header's constant, and how much of a hash a message shows.
SCHEMA_HASH_PATTERN = re.compile(r'library_hash\s*=\s*"([0-9a-f]{64})"')
SCHEMA_HASH_SHOWN = 8


def read_generated_schema_hash(configuration: str, repo_root: Path = REPO_ROOT) -> str:
	"""The hb_schema library hash the last build of `configuration` generated (hash_library.py), or ''."""
	header = repo_root / "build" / "generated" / configuration / "hb_schema" / "hb_schema_hash.h"
	try:
		match = SCHEMA_HASH_PATTERN.search(header.read_text(encoding="utf-8", errors="replace"))
	except OSError:
		return ""
	return match.group(1) if match else ""


def get_schema_mismatch(login_exe: Path, world_exe: Path, expected_hash: str) -> str:
	"""Why the login and world exes cannot agree on hb_schema, or '' (HB-0731). Read-only: the generated hash is a
	string constant compiled into each exe, so an exe that lacks the current hash was linked against an older
	hb_schema. One stale exe is a certain mismatch; both stale cannot be compared here and is let through."""
	if not expected_hash:
		return ""
	needle = expected_hash.encode("ascii")
	stale = []
	for exe in (login_exe, world_exe):
		try:
			if needle not in exe.read_bytes():
				stale.append(exe.name)
		except OSError as error:
			return f"cannot read {exe} to check its hb_schema hash: {error}"
	if len(stale) == 1:
		return (f"hb_schema mismatch: {stale[0]} was built before the current hb_schema ({expected_hash[:SCHEMA_HASH_SHOWN]}...) "
			f"while the other server carries it - the world refuses the login link. Rebuild {stale[0]} (or both).")
	return ""


class Supervisor:
	def __init__(self, args) -> None:
		self.args = args
		self.bin_dir = Path(args.bin_dir) if args.bin_dir else REPO_ROOT / "build" / "bin" / "x64" / args.configuration.lower()
		self.server_dir = Path(args.server_dir) if args.server_dir else REPO_ROOT / "bin" / "server"
		self.super_log = self.server_dir / "supervisor.log"
		self.pid_file = self.server_dir / "supervisor.pid"
		self.allow_destructive_schema = args.allow_destructive_schema
		self.reorder_columns = args.reorder_columns
		self.accept_changed_migrations = list(args.accept_changed_migration or [])

	def log(self, message: str) -> None:
		line = f"[{datetime.now().strftime('%Y-%m-%d %H:%M:%S')}] {message}\r\n"
		with open(self.super_log, "ab") as handle:
			handle.write(line.encode("utf-8", "replace"))

	def tail_log(self, name: str) -> str:
		path = self.server_dir / f"{name}.log"
		if path.exists():
			lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
			return "\n".join(lines[-LOG_TAIL_LINES:])
		return f"(no {name}.log)"

	def get_database_endpoint(self) -> tuple:
		"""The host and port of the "database" block both servers read (the world's json names the same server).
		Comments allowed, and worldserver.local.json laid over it, as the servers read it (server_config.py). A file that
		cannot be parsed keeps the defaults here: the server refuses it itself, with the line."""
		host, port = DEFAULT_DATABASE_HOST, DEFAULT_DATABASE_PORT
		config = None
		try:
			config = server_config.get_server_config(self.server_dir / "worldserver.json")
		except (ValueError, OSError) as error:
			self.log(f"could not read the database block: {error}")
		database = config.get("database") if isinstance(config, dict) else None
		if isinstance(database, dict):
			if database.get("host"):
				host = str(database["host"])
			if database.get("port"):
				port = int(database["port"])
		return host, port

	def assert_mysql_reachable(self) -> None:
		host, port = self.get_database_endpoint()
		# a TCP connection to the MySQL port that opens within the timeout (no credentials involved)
		try:
			socket.create_connection((host, port), timeout=MYSQL_CONNECT_TIMEOUT_SECONDS).close()
		except OSError:
			self.log(f"MySQL NOT REACHABLE at {host}:{port} - start the MySQL service (or fix the \"database\" block of "
				"bin\\server\\worldserver.json); supervisor exiting without starting the servers")
			sys.exit(1)

	def schema_mismatch(self, exe_dir: Path) -> bool:
		"""True (after logging why) when the exes in exe_dir disagree on hb_schema; the supervisor then exits."""
		problem = get_schema_mismatch(exe_dir / "loginserver.exe", exe_dir / "worldserver.exe",
			read_generated_schema_hash(self.args.configuration))
		if problem:
			self.log(f"{problem} Supervisor exiting without starting the servers.")
		return bool(problem)

	def stop_rival_supervisor(self) -> None:
		# Another running instance of this script would just resurrect the servers we are about to kill (the two then
		# crash-loop fighting over them). Each supervisor records its own pid in supervisor.pid; on startup we read any
		# prior pid and, if it is still a live supervisor host (a PID-reuse guard so we never kill an unrelated process
		# that inherited the number), force-close it so this instance becomes the sole owner.
		if self.pid_file.exists():
			try:
				prior_pid = int(self.pid_file.read_text(encoding="ascii", errors="replace").strip())
			except ValueError:
				prior_pid = 0
			if prior_pid and prior_pid != os.getpid() and is_supervisor_process(prior_pid):
				self.log(f"stopping rival supervisor (pid {prior_pid}) so it cannot respawn the servers")
				kill_pid(prior_pid)
		self.pid_file.write_text(str(os.getpid()), encoding="ascii")

	def stop_leftover_servers(self) -> None:
		# Stop any worldserver/loginserver still running FROM bin/server - an orphaned set left by a supervisor that
		# already exited, or the ones the rival we just killed had spawned. Servers running from anywhere else (the
		# verify scripts' throwaway instances) are left alone.
		for name in SERVER_NAMES:
			ours = os.path.normcase(str(self.server_dir / f"{name}.exe"))
			for pid in pids_by_image(f"{name}.exe"):
				path = image_path(pid)
				if path and os.path.normcase(path) == ours:
					kill_pid(pid)

	def start_servers(self) -> tuple:
		arguments = []
		if self.allow_destructive_schema:
			arguments.append("--allow-destructive-schema")
			self.log("this start allows destructive schema changes (--allow-destructive-schema)")
			self.allow_destructive_schema = False
		if self.reorder_columns:
			arguments.append("--reorder-columns")
			self.log("this start reorders columns to the declared order (--reorder-columns)")
			self.reorder_columns = False
		world_only = []
		for migration_id in self.accept_changed_migrations:
			world_only += ["--accept-changed-migration", migration_id]
			self.log("this world start accepts the changed checksum of migration " + migration_id)
		self.accept_changed_migrations = []
		processes = [subprocess.Popen([str(self.server_dir / f"{name}.exe"), *arguments,
			*(world_only if name == "worldserver" else [])], cwd=str(self.server_dir),
			creationflags=CREATE_NO_WINDOW, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
			for name in SERVER_NAMES]
		return processes[0], processes[1]

	def run(self) -> int:
		# stage bin/server's OWN assets (db migrations + its own .map copy + the MySQL DLLs) so the servers
		# (assets_dir=".") find db/ + maps/ even when this supervisor runs pre-built exes without an MSBuild
		# deploy. Idempotent: deploy_assets only touches differences, so it is safe to run every start.
		try:
			deploy_assets.deploy("server", self.server_dir)
		except deploy_assets.DeployError as error:
			print(f"dev_servers: {error}", file=sys.stderr)
			return 1

		# Checked BEFORE the clean slate below, so a missing prerequisite never stops a working pair.
		missing = [dll for dll in MYSQL_DLLS if not (self.server_dir / dll).exists()]
		if missing:
			self.log(f"MySQL client DLL(s) missing from bin\\server: {', '.join(missing)} - run deploy_assets.py --side server "
				"--dest bin\\server; supervisor exiting without starting the servers")
			return 1
		self.assert_mysql_reachable()

		# HB-0731: a login/world pair built from different hb_schema sources refuses its link; catch it now, before
		# anything is stopped, and name the stale exe. The exes that would run: the build's, or bin/server's copies.
		if self.schema_mismatch(self.server_dir if self.args.no_deploy else self.bin_dir):
			return 1

		# clean slate, in order: a rival supervisor, then the servers
		self.stop_rival_supervisor()
		self.stop_leftover_servers()
		time.sleep(SETTLE_SECONDS)

		self.log(f"supervisor starting (config {self.args.configuration}, bin {self.bin_dir})")

		crash_times = []
		while True:
			# deploy the latest build into bin/server, then run those copies (keeps build/bin unlocked)
			try:
				if not self.args.no_deploy:
					for name in SERVER_NAMES:
						shutil.copy2(self.bin_dir / f"{name}.exe", self.server_dir)
			except OSError as error:
				self.log(f"could not copy server binaries: {error}")
				time.sleep(self.args.restart_backoff_seconds)
				continue

			# a MySQL that went away since the last start would otherwise turn into a crash loop
			self.assert_mysql_reachable()
			if self.schema_mismatch(self.server_dir):
				return 1

			# together: each waits for the other's schemas, and the login server retries its link until the world answers
			world, login = self.start_servers()
			self.log(f"servers up (world pid {world.pid}, login pid {login.pid})")

			while world.poll() is None and login.poll() is None:
				time.sleep(POLL_SECONDS)

			world_exited = world.poll() is not None
			dead = "worldserver" if world_exited else "loginserver"
			code = to_signed(world.returncode if world_exited else login.returncode)
			self.log(f"{dead} exited (code {code}); last log:\n{self.tail_log(dead)}")

			# stop the survivor so the pair restarts cleanly together
			for process in (world, login):
				if process.poll() is None:
					try:
						process.kill()
					except OSError:
						pass

			# A refused config is not a crash: restarting cannot fix a file, so stop at once and say so (HB-0262).
			if code == CONFIG_REFUSED_EXIT_CODE:
				self.log(f"CONFIG REFUSED: {dead} would not start on its config files (bin\\server\\{dead}.json / {dead}.local.json) - "
					"see the \"config REFUSED\" lines above. Supervisor exiting WITHOUT restarting: fix the file, then start the supervisor again.")
				return 1

			now = time.monotonic()
			crash_times.append(now)
			crash_times = [t for t in crash_times if t >= now - self.args.crash_loop_window_seconds]
			if len(crash_times) >= self.args.crash_loop_count:
				self.log(f"CRASH-LOOP: {len(crash_times)} exits within {self.args.crash_loop_window_seconds}s - stopping so the fault can be reviewed")
				self.log(f"worldserver tail:\n{self.tail_log('worldserver')}")
				self.log(f"loginserver tail:\n{self.tail_log('loginserver')}")
				return 1

			self.log(f"restarting in {self.args.restart_backoff_seconds}s...")
			time.sleep(self.args.restart_backoff_seconds)


def to_signed(code: int) -> int:
	"""Windows exit codes as the signed 32-bit value the old supervisor logged (a crash reads -1073741819)."""
	return code - UINT32_RANGE if code > INT32_MAX else code


def tasklist_rows(*filters) -> list:
	result = subprocess.run(["tasklist", *filters, "/FO", "CSV", "/NH"], capture_output=True, text=True)
	rows = []
	for line in result.stdout.splitlines():
		fields = line.strip().strip('"').split('","')
		if len(fields) >= 2 and fields[1].isdigit():
			rows.append((fields[0].lower(), int(fields[1])))
	return rows


def process_name(pid: int) -> str:
	rows = tasklist_rows("/FI", f"PID eq {pid}")
	return rows[0][0] if rows else ""


def command_line(pid: int) -> str:
	# tasklist cannot show a command line; CIM is the one reliable source on Windows
	result = subprocess.run(["powershell", "-NoProfile", "-Command",
		f"(Get-CimInstance Win32_Process -Filter 'ProcessId={int(pid)}').CommandLine"],
		capture_output=True, text=True, errors="replace")
	return result.stdout.strip()


def is_supervisor_process(pid: int) -> bool:
	# a host name alone is not proof: a reused pid may belong to any python or powershell process
	return process_name(pid) in SUPERVISOR_HOST_NAMES and SUPERVISOR_SCRIPT_STEM in command_line(pid).lower()


def pids_by_image(image: str) -> list:
	return [pid for _name, pid in tasklist_rows("/FI", f"IMAGENAME eq {image}")]


def image_path(pid: int) -> str:
	kernel32 = ctypes.windll.kernel32
	kernel32.OpenProcess.restype = ctypes.c_void_p
	handle = kernel32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, False, pid)
	if not handle:
		return ""
	try:
		buffer = ctypes.create_unicode_buffer(PATH_BUFFER_CHARS)
		size = ctypes.c_uint32(PATH_BUFFER_CHARS)
		if kernel32.QueryFullProcessImageNameW(ctypes.c_void_p(handle), 0, buffer, ctypes.byref(size)):
			return buffer.value
		return ""
	finally:
		kernel32.CloseHandle(ctypes.c_void_p(handle))


def kill_pid(pid: int) -> None:
	"""Force-closes one process by PID (never by image name)."""
	subprocess.run(["taskkill", "/PID", str(pid), "/F"], capture_output=True)


def main() -> int:
	parser = argparse.ArgumentParser(description="Keep the login + world servers running for local play (supervisor).")
	parser.add_argument("--configuration", choices=("Debug", "Release"), default="Debug")
	parser.add_argument("--no-deploy", action="store_true", help="restart the copies already in bin/server without copying the build over them")
	parser.add_argument("--allow-destructive-schema", action="store_true", help="pass --allow-destructive-schema to the first start only")
	parser.add_argument("--reorder-columns", action="store_true", help="pass --reorder-columns to the first start only")
	parser.add_argument("--accept-changed-migration", action="append", metavar="ID",
		help="accept this completed migration's changed checksum on the first world start only (DEV, HB-0879); repeatable")
	parser.add_argument("--crash-loop-count", type=int, default=3)
	parser.add_argument("--crash-loop-window-seconds", type=int, default=30)
	parser.add_argument("--restart-backoff-seconds", type=int, default=2)
	parser.add_argument("--server-dir", help="override bin/server (scratch testing only)")
	parser.add_argument("--bin-dir", help="override build/bin/x64/<config> (scratch testing only)")
	args = parser.parse_args()
	try:
		return Supervisor(args).run()
	except KeyboardInterrupt:
		return 130


if __name__ == "__main__":
	sys.exit(main())
