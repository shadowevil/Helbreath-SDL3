"""Grass painter: a local web tool to author per-tile grass masks and simulate blades of grass on a real map area
before anything goes into the client (HB-0741).

    python -u src/tools/grass_painter/serve.py [--foreground]   serve on 127.0.0.1 (prints the URL)
    python src/tools/grass_painter/serve.py --stop [--port N]   stop the painter on that port (its pid file)

Options: --port N (default 18560), --look-file <path> (shared look presets file, default bin/client/dev/grass_look.local.json), --hbacli <path> (default ../hba-lib/.../hbacli.exe, or HB_HBACLI),
--world auto|mysql|seed (where object placements come from; default auto = hb_world SELECT, else the seed).

Bound to 127.0.0.1 only. Writes (POST routes, which need the X-Grass-Painter header): painted_grass.json beside this
script, the shared look file bin/client/dev/grass_look.local.json (HB-0823), grass_reviewed.json (tiles marked reviewed), and game-view captures as build/screenshots/grass_<name>.png.
Nothing here writes a .hba, the client or bin/. The classifier's results are written by classify_tiles.py, not here.
"""

import argparse
import base64
import http.server
import json
import os
import re
import signal
import sys
import urllib.parse
import urllib.request

try:
	sys.stdout.reconfigure(encoding="ascii", errors="replace")
except Exception:  # noqa: BLE001 - keep going on a stream that cannot be reconfigured
	pass

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import grass_data as gd  # noqa: E402

TOOL_DIR = os.path.dirname(os.path.abspath(__file__))
LOCAL_BIND = "127.0.0.1"
DEFAULT_PORT = 18560   # 18480 tickets, 18490 footprints, 18520/18521 forges, 18530 water, 18550 light
SERVICE_MARKER = "hb-grass-painter"
MAX_BODY_BYTES = 256 * 1024
BYTES_PER_MB = 1024 * 1024
# Worst case of a capture (derived, not measured): a radius-17 area is 35 x 35 tiles = 1120 x 1120 px, 3x = 3360 x 3360 px,
# raw RGBA 45.2 MB, which bounds the PNG; base64 adds a third (60.4 MB) plus the JSON wrapper. Real captures measured
# 0.5-1.1 MB, so this cap is headroom for the full-area case, not the usual size.
MAX_CAPTURE_BYTES = 64 * 1024 * 1024
CAPTURE_DIR = os.path.join(gd.REPO, "build", "screenshots")
CAPTURE_NAME = re.compile(r"^[a-z0-9_-]{1,48}$")
PNG_PREFIX = "data:image/png;base64,"
PNG_MAGIC = b"\x89PNG\r\n\x1a\n"
WRITE_HEADER = "X-Grass-Painter"   # a custom header forces a CORS preflight, which is refused: no cross-site writes
HEALTH_TIMEOUT_SECONDS = 2
MAX_TILE_ID = 65535
# index.tpl, not index.html: an edited .html auto-opens a preview tab
STATIC_ROUTES = {
	"/": ("index.tpl", "text/html; charset=utf-8"),
	"/index.html": ("index.tpl", "text/html; charset=utf-8"),
	"/app.js": ("app.js", "text/javascript; charset=utf-8"),
	"/sim.js": ("sim.js", "text/javascript; charset=utf-8"),
	"/grass_core.js": ("grass_core.js", "text/javascript; charset=utf-8"),
	"/sim_worker.js": ("sim_worker.js", "text/javascript; charset=utf-8"),
	"/style.css": ("style.css", "text/css; charset=utf-8"),
}
# a change here needs a reload; style.css is swapped in place
SCRIPT_FILES = ("index.tpl", "app.js", "sim.js", "grass_core.js", "sim_worker.js")
FRAME_ROUTE = re.compile(r"^/api/frame/(\d{1,5})\.png$")
TILE_THUMB_ROUTE = re.compile(r"^/api/tilethumb/(\d{1,5})\.png$")
TILE_ROUTE = re.compile(r"^/api/tile/(\d{1,5})$")
CONTENT_SECURITY_POLICY = ("default-src 'self'; script-src 'self'; style-src 'self'; img-src 'self' data:; "
	"connect-src 'self'; object-src 'none'; base-uri 'none'; frame-ancestors 'none'; form-action 'none'")

