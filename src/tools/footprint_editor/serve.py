"""Footprint editor: a local web tool for authoring which tiles each game object blocks (HB-0321, plan P1).

    python -u src/tools/footprint_editor/serve.py --foreground     serve the editor on 127.0.0.1 (prints the URL)
    python src/tools/footprint_editor/serve.py --report            print the coverage + proposer report and exit
    python src/tools/footprint_editor/serve.py --stop [--port N]   stop the editor on that port (its pid file)

Options: --port N (default 18490), --source auto|mysql|seed (default auto: hb_world over MySQL, SELECT only,
else the newest seed baseline), --hbacli <path> (default ../hba-lib/.../hbacli.exe, or HB_HBACLI),
--authored <path> (default stage/server/db/world/authoring/object_footprints.json).

Bound to 127.0.0.1 only. A fixed route table; the one write is POST /api/footprint/<catalog id>, which updates the
authored JSON atomically. A plain start is the same as --foreground (the PM runs it as a background task).
"""

import argparse
import http.server
import json
import os
import re
import signal
import socket
import sys
import urllib.request

try:
	sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:  # noqa: BLE001 - keep going on a stream that cannot be reconfigured
	pass

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import footprint_data as fd  # noqa: E402 - the sibling module, found through the path above

EDITOR_DIR = os.path.dirname(os.path.abspath(__file__))
LOCAL_BIND = "127.0.0.1"
DEFAULT_PORT = 18490                 # the ticket viewer holds 18480
SERVICE_MARKER = "hb-footprint-editor"
HEALTH_PATH = "/api/health"
def pid_path(port):
	"""One pid file per port, so a second instance (a test on --port) never overwrites another's record."""
	return os.path.join(fd.CACHE_DIR, "serve_{}.pid".format(port))


MAX_BODY_BYTES = 256 * 1024          # one object's footprint is a few KB at most
WRITE_HEADER = "X-Footprint-Editor"  # a custom header forces a CORS preflight, which is refused: no cross-site writes
HEALTH_TIMEOUT_SECONDS = 2

STATIC_ROUTES = {
	"/": ("index.html", "text/html; charset=utf-8"),
	"/index.html": ("index.html", "text/html; charset=utf-8"),
	"/app.js": ("app.js", "text/javascript; charset=utf-8"),
	"/style.css": ("style.css", "text/css; charset=utf-8"),
}
SPRITE_ROUTE = re.compile(r"^/api/sprite/(\d{1,5})\.png$")
OBJECT_ROUTE = re.compile(r"^/api/object/(\d{1,6})$")
FOOTPRINT_ROUTE = re.compile(r"^/api/footprint/(\d{1,6})$")

CONTENT_SECURITY_POLICY = ("default-src 'self'; script-src 'self'; style-src 'self'; img-src 'self' data:; "
	"connect-src 'self'; object-src 'none'; base-uri 'none'; frame-ancestors 'none'; form-action 'none'")

model = None


def objects_payload():
	rows = model.summary_rows()
	progress = {}
	for row in rows:
		name = fd.CATEGORY_NAMES.get(row["category"], "?")
		bucket = progress.setdefault(name, {"total": 0, "reviewed": 0, "placed": 0, "placed_reviewed": 0})
		done = row["status"] in ("reviewed", "walkover")
		bucket["total"] += 1
		bucket["reviewed"] += done
		if row["placements"]:
			bucket["placed"] += 1
			bucket["placed_reviewed"] += done
	return {"objects": rows, "progress": progress, "categories": fd.CATEGORY_NAMES,
		"source": model.world.source, "authored_path": os.path.relpath(model.authored.path, fd.REPO).replace("\\", "/")}


