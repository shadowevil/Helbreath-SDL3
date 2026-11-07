"""load_measure.py - how the world server's latency grows with the number of connected players.

Stands up an isolated login + world pair against its own MySQL schemas (never the dev pair's ports or
schemas), then for each bot count runs load_probe: N headless clients that log in, idle while probing the
server clock, then walk while probing. New characters all spawn at the map's start point, so the bots stand
together - the crowded case, where every step is broadcast to everyone. load_probe logs the spawn spread so
that is checked, not assumed. Per run this records the probe and step round trips, the messages the bots
received per second, the world server's CPU over each phase and its tick-hitch warnings; the ladder is
written to build/loadtest_results/results-[<label>-]<config>.txt (+ .csv), outside build/loadtest so
--fresh keeps earlier runs.

ON MYSQL (plan sect. 7). One invocation owns hb_verify_load_<UTC stamp>_{world,player,gamedata}: built cold by
the first bot count's pair, reused by every later count (the bots' accounts accumulate across the ladder),
and dropped at the end, on failure too. Every hb_verify_ schema older than 24 h is swept first. The two
servers start TOGETHER (the world waits for player, which the login server ensures). --fresh re-stages the
run directory; the schemas are always fresh.

The login server runs the WORLD'S configuration by default: the inter-server link refuses a peer whose
hb_schema library hash differs, and Debug and Release hash differently by design. --login-configuration
overrides it; a mismatched pair fails at the link check below rather than half-running. The WORLD server's
configuration is the variable - measure both (.claude/docs/performance_measurement.md). load_probe is
Debug-only (DEF_CLAUDE_TESTING). Nothing is built here: build server + loginserver (the configs needed) and
load_probe (Debug) first.

The world server runs at HIGH priority. The bots share its machine and spin up to eight cores; a dedicated
server would have its core to itself, and without this the measurement partly times the scheduler.

    python load_measure.py [--world-configuration Release|Debug] [--login-configuration Release|Debug]
        [--bots 5 25 100] [--idle-seconds 20] [--walk-seconds 20] [--spread-seconds 180] [--fresh]
        [--world-exe <exe> --login-exe <exe> --probe-exe <exe> --label <name>]
"""

import argparse
import csv
import ctypes
import re
import shutil
import subprocess
import sys
import time
from ctypes import wintypes
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import verify_servers as vs  # noqa: E402
from verify_servers import VerifyFail, say  # noqa: E402

db = vs.db_schemas
REPO_ROOT = vs.REPO_ROOT

# PORTS THAT MISS THE DEV PAIR (12100 / 12201 / 12301) AND handoff_verify (12194 / 12294 / 12394), so this
# runs beside either. A test that silently retargets the live servers is worse than one that fails (bug 0011).
LOGIN_PORT = 12196
WORLD_GAME_PORT = 12296
WORLD_INTERSERVER_PORT = 12396
MAX_PLAYERS = 2000
SERVER_BACKSTOP_SECONDS = 3600  # the servers' own --run-seconds, so a crashed script never leaves them up
POLL_SECONDS = 0.2
EXIT_WAIT_SECONDS = 5
# the login server dials the world once both listen; the hello round trip is immediate
LINK_TIMEOUT_SECONDS = 30
# CPU is read from a sampled time series, trimmed at both ends of each phase so a sample straddling a
# phase boundary (the probe's own start-up, the ramp's tail) never lands in the wrong phase
PHASE_TRIM_SECONDS = 0.5
DEFAULT_BOTS = (5, 25, 100, 250, 500, 1000)

PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
PROCESS_SET_INFORMATION = 0x0200
HIGH_PRIORITY_CLASS = 0x00000080
FILETIME_TICKS_PER_SECOND = 10_000_000

CSV_COLUMNS = ["world", "bots", "phase", "alive", "threads", "spawn_spread", "probe_n", "probe_p50", "probe_p90", "probe_p99",
	"probe_max", "probe_lost", "step_n", "step_p50", "step_p90", "step_p99", "step_max", "step_lost", "rejects", "msgs_in_per_s",
	"world_cpu", "loop_mean", "loop_max", "hitches", "hitch_max"]
TABLE_FORMAT = "{:>5} {:<5} {:>5} {:>9} {:>9} {:>9} {:>9} {:>8} {:>8} {:>8} {:>6} {:>9} {:>9} {:>7} {:>9} {}"


