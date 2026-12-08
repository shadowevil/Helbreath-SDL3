"""Snow painter: a local web tool to judge the snow look on real maps before any client work (HB-0905).

    python -u src/tools/snow_painter/serve.py [--foreground]   serve on 127.0.0.1 (prints the URL)
    python src/tools/snow_painter/serve.py --stop [--port N]   stop the painter on that port (its pid file)

Options: --port N (default 18570), --hbacli <path> (default: HB_HBACLI, then hba-lib's hbacli.exe, then hba-lib's
hbacs.exe), --world auto|mysql|seed (where object placements come from; default auto = hb_world SELECT, else the seed).

Bound to 127.0.0.1 only, Host-checked. Writes (POST routes, which need the X-Snow-Painter header): painted_snow_caps.json
beside this script, the snow look presets file bin/client/dev/snow_look.local.json, and captures as
build/screenshots/snow_painter_<name>.png. Nothing here writes a .hba, the client or any other tool's files.

The grass blade simulation is the grass painter's own code, served read only from src/tools/grass_painter
(grass_core.js, sim.js, its sim_worker.js as /grass_sim_worker.js). /sim_worker.js is this tool's snow_worker.js, which
loads the grass worker and buries blades under the snow at bake time.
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

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import snow_data as sd  # noqa: E402

TOOL_DIR = os.path.dirname(os.path.abspath(__file__))
LOCAL_BIND = "127.0.0.1"
DEFAULT_PORT = 18570   # 18480 tickets, 18490 footprints, 18520/18521 forges, 18530 water, 18550 light, 18560 grass
SERVICE_MARKER = "hb-snow-painter"
MAX_BODY_BYTES = 256 * 1024
MAX_CAP_BYTES = 4 * 1024 * 1024        # a 400 x 400 building mask: 160k px, worst-case RLE 320 KB, base64 427 KB
MAX_CAPTURE_BYTES = 32 * 1024 * 1024   # a 1600 x 1200 capture as base64 PNG, with headroom
BYTES_PER_MB = 1024 * 1024
CAPTURE_DIR = os.path.join(sd.REPO, "build", "screenshots")
CAPTURE_NAME = re.compile(r"^[a-z0-9_-]{1,48}$")
PNG_PREFIX = "data:image/png;base64,"
PNG_MAGIC = b"\x89PNG\r\n\x1a\n"
WRITE_HEADER = "X-Snow-Painter"   # a custom header forces a CORS preflight, which is refused: no cross-site writes
HEALTH_TIMEOUT_SECONDS = 2
JS = "text/javascript; charset=utf-8"
# path -> (folder, file, content type); the grass files are served read only from the grass painter's folder
STATIC_ROUTES = {
	"/": (TOOL_DIR, "index.tpl", "text/html; charset=utf-8"),
	"/index.html": (TOOL_DIR, "index.tpl", "text/html; charset=utf-8"),
	"/app.js": (TOOL_DIR, "app.js", JS),
	"/snow_core.js": (TOOL_DIR, "snow_core.js", JS),
	"/snow_layer.js": (TOOL_DIR, "snow_layer.js", JS),
	"/caps.js": (TOOL_DIR, "caps.js", JS),
	"/sprites.js": (TOOL_DIR, "sprites.js", JS),
	"/snowfall.js": (TOOL_DIR, "snowfall.js", JS),
	"/sim_worker.js": (TOOL_DIR, "snow_worker.js", JS),
	"/style.css": (TOOL_DIR, "style.css", "text/css; charset=utf-8"),
	"/grass_core.js": (sd.GRASS_DIR, "grass_core.js", JS),
	"/sim.js": (sd.GRASS_DIR, "sim.js", JS),
	"/grass_sim_worker.js": (sd.GRASS_DIR, "sim_worker.js", JS),
}
SCRIPT_FILES = [(folder, name) for folder, name, kind in STATIC_ROUTES.values() if kind != "text/css; charset=utf-8"]
FRAME_ROUTE = re.compile(r"^/api/frame/(\d{1,5})\.png$")
# the generated snowflake art (src/tools/snowflake_art), served read only
FLAKE_DIR = os.path.join(sd.REPO, "build", "snowflakes")
FLAKE_ROUTES = {
	"/api/flakes.png": ("snowflakes_sheet.png", "image/png"),
	"/api/flakes.json": ("snowflakes_sheet.json", "application/json; charset=utf-8"),
}
CONTENT_SECURITY_POLICY = ("default-src 'self'; script-src 'self'; style-src 'self'; img-src 'self' data:; "
	"connect-src 'self'; worker-src 'self'; object-src 'none'; base-uri 'none'; frame-ancestors 'none'; form-action 'none'")

model = None
looks = None


def stamp_of(files):
	return max(os.stat(os.path.join(folder, name)).st_mtime_ns for folder, name in files)


def pid_path(port):
	return os.path.join(sd.CACHE_DIR, "serve_{}.pid".format(port))


class body_too_large(Exception):
	"""The request body is over the limit for its route."""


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

	def read_body(self, limit):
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
		params = urllib.parse.parse_qs(query)
		if path == "/api/health":
			self.send_json({"service": SERVICE_MARKER, "pid": os.getpid(), "scripts": stamp_of(SCRIPT_FILES),
				"style": stamp_of([(TOOL_DIR, "style.css")]), "caps": model.caps_view()["revision"], "looks": looks.stamp()})
			return
		if path in STATIC_ROUTES:
			folder, name, content_type = STATIC_ROUTES[path]
			with open(os.path.join(folder, name), "rb") as handle:
				self.send_body(200, handle.read(), content_type)
			return
		if path == "/api/summary":
			self.send_json({"maps": model.maps(), "world": model.grass.world.source, "grass_look": model.table_look,
				"grass_view": model.table_view, "specs": sd.specs_view(), "defaults": sd.default_look(), "looks": looks.view(),
				"caps": model.caps_view(), "hbacli": os.path.basename(model.hbacli)})
			return
		if path == "/api/players":
			self.send_json(model.player_view())
			return
		if path == "/api/looks":
			self.send_json(looks.view())
			return
		if path == "/api/caps":
			self.send_json(model.caps_view())
			return
		if path in ("/api/map", "/api/atlas"):
			name = params.get("map", [""])[0]
			if name not in model.grass.maps:
				self.send_json({"error": "no such map"}, 404)
				return
			if path == "/api/map":
				self.send_json(model.map_view(name))
			else:
				self.send_body(200, model.map_atlas(name), "image/png")
			return
		if path in ("/api/sprite.png", "/api/sprite.json"):
			sheet = model.sprite_sheet(params.get("archive", [""])[0], params.get("path", [""])[0])
			if sheet is None:
				self.send_json({"error": "no such sprite sheet"}, 404)
			elif path == "/api/sprite.png":
				self.send_body(200, sheet[0], "image/png")
			else:
				self.send_json(sheet[1])
			return
		if path in FLAKE_ROUTES:
			name, content_type = FLAKE_ROUTES[path]
			flake_path = os.path.join(FLAKE_DIR, name)
			if not os.path.isfile(flake_path):
				self.send_json({"error": "no flake sheet; run src/tools/snowflake_art/snowflake_art.py"}, 404)
				return
			with open(flake_path, "rb") as handle:
				self.send_body(200, handle.read(), content_type)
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
		limit = MAX_CAPTURE_BYTES if path == "/api/capture" else MAX_CAP_BYTES if path == "/api/caps/save" else MAX_BODY_BYTES
		try:
			body = self.read_body(limit)
		except body_too_large as error:
			self.close_connection = True      # the oversize body is left unread, so the connection cannot be reused
			self.send_json({"error": str(error)}, 413)
			return
		if not isinstance(body, dict):
			self.send_json({"error": "bad body"}, 400)
			return
		try:
			revision = body.get("revision")
			if path == "/api/caps/save":
				self.send_json({"ok": True, "revision": model.save_cap(body)})
			elif path == "/api/caps/clear":
				self.send_json({"ok": True, "revision": model.clear_cap(body)})
			elif path == "/api/looks/active":
				self.send_json({"ok": True, "revision": looks.set_active(body.get("index"), revision)})
			elif path == "/api/looks/save":
				self.send_json({"ok": True, "revision": looks.save_preset(body.get("index"), body.get("look"), revision)})
			elif path == "/api/looks/add":
				self.send_json({"ok": True, "revision": looks.add_preset(body.get("name"), body.get("look"), revision)})
			elif path == "/api/capture":
				self.capture(body)
			else:
				self.send_json({"error": "not found"}, 404)
		except (ValueError, sd.look_error) as error:
			self.send_json({"error": str(error)}, 400)
		except OSError as error:
			self.send_json({"error": "write failed: {}".format(error)}, 500)

	def capture(self, body):
		"""A capture from the page, written only as build/screenshots/snow_painter_<name>.png."""
		name, png = body.get("name"), body.get("png")
		if not isinstance(name, str) or not CAPTURE_NAME.match(name) or not isinstance(png, str) or not png.startswith(PNG_PREFIX):
			raise ValueError("name ([a-z0-9_-]) and a PNG data URI are required")
		data = base64.b64decode(png[len(PNG_PREFIX):], validate=True)
		if not data.startswith(PNG_MAGIC):
			raise ValueError("not a PNG")
		os.makedirs(CAPTURE_DIR, exist_ok=True)
		target = os.path.join(CAPTURE_DIR, "snow_painter_{}.png".format(name))
		with open(target, "wb") as handle:
			handle.write(data)
		self.send_json({"ok": True, "path": os.path.relpath(target, sd.REPO).replace("\\", "/"), "bytes": len(data)})


def stop(port):
	path = pid_path(port)
	if not os.path.isfile(path):
		print("no snow painter recorded on port", port)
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
		print("no snow painter answering on port", port, "with pid", pid, "- removing the stale pid file only")
		os.remove(path)
		return
	os.kill(pid, signal.SIGTERM)
	print("stopped pid", pid)
	os.remove(path)


def main():
	global model, looks
	parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
	parser.add_argument("--port", type=int, default=DEFAULT_PORT)
	parser.add_argument("--hbacli", default=os.environ.get(sd.pd.HBACLI_ENV, ""))
	parser.add_argument("--world", default="auto", choices=("auto", "mysql", "seed"))
	parser.add_argument("--stop", action="store_true")
	parser.add_argument("--foreground", action="store_true", help="accepted for symmetry; the server always runs in the foreground")
	args = parser.parse_args()
	os.makedirs(sd.CACHE_DIR, exist_ok=True)
	if args.stop:
		stop(args.port)
		return
	model = sd.snow_model(args.hbacli, args.world)
	looks = sd.snow_looks(sd.LOOK_PATH)
	server = http.server.ThreadingHTTPServer((LOCAL_BIND, args.port), painter_handler)
	with open(pid_path(args.port), "w", encoding="ascii") as handle:
		handle.write(str(os.getpid()))
	print("snow painter: http://{}:{}/ (pid {})".format(LOCAL_BIND, args.port, os.getpid()), flush=True)
	try:
		server.serve_forever()
	finally:
		if os.path.isfile(pid_path(args.port)):
			os.remove(pid_path(args.port))


if __name__ == "__main__":
	main()