class editor_handler(http.server.BaseHTTPRequestHandler):
	server_version = SERVICE_MARKER
	sys_version = ""

	def version_string(self):
		return self.server_version

	def send_body(self, status, body, content_type, cache="no-store"):
		self.send_response(status)
		self.send_header("Content-Type", content_type)
		self.send_header("Content-Length", str(len(body)))
		self.send_header("Cache-Control", cache)
		self.send_header("X-Content-Type-Options", "nosniff")
		self.send_header("Referrer-Policy", "no-referrer")
		self.send_header("Content-Security-Policy", CONTENT_SECURITY_POLICY)
		self.end_headers()
		if self.command != "HEAD":
			self.wfile.write(body)

	def send_json(self, value, status=200):
		self.send_body(status, json.dumps(value).encode("utf-8"), "application/json; charset=utf-8")

	def send_error_json(self, status, text):
		self.send_json({"error": text}, status)

	def host_ok(self):
		"""Only our own origin: refuses a DNS-rebound name pointing at 127.0.0.1."""
		host = (self.headers.get("Host") or "").lower()
		port = self.server.server_address[1]
		return host in ("127.0.0.1:{}".format(port), "localhost:{}".format(port))

	def do_GET(self):
		if not self.host_ok():
			self.send_error_json(403, "unexpected Host header")
			return
		path = self.path.split("?", 1)[0].split("#", 1)[0]
		if path == HEALTH_PATH:
			self.send_json({"service": SERVICE_MARKER, "pid": os.getpid()})
			return
		if path in STATIC_ROUTES:
			name, content_type = STATIC_ROUTES[path]
			with open(os.path.join(EDITOR_DIR, name), "rb") as handle:
				self.send_body(200, handle.read(), content_type, "no-cache")
			return
		if path == "/api/objects":
			self.send_json(objects_payload())
			return
		match = OBJECT_ROUTE.match(path)
		if match:
			gameobject_id = int(match.group(1))
			if gameobject_id not in model.world.catalog:
				self.send_error_json(404, "no catalog id {}".format(gameobject_id))
				return
			self.send_json(model.detail(gameobject_id))
			return
		match = SPRITE_ROUTE.match(path)
		if match:
			png = model.frame_png_path(int(match.group(1)))
			if png is None or not os.path.isfile(png):
				self.send_error_json(404, "no art for that display id")
				return
			with open(png, "rb") as handle:
				self.send_body(200, handle.read(), "image/png", "max-age=3600")
			return
		self.send_error_json(404, "not found")

	do_HEAD = do_GET

	def do_POST(self):
		if not self.host_ok():
			self.send_error_json(403, "unexpected Host header")
			return
		path = self.path.split("?", 1)[0]
		match = FOOTPRINT_ROUTE.match(path)
		if not match:
			self.send_error_json(404, "not found")
			return
		if self.headers.get(WRITE_HEADER) != "1" or not (self.headers.get("Content-Type") or "").startswith(
				"application/json"):
			self.send_error_json(403, "writes need Content-Type application/json and {}: 1".format(WRITE_HEADER))
			return
		gameobject_id = int(match.group(1))
		if gameobject_id not in model.world.catalog:
			self.send_error_json(404, "no catalog id {}".format(gameobject_id))
			return
		try:
			length = int(self.headers.get("Content-Length") or 0)
		except ValueError:
			length = -1
		if length <= 0 or length > MAX_BODY_BYTES:
			self.send_error_json(400, "bad Content-Length")
			return
		try:
			body = json.loads(self.rfile.read(length).decode("utf-8"))
			reviewed = body.get("reviewed")
			if not isinstance(reviewed, bool):
				raise ValueError("reviewed must be true or false")
			status = model.authored.save(gameobject_id, body.get("tiles"), reviewed)
		except (ValueError, AttributeError, UnicodeDecodeError) as error:
			self.send_error_json(400, str(error))
			return
		except OSError as error:
			self.send_error_json(500, "write failed: {}".format(error))
			return
		fd.log("saved catalog id {}: {} ({} tile(s))".format(gameobject_id, status,
			len(model.authored.entries.get(gameobject_id, {}).get("tiles", []))))
		self.send_json({"id": gameobject_id, "status": status, "authored": model.authored.entries.get(gameobject_id)})

	def refuse(self):
		self.send_response(405)
		self.send_header("Allow", "GET, HEAD, POST")
		self.send_header("Content-Length", "0")
		self.end_headers()

	do_PUT = refuse
	do_PATCH = refuse
	do_DELETE = refuse
	do_OPTIONS = refuse
	do_TRACE = refuse
	do_CONNECT = refuse

	def log_message(self, format, *args):
		pass  # quiet: the PM watches this task's output for saves and errors, not every GET


class editor_server(http.server.ThreadingHTTPServer):
	daemon_threads = True
	allow_reuse_address = False

	def server_bind(self):
		# Windows otherwise allows a second listener on the same port.
		if hasattr(socket, "SO_EXCLUSIVEADDRUSE"):
			self.socket.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
		super().server_bind()


# =========================================================================================================
# --report
# =========================================================================================================