model = None
shared = None     # the shared look presets file (grass_data.shared_looks), HB-0823


def stamp_of(names):
	return max(os.stat(os.path.join(TOOL_DIR, name)).st_mtime_ns for name in names)


def pid_path(port):
	return os.path.join(gd.CACHE_DIR, "serve_{}.pid".format(port))


def is_int(value):
	return isinstance(value, int) and not isinstance(value, bool)


class body_too_large(Exception):
	"""The request body is over the limit for its route; carries a message naming both sizes."""


class painter_handler(http.server.BaseHTTPRequestHandler):
	server_version = SERVICE_MARKER
	sys_version = ""

	def version_string(self):
		return self.server_version

	def log_message(self, fmt, *args):  # quiet: one line per request is noise in the background task
		pass

	def send_body(self, status, body, content_type):
		self.send_response(status)
		self.send_header("Content-Type", content_type)
		self.send_header("Content-Length", str(len(body)))
		self.send_header("Cache-Control", "no-store")
		self.send_header("X-Content-Type-Options", "nosniff")
		self.send_header("Content-Security-Policy", CONTENT_SECURITY_POLICY)
		self.end_headers()
		self.wfile.write(body)

	def send_json(self, value, status=200):
		self.send_body(status, json.dumps(value).encode("utf-8"), "application/json; charset=utf-8")

	def send_fault(self, error):
		try:
			self.send_json({"error": "internal error: {}: {}".format(type(error).__name__, error)}, 500)
		except OSError:
			pass

	def host_ok(self):
		host = (self.headers.get("Host") or "").lower()
		port = self.server.server_address[1]
		return host in ("127.0.0.1:{}".format(port), "localhost:{}".format(port))

	def read_body(self, limit=MAX_BODY_BYTES):
		try:
			length = int(self.headers.get("Content-Length") or 0)
		except ValueError:
			return None
		if length > limit:
			raise body_too_large("request body is {:.1f} MB, over the {:.1f} MB limit for this route".format(
				length / BYTES_PER_MB, limit / BYTES_PER_MB))
		if length <= 0:
			return None
		try:
			return json.loads(self.rfile.read(length).decode("utf-8"))
		except (ValueError, UnicodeDecodeError):
			return None

	def do_GET(self):
		try:
			self.handle_get()
		except Exception as error:  # noqa: BLE001 - a handler fault answers 500 instead of killing the thread
			self.send_fault(error)

	def handle_get(self):
		if not self.host_ok():
			self.send_json({"error": "unexpected Host header"}, 403)
			return
		path, _sep, query = self.path.partition("?")
		if path == "/api/health":
			self.send_json({"service": SERVICE_MARKER, "pid": os.getpid(), "scripts": stamp_of(SCRIPT_FILES),
				"style": stamp_of(("style.css",)), "revision": model.revision(), "looks": shared.stamp()})
			return
		if path in STATIC_ROUTES:
			name, content_type = STATIC_ROUTES[path]
			with open(os.path.join(TOOL_DIR, name), "rb") as handle:
				self.send_body(200, handle.read(), content_type)
			return
		if path == "/api/summary":
			self.send_json({"maps": sorted(model.maps), "store": model.store_view(), "world": model.world.source,
				"list": model.list_view(), "reviewed": sorted(model.reviewed)})
			return
		if path == "/api/looks":
			self.send_json(shared.view(model.store["look"]))
			return
		if path == "/api/store":
			self.send_json(model.store_view())
			return
		if path == "/api/list":
			self.send_json(model.list_view())
			return
		if path == "/api/review":
			self.send_json(model.review_view())
			return
		if path in ("/api/map", "/api/atlas"):
			self.whole_map(path, urllib.parse.parse_qs(query))
			return
		if path == "/api/maplist":
			rows = model.map_rows(urllib.parse.parse_qs(query).get("map", [""])[0])
			self.send_json(rows if rows is not None else {"error": "no such map"}, 200 if rows is not None else 404)
			return
		match = TILE_ROUTE.match(path)
		if match:
			detail = model.tile_detail(int(match.group(1)))
			self.send_json(detail if detail else {"error": "no art for that tile id"}, 200 if detail else 404)
			return
		match = TILE_THUMB_ROUTE.match(path)
		if match:
			png = model.tile_thumb(int(match.group(1)))
			if png is None:
				self.send_json({"error": "no art for that tile id"}, 404)
				return
			self.send_body(200, png, "image/png")
			return
		match = FRAME_ROUTE.match(path)
		if match:
			png = model.frame_png(int(match.group(1)))
			if png is None:
				self.send_json({"error": "no art for that display id"}, 404)
				return
			self.send_body(200, png, "image/png")
			return
		self.send_json({"error": "not found"}, 404)

	def do_POST(self):
		try:
			self.handle_post()
		except Exception as error:  # noqa: BLE001
			self.send_fault(error)

	def handle_post(self):
		if not self.host_ok() or self.headers.get(WRITE_HEADER) != "1":
			self.send_json({"error": "refused"}, 403)
			return
		path = self.path.split("?", 1)[0]
		try:
			body = self.read_body(MAX_CAPTURE_BYTES if path == "/api/capture" else MAX_BODY_BYTES)
		except body_too_large as error:
			self.close_connection = True      # the oversize body is left unread, so the connection cannot be reused
			self.send_json({"error": str(error)}, 413)
			return
		if not isinstance(body, dict):
			self.send_json({"error": "bad body"}, 400)
			return
		try:
			revision = body.get("revision")
			if path == "/api/area":
				self.area(body)
			elif path == "/api/painted/bulk":
				tiles = body.get("tiles")
				if not isinstance(tiles, list) or not all(isinstance(t, dict) for t in tiles):
					raise ValueError("tiles must be a list of {id, rows}")
				self.send_json({"ok": True, "revision": model.save_tiles(tiles, revision)})
			elif path == "/api/painted/clear":
				self.send_json({"ok": True, "revision": model.clear_tile(tile_id(body.get("id")), revision)})
			elif path == "/api/reviewed":
				reviewed = body.get("reviewed")
				if not isinstance(reviewed, bool):
					raise ValueError("reviewed must be true or false")
				self.send_json({"ok": True, "reviewed": model.set_reviewed(tile_id(body.get("id")), reviewed)})
			elif path == "/api/capture":
				self.capture(body)
			elif path == "/api/look":
				self.send_json({"ok": True, "revision": model.set_look(body.get("look"), body.get("revision"))})
			elif path.startswith("/api/looks/"):
				self.send_json({"ok": True, "revision": self.shared_write(path, body)})
			elif path == "/api/displacement":
				self.send_json({"ok": True, "revision": model.set_displacement(body.get("weights"), revision)})
			else:
				self.send_json({"error": "not found"}, 404)
		except (ValueError, gd.shared_error) as error:
			self.send_json({"error": str(error)}, 400)
		except OSError as error:
			self.send_json({"error": "write failed: {}".format(error)}, 500)

	def shared_write(self, path, body):
		"""/api/looks/active {index}, /api/looks/save {index, look}, /api/looks/add {name, look}; all carry the file revision."""
		revision, base = body.get("revision"), model.store["look"]
		if path == "/api/looks/active":
			return shared.set_active(body.get("index"), revision, base)
		if path == "/api/looks/save":
			return shared.save_preset(body.get("index"), body.get("look"), revision, base)
		if path == "/api/looks/add":
			return shared.add_preset(body.get("name"), body.get("look"), revision, base)
		raise ValueError("not found")

	def area(self, body):
		name, x, y, radius = body.get("map"), body.get("x"), body.get("y"), body.get("radius", 17)
		if not isinstance(name, str) or not all(is_int(v) for v in (x, y, radius)):
			self.send_json({"error": "map, x, y and radius are required"}, 400)
			return
		if name == gd.UNPLACED:      # an unplaced tile alone: x is its id
			tile_id(x)
		elif name in model.maps:
			tiles, _attrs = model.maps[name]
			if not (0 <= x < tiles.shape[1] and 0 <= y < tiles.shape[0]):
				self.send_json({"error": "outside the map"}, 400)
				return
		else:
			self.send_json({"error": "no such map"}, 400)
			return
		self.send_json(model.area(name, x, y, radius))

	def whole_map(self, path, query):
		"""/api/map: a map's cells, tile info and objects; /api/atlas: its tile art as one PNG. ?map=<name>, and on the
		UNPLACED pseudo map &id=<tile id> (that tile alone)."""
		name = query.get("map", [""])[0]
		tid = 0
		if name == gd.UNPLACED:
			try:
				tid = tile_id(int(query.get("id", ["0"])[0]))
			except ValueError:
				self.send_json({"error": "a tile id is required"}, 400)
				return
		elif name not in model.maps:
			self.send_json({"error": "no such map"}, 404)
			return
		if path == "/api/map":
			self.send_json(model.map_view(name, tid))
		else:
			self.send_body(200, model.map_atlas(name, tid), "image/png")

	def capture(self, body):
		"""A game-view capture from the page, written only as build/screenshots/grass_<name>.png."""
		name, png = body.get("name"), body.get("png")
		if not isinstance(name, str) or not CAPTURE_NAME.match(name) or not isinstance(png, str) or not png.startswith(PNG_PREFIX):
			raise ValueError("name ([a-z0-9_-]) and a PNG data URI are required")
		data = base64.b64decode(png[len(PNG_PREFIX):], validate=True)
		if not data.startswith(PNG_MAGIC):
			raise ValueError("not a PNG")
		os.makedirs(CAPTURE_DIR, exist_ok=True)
		target = os.path.join(CAPTURE_DIR, "grass_{}.png".format(name))
		with open(target, "wb") as handle:
			handle.write(data)
		self.send_json({"ok": True, "path": os.path.relpath(target, gd.REPO).replace("\\", "/"), "bytes": len(data)})