class _Kernel:
	"""Process CPU time and priority through ctypes (stdlib only)."""

	def __init__(self):
		self.k32 = ctypes.WinDLL("kernel32", use_last_error=True)
		self.k32.OpenProcess.restype = wintypes.HANDLE
		self.k32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
		self.k32.CloseHandle.argtypes = [wintypes.HANDLE]
		self.k32.GetProcessTimes.argtypes = [wintypes.HANDLE] + [ctypes.POINTER(wintypes.FILETIME)] * 4
		self.k32.SetPriorityClass.argtypes = [wintypes.HANDLE, wintypes.DWORD]

	def cpu_seconds(self, pid) -> float:
		handle = self.k32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, False, pid)
		if not handle:
			return 0.0
		try:
			parts = [wintypes.FILETIME() for _ in range(4)]
			if not self.k32.GetProcessTimes(handle, *[ctypes.byref(p) for p in parts]):
				return 0.0
			return sum(((p.dwHighDateTime << 32) | p.dwLowDateTime) / FILETIME_TICKS_PER_SECOND for p in parts[2:])
		finally:
			self.k32.CloseHandle(handle)

	def set_high_priority(self, pid) -> None:
		handle = self.k32.OpenProcess(PROCESS_SET_INFORMATION, False, pid)
		if handle:
			try:
				self.k32.SetPriorityClass(handle, HIGH_PRIORITY_CLASS)
			finally:
				self.k32.CloseHandle(handle)


def cpu_percent(samples, start, end) -> str:
	"""Average CPU (percent of ONE core) between two points of the run, from the sampled series."""
	first = None
	last = None
	for sample in samples:
		if first is None and sample[0] >= start:
			first = sample
		if sample[0] <= end:
			last = sample
	if first is None or last is None or last[0] <= first[0]:
		return "n/a"
	return "%.1f" % (((last[1] - first[1]) / (last[0] - first[0])) * 100)


def to_int(value) -> int:
	try:
		return int(value)
	except (TypeError, ValueError):
		return 0


def text_of(value) -> str:
	return "" if value is None else str(value)


def resolve_exe(value, fallback) -> Path:
	if value:
		path = Path(value)
		if not path.exists():
			raise VerifyFail(f"Cannot find path '{value}' because it does not exist.")
		return path.resolve()
	return fallback