def print_report():
	world = model.world
	print("footprint coverage report")
	print("  source:   {}".format(world.source))
	print("  authored: {}".format(os.path.relpath(model.authored.path, fd.REPO)))
	print("")
	print("review progress (catalog types; 'placed' = types with at least one placement)")
	print("  {:<9} {:>6} {:>9} {:>9} {:>6} {:>11} {:>7} {:>13}".format("category", "total", "reviewed", "walkover",
		"draft", "unreviewed", "placed", "placed_done"))
	totals = [0] * 7
	for category, name in sorted(fd.CATEGORY_NAMES.items()):
		ids = [i for i, r in world.catalog.items() if r["category"] == category]
		statuses = [model.authored.status(i) for i in ids]
		placed = [i for i in ids if world.spawns.get(i)]
		placed_done = sum(1 for i in placed if model.authored.status(i) in ("reviewed", "walkover"))
		row = [len(ids), statuses.count("reviewed"), statuses.count("walkover"), statuses.count("draft"),
			statuses.count("unreviewed"), len(placed), placed_done]
		totals = [a + b for a, b in zip(totals, row)]
		print("  {:<9} {:>6} {:>9} {:>9} {:>6} {:>11} {:>7} {:>13}".format(name, *row))
	print("  {:<9} {:>6} {:>9} {:>9} {:>6} {:>11} {:>7} {:>13}".format("all", *totals))
	print("")

	confidence = {}
	for gameobject_id in world.catalog:
		proposal = model.proposal(gameobject_id)
		key = (fd.CATEGORY_NAMES.get(world.catalog[gameobject_id]["category"], "?"), proposal["confidence"])
		confidence[key] = confidence.get(key, 0) + 1
	print("proposer confidence (high = >= {} placements, offsets blocked in >= {:.0%} of them)".format(
		fd.PROPOSE_MIN_PLACEMENTS, fd.PROPOSE_MIN_FREQUENCY))
	for category, name in sorted(fd.CATEGORY_NAMES.items()):
		print("  {:<9} high {:>4}   low {:>4}   none {:>4}".format(name, confidence.get((name, fd.CONFIDENCE_HIGH), 0),
			confidence.get((name, fd.CONFIDENCE_LOW), 0), confidence.get((name, fd.CONFIDENCE_NONE), 0)))
	print("")

	# per map: the union of footprints (authored once reviewed, else a HIGH proposal) laid on every placement
	teleports_by_map = {}
	for map_id, x, y in world.teleports:
		teleports_by_map.setdefault(map_id, set()).add((x, y))
	spawn_points_by_map = {}
	for map_id, x, y in world.spawn_points:
		spawn_points_by_map.setdefault(map_id, set()).add((x, y))
	per_map = {}
	owners = {}
	placements_by_map = {}
	for placements in world.spawns.values():
		for map_id, _, _ in placements:
			placements_by_map[map_id] = placements_by_map.get(map_id, 0) + 1
	effective = {gameobject_id: model.effective_tiles(gameobject_id)[0] for gameobject_id in world.catalog}
	for gameobject_id, placements in world.spawns.items():
		tiles = effective.get(gameobject_id) or []
		for map_id, ax, ay in placements:
			bucket = per_map.setdefault(map_id, set())
			for dx, dy in tiles:
				bucket.add((ax + dx, ay + dy))
				owners.setdefault((map_id, ax + dx, ay + dy), []).append((gameobject_id, ax, ay))
	print("proposer per map (footprint = authored tiles once reviewed, else the HIGH proposal)")
	print("  {:<14} {:>10} {:>9} {:>11} {:>8} {:>10} {:>7}".format("map", "placements", "fp_tiles", "explained",
		"newly", "teleports", "spawns"))
	sums = [0] * 6
	overlaps = []
	for map_id, name in sorted(world.maps.items(), key=lambda item: item[1]):
		plane = model.maps.get(map_id)
		placements = placements_by_map.get(map_id, 0)
		footprint = per_map.get(map_id, set())
		if plane is None:
			print("  {:<14} {:>10}   (no .map file)".format(name, placements))
			continue
		inside = [t for t in footprint if plane.in_bounds(*t)]
		explained = sum(1 for x, y in inside if plane.flags(x, y) & fd.MAP_FLAG_BLOCKED)
		newly = len(inside) - explained
		teleports = sorted(footprint & teleports_by_map.get(map_id, set()))
		spawns = sorted(footprint & spawn_points_by_map.get(map_id, set()))
		for kind, hits in (("teleport", teleports), ("spawn point", spawns)):
			for x, y in hits:
				overlaps.append((name, kind, x, y, owners.get((map_id, x, y), [])))
		row = [placements, len(inside), explained, newly, len(teleports), len(spawns)]
		sums = [a + b for a, b in zip(sums, row)]
		if placements:
			print("  {:<14} {:>10} {:>9} {:>11} {:>8} {:>10} {:>7}".format(name, *row))
	print("  {:<14} {:>10} {:>9} {:>11} {:>8} {:>10} {:>7}".format("all", *sums))
	print("  explained = footprint tiles blocked in the map today; newly = footprint tiles walkable today")
	print("")
	print("teleport / spawn tiles inside a footprint: {}".format(len(overlaps)))
	for name, kind, x, y, who in overlaps:
		described = ", ".join("catalog {} (display {}) at {},{}".format(g, world.catalog[g]["display_id"], ax, ay)
			for g, ax, ay in who)
		print("  {} {} ({},{}) <- {}".format(name, kind, x, y, described))


