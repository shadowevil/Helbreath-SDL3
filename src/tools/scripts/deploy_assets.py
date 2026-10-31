"""deploy_assets.py - idempotent per-side asset deploy into a run / staging directory.

Client and server are 100% separate: each run dir receives ONLY its own side's assets plus
its OWN copy of the shared maps (the .map tile files). Server-owned data (db migrations) and
pipeline/analysis data (the *.mapobj.json/*.maptele.json sidecars and the registries, which
live under working/reference/analysis/map_data and are NOT under stage/) never reach a deploy, and the
client never receives the server's db. This is the single source of truth for "what a run
folder contains", used by the MSBuild deploy targets and by the test/verify scripts.

    python deploy_assets.py --side client --dest <dir>   # the .hba archive set (data/*.hba)
                                                         #   + data/maps (.map only)
    python deploy_assets.py --side server --dest <dir>   # db/ migrations + dev/ + a maps/ copy (.map only)
                                                         #   + the MySQL client runtime DLLs

Incremental (robocopy skips unchanged) and self-healing: the maps copy is mirrored, so any
stale sidecar that previously leaked into <dest>/maps is purged, and a client deploy removes
a leaked db/ folder. Re-run any time; only differences are touched.

Import it and call deploy(side, dest) from another script (verify_servers.py does). Exit code 0 on success,
1 on any failure (message on stderr).
"""

import argparse
import os
import shutil
import stat
import subprocess
import sys
from pathlib import Path

SCRIPTS_DIR = Path(__file__).resolve().parent
REPO_ROOT = SCRIPTS_DIR.parents[2]
STAGE = REPO_ROOT / "stage"
SHARED_MAPS = STAGE / "shared" / "maps"
MYSQL_RUNTIME_DIR = REPO_ROOT / "external" / "mysql" / "lib" / "x64"
NOTICES_SCRIPT = SCRIPTS_DIR / "gen_third_party_notices.py"

# server-only runtime DLLs: the MySQL client and the OpenSSL 3 pair it loads
SERVER_RUNTIME_DLLS = ("libmysql.dll", "libssl-3-x64.dll", "libcrypto-3-x64.dll")
# the client's running executables (Release, Debug): either one holds the mounted archives open
CLIENT_PROCESS_NAMES = ("client.exe", "client_d.exe")
# trees an older deploy left behind inside the client folder
CLIENT_STALE_DIRS = ("sprites", "fonts", "sounds", "music", "maps", "db")
# runtime-written client files are not stale: favorite_emoji.json holds emoji use counts (HB-0620, HB-0787)
CLIENT_RUNTIME_JSON = ("favorite_emoji.json",)
# the debug editors' authored overrides (tile, object footprint, shadow) are the user's work, never stale
CLIENT_RUNTIME_JSON_SUFFIX = ".local.json"

# robocopy returns 0-7 on success (8+ = failure)
ROBOCOPY_FAILURE = 8
ROBOCOPY_QUIET = ("/NFL", "/NDL", "/NJH", "/NJS", "/NP", "/R:1", "/W:1")


class DeployError(Exception):
	pass


def robo(source, destination, options) -> None:
	result = subprocess.run(["robocopy", str(source), str(destination), *options, *ROBOCOPY_QUIET], capture_output=True)
	if result.returncode >= ROBOCOPY_FAILURE:
		raise DeployError(f"robocopy failed ({result.returncode}): {source} -> {destination}")


def running_client_processes() -> list:
	"""Names of client.exe / client_d.exe processes currently running (never touched, only reported)."""
	result = subprocess.run(["tasklist", "/FO", "CSV", "/NH"], capture_output=True, text=True)
	running = {line.split('","')[0].strip('"').lower() for line in result.stdout.splitlines() if line.strip()}
	return [name for name in CLIENT_PROCESS_NAMES if name in running]


def remove_tree(path: Path) -> None:
	def clear_readonly(function, target, _error):
		os.chmod(target, stat.S_IWRITE)
		function(target)
	if path.is_dir() and not path.is_symlink():
		shutil.rmtree(path, onerror=clear_readonly)
	else:
		path.unlink()


def remove_file(path: Path) -> None:
	try:
		os.chmod(path, stat.S_IWRITE)
		path.unlink()
	except OSError:
		pass