def run(args) -> int:
	build_bin = REPO_ROOT / "build" / "bin" / vs.PLATFORM
	world_config = args.world_configuration
	login_config = args.login_configuration or world_config
	test_dir = REPO_ROOT / "build" / "loadtest"
	# outside test_dir, so --fresh never wipes an earlier run's results
	results_dir = REPO_ROOT / "build" / "loadtest_results"
	exit_code = 1
	connection = None
	names = None
	try:
		world = resolve_exe(args.world_exe, build_bin / world_config.lower() / "worldserver.exe")
		run_label = f"{args.label} ({world_config})" if args.label else world_config
		# the configuration is always in the file name, so a Release and a Debug run under one label never collide
		results_stem = f"{args.label}-{world_config}" if args.label else world_config
		login = resolve_exe(args.login_exe, build_bin / login_config.lower() / "loginserver.exe")
		probe = resolve_exe(args.probe_exe, build_bin / "debug" / "load_probe.exe")
		kernel = _Kernel()

		for exe in (world, login, probe):
			if not Path(exe).exists():
				raise VerifyFail(f"missing {exe} - build it first")

		connection = db.get_db_connection()
		for line in db.remove_stale_verify_schemas(24, connection):
			say(f"setup: {line}")
		names = db.new_verify_schema_names("load")
		say(f"setup: schemas {names.world}, _player, _gamedata (login {login_config})")

		if args.fresh and test_dir.exists():
			shutil.rmtree(test_dir)
		# deploy_assets is incremental, so staging every run only copies what changed (and brings the DLLs)
		say("setup: staging server assets into build\\loadtest")
		test_dir.mkdir(parents=True, exist_ok=True)
		vs.deploy_server_assets(test_dir)

		login_settings = {"bind_address": "127.0.0.1", "port": LOGIN_PORT, "max_connections": MAX_PLAYERS,
			"password_pepper": "00112233445566778899aabbccddeeff",
			"machine_salt": "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff", "assets_dir": str(test_dir), "world_address": "127.0.0.1",
			"world_interserver_port": WORLD_INTERSERVER_PORT, "world_game_port": WORLD_GAME_PORT}
		world_settings = {"bind_address": "127.0.0.1", "port": WORLD_GAME_PORT, "interserver_port": WORLD_INTERSERVER_PORT,
			"max_players": MAX_PLAYERS, "assets_dir": str(test_dir)}
		vs.write_verify_server_config(test_dir / "loginserver.json", login_settings, names, connection)
		vs.write_verify_server_config(test_dir / "worldserver.json", world_settings, names, connection)

		rows = []
		for count in args.bots:
			say(f"[bots {count}] world {run_label}, login {login_config}")
			out_file = test_dir / "load_probe.stdout.txt"
			err_file = test_dir / "load_probe.stderr.txt"
			for stale in (out_file, err_file):
				if stale.exists():
					stale.unlink()

			probe_proc = None
			samples = []
			try:
				# BOTH TOGETHER: each server waits (bounded) for the other's schemas, so neither listens until
				# both have ensured theirs. start_verify_server deletes each log first, so a stale line from the
				# previous count can never satisfy a wait.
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
						raise VerifyFail(f"the {side} server did not serve ({state}) - see {log_file}; first ERROR: "
							f"{vs.get_verify_first_error(vs.read_verify_log(log_file))}")
				kernel.set_high_priority(world_proc.pid)
				state = vs.wait_verify_log_line(world_log_file, re.escape(vs.LINK_VERIFIED), both, LINK_TIMEOUT_SECONDS)
				if state != "found":
					for log_file in (world_log_file, login_log_file):
						for line in vs.read_verify_log(log_file).splitlines():
							if vs.LINK_MISMATCH in line:
								raise VerifyFail(f"the inter-server link was refused (world {world_config}, login {login_config}): {line.strip()}")
					raise VerifyFail(f"the inter-server link never verified ({state} within {LINK_TIMEOUT_SECONDS} s)")
				say("  pair serving, link verified, after %.1f s" % (time.monotonic() - started))

				probe_args = ["--login-port", LOGIN_PORT, "--bots", count, "--idle-seconds", args.idle_seconds,
					"--walk-seconds", args.walk_seconds, "--spread-seconds", args.spread_seconds]
				start = time.monotonic()
				with open(out_file, "wb") as out_handle, open(err_file, "wb") as err_handle:
					probe_proc = subprocess.Popen([str(probe)] + [str(a) for a in probe_args], cwd=str(test_dir),
						stdout=out_handle, stderr=err_handle, stdin=subprocess.DEVNULL)
					while probe_proc.poll() is None:
						samples.append((time.monotonic() - start, kernel.cpu_seconds(world_proc.pid)))
						time.sleep(POLL_SECONDS)
					probe_proc.wait()
			finally:
				if probe_proc is not None and probe_proc.poll() is None:
					try:
						probe_proc.kill()
						probe_proc.wait(EXIT_WAIT_SECONDS)
					except Exception:
						pass
				vs.stop_verify_servers()

			text = ""
			for file in (out_file, err_file):
				if file.exists():
					text += file.read_text(encoding="utf-8", errors="replace") + "\n"
			hitch_count = 0
			hitch_max = 0
			world_log_path = test_dir / "worldserver.log"
			if world_log_path.exists():
				for line in world_log_path.read_text(encoding="utf-8", errors="replace").splitlines():
					hit = re.search(r"tick hitch - (\d+) ms", line)
					if hit:
						hitch_count += 1
						hitch_max = max(hitch_max, int(hit.group(1)))
			# the timed phases start after login AND the spread, and load_probe logs exactly when, from its own start
			measure_start = None
			found = re.search(r"PHASE idle begin at ([\d.]+) s", text)
			if found:
				measure_start = float(found.group(1))
			found = re.search(r"load: (\d+) of (\d+) bot\(s\) entered the world in ([\d.]+) s", text)
			entered = f"{found.group(1)}/{found.group(2)} in {found.group(3)}s" if found else "unknown"
			found = re.search(r"load: spawn spread (.+)", text)
			spread = found.group(1).strip() if found else "unknown"
			found = re.search(r"load: crowd: (.+)", text)
			homes = found.group(1).strip() if found else "unknown"
			found = re.search(r"load: spread ended (.+)", text)
			spread_result = found.group(1).strip() if found else "unknown"
			say(f"  entered {entered}; spawn spread {spread}; load_probe exit {probe_proc.returncode}; world tick hitches over the whole run "
				f"(login + spread included): {hitch_count} (max {hitch_max} ms)")
			say(f"  homes: {homes}")
			say(f"  spread: {spread_result}")
			for line in text.split("\n"):
				if re.search(r"load: (spread steps|cannot)", line):
					say(f"  {line.strip()}")

			windows = {}
			if measure_start is not None:
				windows["idle"] = (measure_start + PHASE_TRIM_SECONDS, measure_start + args.idle_seconds - PHASE_TRIM_SECONDS)
				windows["walk"] = (measure_start + args.idle_seconds + PHASE_TRIM_SECONDS,
					measure_start + args.idle_seconds + args.walk_seconds - PHASE_TRIM_SECONDS)
			for match in re.finditer(r"RESULT (phase=.+)", text):
				fields = {}
				for pair in match.group(1).strip().split():
					key, _, value = pair.partition("=")
					fields[key] = value
				phase = fields.get("phase")
				cpu = "n/a"
				if phase in windows:
					cpu = cpu_percent(samples, windows[phase][0], windows[phase][1])
				rows.append({
					"world": run_label, "bots": to_int(fields.get("bots")), "phase": phase, "alive": to_int(fields.get("alive")),
					"threads": fields.get("threads"), "spawn_spread": spread,
					"probe_n": fields.get("probe_n"), "probe_p50": fields.get("probe_p50"), "probe_p90": fields.get("probe_p90"),
					"probe_p99": fields.get("probe_p99"), "probe_max": fields.get("probe_max"), "probe_lost": fields.get("probe_lost"),
					"step_n": fields.get("step_n"), "step_p50": fields.get("step_p50"), "step_p90": fields.get("step_p90"),
					"step_p99": fields.get("step_p99"), "step_max": fields.get("step_max"), "step_lost": fields.get("step_lost"),
					"rejects": fields.get("rejects"), "msgs_in_per_s": fields.get("msgs_in_per_s"), "world_cpu": cpu,
					"loop_mean": fields.get("loop_mean_ms"), "loop_max": fields.get("loop_max_ms"),
					"hitches": hitch_count, "hitch_max": hitch_max})

		# a fixed-width table
		lines = [TABLE_FORMAT.format("bots", "phase", "alive", "probe_p50", "probe_p90", "probe_p99", "probe_max", "step_p50",
			"step_p99", "step_max", "lost", "msgs_in/s", "world_cpu", "hitches", "loop_mean", "rejects")]
		for row in rows:
			lost = to_int(row["probe_lost"]) + to_int(row["step_lost"])
			lines.append(TABLE_FORMAT.format(row["bots"], text_of(row["phase"]), row["alive"], text_of(row["probe_p50"]),
				text_of(row["probe_p90"]), text_of(row["probe_p99"]), text_of(row["probe_max"]), text_of(row["step_p50"]),
				text_of(row["step_p99"]), text_of(row["step_max"]), lost, text_of(row["msgs_in_per_s"]), row["world_cpu"],
				row["hitches"], text_of(row["loop_mean"]), text_of(row["rejects"])))
		lines.insert(0, f"world server: {run_label}, login {login_config} (ms round trips; world_cpu = percent of one core; "
			"loop_mean = the probe's own worst mean pass, its measurement floor)")
		for line in lines:
			say(line)
		results_dir.mkdir(parents=True, exist_ok=True)
		results_name = results_stem.lower()
		txt_path = results_dir / f"results-{results_name}.txt"
		with open(txt_path, "w", encoding="utf-8-sig", newline="") as handle:
			handle.write("".join(line + "\r\n" for line in lines))
		with open(results_dir / f"results-{results_name}.csv", "w", encoding="utf-8-sig", newline="") as handle:
			writer = csv.DictWriter(handle, fieldnames=CSV_COLUMNS, quoting=csv.QUOTE_ALL, lineterminator="\r\n")
			writer.writeheader()
			for row in rows:
				writer.writerow({key: text_of(row[key]) for key in CSV_COLUMNS})
		say(f"results: {txt_path}")
		exit_code = 0
	except Exception as error:
		say(f"FAIL: {error}")
	finally:
		vs.stop_verify_servers()
		if names is not None and not vs.drop_run_schemas(names, connection, "setup: "):
			exit_code = 1
	return exit_code