# =========================================================================================================
# start / stop
# =========================================================================================================

def health(port):
	try:
		with urllib.request.urlopen("http://{}:{}{}".format(LOCAL_BIND, port, HEALTH_PATH),
				timeout=HEALTH_TIMEOUT_SECONDS) as response:
			return json.loads(response.read().decode("utf-8"))
	except Exception:  # noqa: BLE001 - anything but our answer means "not ours"
		return None


def stop_server(port):
	record_path = pid_path(port)
	if not os.path.isfile(record_path):
		print("no pid file at {}: nothing to stop".format(os.path.relpath(record_path, fd.REPO)))
		return 0
	with open(record_path, "r", encoding="utf-8") as handle:
		record = json.load(handle)
	answer = health(record.get("port"))
	if not answer or answer.get("service") != SERVICE_MARKER or answer.get("pid") != record.get("pid"):
		print("the recorded editor (pid {}) is not running; removing the stale pid file".format(record.get("pid")))
		os.remove(record_path)
		return 0
	os.kill(int(record["pid"]), signal.SIGTERM)
	os.remove(record_path)
	print("stopped the footprint editor (pid {})".format(record["pid"]))
	return 0


def serve(port):
	try:
		server = editor_server((LOCAL_BIND, port), editor_handler)
	except OSError as error:
		answer = health(port)
		if answer and answer.get("service") == SERVICE_MARKER:
			print("the footprint editor is already running (pid {}): http://{}:{}/".format(answer.get("pid"),
				LOCAL_BIND, port))
			return 0
		print("cannot bind {}:{}: {}".format(LOCAL_BIND, port, error))
		return 1
	record_path = pid_path(port)
	os.makedirs(os.path.dirname(record_path), exist_ok=True)
	with open(record_path, "w", encoding="utf-8", newline="\n") as handle:
		json.dump({"pid": os.getpid(), "port": port, "service": SERVICE_MARKER}, handle)
	print("footprint editor: http://{}:{}/  (pid {}, bound to {} only)".format(LOCAL_BIND, port, os.getpid(),
		LOCAL_BIND), flush=True)
	try:
		server.serve_forever()
	except KeyboardInterrupt:
		pass
	finally:
		server.server_close()
		try:
			with open(record_path, "r", encoding="utf-8") as handle:
				if json.load(handle).get("pid") == os.getpid():
					os.remove(record_path)
		except (OSError, ValueError):
			pass
	return 0


def main():
	global model
	parser = argparse.ArgumentParser(description="Author per-object blocked tiles (HB-0321).")
	parser.add_argument("--foreground", action="store_true", help="serve in this process (the default)")
	parser.add_argument("--report", action="store_true", help="print the coverage report and exit")
	parser.add_argument("--stop", action="store_true", help="stop the editor recorded in the pid file")
	parser.add_argument("--port", type=int, default=DEFAULT_PORT)
	parser.add_argument("--source", choices=("auto", "mysql", "seed"), default="auto")
	parser.add_argument("--hbacli", default=os.environ.get(fd.HBACLI_ENV, fd.HBACLI_DEFAULT))
	parser.add_argument("--authored", default=fd.AUTHORED_PATH)
	args = parser.parse_args()
	if args.stop:
		return stop_server(args.port)
	model = fd.footprint_model(args.source, args.hbacli, os.path.abspath(args.authored))
	if args.report:
		print_report()
		return 0
	return serve(args.port)


if __name__ == "__main__":
	sys.exit(main())