def deploy_client(destination: Path) -> None:
	# Regenerate the end-user licence notices from the vendored licences BEFORE copying, so a changed
	# or removed dependency reaches the run folder in the same deploy. The generator writes only when
	# the composed document actually differs, so an unchanged file keeps its timestamp and the robocopy
	# below skips it. A failure here is NOT fatal to the deploy - the existing notices stay in place and
	# the warning is surfaced - because a broken licence generator should not block running the game.
	if NOTICES_SCRIPT.exists():
		result = subprocess.run([sys.executable, str(NOTICES_SCRIPT)])
		if result.returncode != 0:
			print(f"WARNING: third-party notices generation failed ({result.returncode}); deploying the existing file", file=sys.stderr)

	# Client-private assets: the .hba archive set (data/*.hba) plus the licences the notices generator
	# just produced - the client reads everything else from the archives, so this is the hba-only tree.
	# A running client holds every mounted archive open (hba-lib since cfb8317, HB-0242): robocopy skips an
	# unchanged archive, but a CHANGED one cannot be replaced until the client is closed.
	try:
		robo(STAGE / "client", destination, ["/E"])
	except DeployError as error:
		running = running_client_processes()
		if running:
			raise DeployError("client asset deploy failed while client.exe or client_d.exe is running: a changed .hba archive "
				f"cannot be replaced while a client has it mounted. Close the client and build or deploy again. ({error})") from error
		raise

	# Self-heal: purge anything a pre-.hba deploy left behind. The loose sprite/font/sound/music
	# trees and the loose data/*.json all live inside the archives now; the client reads maps from
	# data/maps (below), not the old top-level maps/; and a leaked server db/ never belongs here.
	for stale in CLIENT_STALE_DIRS:
		path = destination / stale
		if path.exists():
			remove_tree(path)
	data_dir = destination / "data"
	if data_dir.is_dir():
		for entry in data_dir.iterdir():
			if (entry.is_file() and entry.suffix.lower() == ".json" and entry.name not in CLIENT_RUNTIME_JSON
				and not entry.name.lower().endswith(CLIENT_RUNTIME_JSON_SUFFIX)):
				remove_file(entry)
	# the server's MySQL runtime never ships with the client
	for dll in SERVER_RUNTIME_DLLS:
		path = destination / dll
		if path.exists():
			remove_file(path)
			if path.exists():
				# a GPL server library must never ship beside the client; fail loudly as the .ps1 did
				raise DeployError(f"could not remove server runtime {path} from the client folder")


def deploy_server(destination: Path) -> None:
	# Server-owned db migrations (player/world/...). Mirrored so dropped migrations are purged.
	robo(STAGE / "server" / "db", destination / "db", ["/MIR"])
	# HB-0582: DEV-only server files (the test spawns file). The server reads them on a DEV build only; the demo
	# package copies an explicit file list and never takes this folder.
	robo(STAGE / "server" / "dev", destination / "dev", ["/MIR"])
	# HB-0751: authored server data files (holidays.json, HB-0815 herb_ground.json written by grass_painter/export_grass.py), read from <assets>/data at world boot.
	# HB-0794: data/statistics is runtime-written (the player statistics), so the mirror neither copies nor purges it.
	robo(STAGE / "server" / "data", destination / "data", ["/MIR", "/XD", "statistics"])
	# The MySQL client runtime (external/mysql/mysql.props says why it is not copied by the build).
	robo(MYSQL_RUNTIME_DIR, destination, list(SERVER_RUNTIME_DLLS))
	# robocopy skips a missing source file silently; a server without these fails before it can log why
	for dll in SERVER_RUNTIME_DLLS:
		if not (destination / dll).exists():
			raise DeployError(f"server runtime DLL missing after deploy: {dll} (expected in external\\mysql\\lib\\x64)")


def deploy(side: str, dest) -> str:
	"""Deploys one side's assets into dest and returns the absolute destination. Raises DeployError."""
	Path(dest).mkdir(parents=True, exist_ok=True)
	destination = Path(os.path.abspath(dest))

	if side == "client":
		deploy_client(destination)
	else:
		deploy_server(destination)

	# Both sides get their OWN copy of the shared maps - .map ONLY. Two guarantees:
	#  - the *.map filter means the deploy can NEVER carry a sidecar/registry/any non-.map file out of
	#    the shared source, even if pipeline data ever pollutes it;
	#  - because a filtered /MIR only purges EXTRAS that match the filter (stale .map), it cannot remove
	#    a non-.map file that previously leaked into <dest>/maps, so an explicit sweep does that. Together
	#    the run's maps dir ends up holding exactly the source .map set and nothing else.
	# The client reads maps from data/maps (alongside its data/*.hba); the server reads them from
	# maps/ at its assets_dir root.
	dest_maps = destination / "data" / "maps" if side == "client" else destination / "maps"
	robo(SHARED_MAPS, dest_maps, ["*.map", "/MIR"])
	if dest_maps.is_dir():
		for entry in dest_maps.rglob("*"):
			if entry.is_file() and entry.suffix.lower() != ".map":
				remove_file(entry)
	return str(destination)


def main() -> int:
	parser = argparse.ArgumentParser(description="Idempotent per-side asset deploy into a run / staging directory.")
	parser.add_argument("--side", required=True, choices=("client", "server"))
	parser.add_argument("--dest", required=True)
	args = parser.parse_args()
	try:
		destination = deploy(args.side, args.dest)
	except DeployError as error:
		print(f"deploy_assets: {error}", file=sys.stderr)
		return 1
	print(f"deployed {args.side} assets -> {destination}")
	return 0


if __name__ == "__main__":
	sys.exit(main())