def tile_id(value):
	if not is_int(value) or not 0 < value <= MAX_TILE_ID:
		raise ValueError("a tile id is required")
	return value


def stop(port):
	path = pid_path(port)
	if not os.path.isfile(path):
		print("no grass painter recorded on port", port)
		return
	with open(path, encoding="ascii") as handle:
		pid = int(handle.read().strip() or 0)
	# only a painter that answers on this port with the recorded pid is stopped: a stale pid never kills another process
	try:
		with urllib.request.urlopen("http://{}:{}/api/health".format(LOCAL_BIND, port), timeout=HEALTH_TIMEOUT_SECONDS) as res:
			health = json.loads(res.read().decode("utf-8"))
	except (OSError, ValueError):
		health = {}
	if health.get("service") != SERVICE_MARKER or health.get("pid") != pid:
		print("no grass painter answering on port", port, "with pid", pid, "- removing the stale pid file only")
		os.remove(path)
		return
	os.kill(pid, signal.SIGTERM)
	print("stopped pid", pid)
	os.remove(path)


def main():
	global model, shared
	parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
	parser.add_argument("--port", type=int, default=DEFAULT_PORT)
	parser.add_argument("--hbacli", default=os.environ.get(gd.pd.HBACLI_ENV, gd.pd.HBACLI_DEFAULT))
	parser.add_argument("--world", default="auto", choices=("auto", "mysql", "seed"))
	parser.add_argument("--look-file", default=gd.SHARED_PATH, help="the shared look presets file (default bin/client/dev/grass_look.local.json)")
	parser.add_argument("--stop", action="store_true")
	parser.add_argument("--foreground", action="store_true", help="accepted for symmetry; the server always runs in the foreground")
	args = parser.parse_args()
	os.makedirs(gd.CACHE_DIR, exist_ok=True)
	if args.stop:
		stop(args.port)
		return
	model = gd.grass_model(args.hbacli, args.world)
	shared = gd.shared_looks(args.look_file)
	server = http.server.ThreadingHTTPServer((LOCAL_BIND, args.port), painter_handler)
	with open(pid_path(args.port), "w", encoding="ascii") as handle:
		handle.write(str(os.getpid()))
	print("grass painter: http://{}:{}/ (pid {})".format(LOCAL_BIND, args.port, os.getpid()), flush=True)
	try:
		server.serve_forever()
	finally:
		if os.path.isfile(pid_path(args.port)):
			os.remove(pid_path(args.port))


if __name__ == "__main__":
	main()