def split_counts(values):
	counts = []
	for value in values:
		counts.extend(int(part) for part in value.split(",") if part)
	return counts


def main() -> int:
	vs.setup_console()
	parser = argparse.ArgumentParser(description="Measure world server latency against connected bot count.")
	parser.add_argument("--world-configuration", choices=["Debug", "Release"], default="Release")
	# defaults to --world-configuration: the link refuses a login whose hb_schema hash differs from the world's
	parser.add_argument("--login-configuration", choices=["", "Debug", "Release"], default="")
	parser.add_argument("--bots", nargs="+", default=[",".join(str(b) for b in DEFAULT_BOTS)], help="bot counts, space or comma separated")
	parser.add_argument("--idle-seconds", type=int, default=20)
	parser.add_argument("--walk-seconds", type=int, default=20)
	# ceiling on the walk home before measuring; a large crowd leaving a stacked spawn needs the time
	parser.add_argument("--spread-seconds", type=int, default=180)
	parser.add_argument("--fresh", action="store_true", help="re-stage the run directory")
	# an explicit world server exe (e.g. a saved pre-change copy for a before/after), and the label its results are filed under
	parser.add_argument("--world-exe", default="")
	# the login exe to pair with a saved --world-exe: it must come from the same source state, or the link's hb_schema hash check refuses it
	parser.add_argument("--login-exe", default="")
	# a saved load_probe copy, so both arms of a before/after use one probe even if a build relinks it
	parser.add_argument("--probe-exe", default="")
	parser.add_argument("--label", default="")
	args = parser.parse_args()
	args.bots = split_counts(args.bots)
	return run(args)


if __name__ == "__main__":
	sys.exit(main())
