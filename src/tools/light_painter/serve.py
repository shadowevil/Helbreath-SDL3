"""Light painter: a local web tool to designate light sources on map objects and tiles and tune their intensity (HB-0720).

    python -u src/tools/light_painter/serve.py [--foreground]   serve on 127.0.0.1 (prints the URL)
    python src/tools/light_painter/serve.py --stop [--port N]   stop the painter on that port (its pid file)

Options: --port N (default 18550), --hbacli <path> (default ../hba-lib/.../hbacli.exe, or HB_HBACLI),
--world auto|mysql|seed (where object placements come from; default auto = hb_world SELECT, else the seed).

Bound to 127.0.0.1 only. The writes are the POST routes below: the drafts into painted_lights.json beside this script,
the exported light_emitters.json under build/light_painter/, and the live-reload copy bin/client/dev/light_emitters.json. Nothing here
writes a .hba.
"""

import argparse
import http.server
import json
import os
import re
import signal
import sys
import urllib.parse
import urllib.request

try:
	sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:  # noqa: BLE001 - keep going on a stream that cannot be reconfigured
	pass

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import light_data as ld  # noqa: E402
import light_export as le  # noqa: E402

TOOL_DIR = os.path.dirname(os.path.abspath(__file__))
LOCAL_BIND = "127.0.0.1"
DEFAULT_PORT = 18550                 # 18480 tickets, 18490 footprints, 18520/18521 forges, 18530 water painter
SERVICE_MARKER = "hb-light-painter"
MAX_BODY_BYTES = 2 * 1024 * 1024
WRITE_HEADER = "X-Light-Painter"    # a custom header forces a CORS preflight, which is refused: no cross-site writes
HEALTH_TIMEOUT_SECONDS = 2
MAX_DISPLAY_ID = 65535
MAX_QUERY_CHARS = 64
# index.tpl, not index.html: an edited .html auto-opens a preview tab (memory: no preview tab churn)
STATIC_ROUTES = {
	"/": ("index.tpl", "text/html; charset=utf-8"),
	"/index.html": ("index.tpl", "text/html; charset=utf-8"),
	"/app.js": ("app.js", "text/javascript; charset=utf-8"),
	"/style.css": ("style.css", "text/css; charset=utf-8"),
	"/preview.js": ("preview.js", "text/javascript; charset=utf-8"),
}
FIXTURE_ROUTE = re.compile(r"^/api/fixture/((?:object|cluster|tile):[A-Za-z0-9]{1,6})$")
FRAME_ROUTE = re.compile(r"^/api/frame/(\d{1,5})\.png$")
TILE_THUMB_ROUTE = re.compile(r"^/api/tilethumb/(\d{1,5})\.png$")
BROWSE_ROUTE = re.compile(r"^/api/browse/((?:objcat|tiles):[A-Za-z0-9_]{1,32})$")
CONTENT_SECURITY_POLICY = ("default-src 'self'; script-src 'self'; style-src 'self'; img-src 'self' data:; "
	"connect-src 'self'; object-src 'none'; base-uri 'none'; frame-ancestors 'none'; form-action 'none'")
# The client defines wire commands light_clock (hb_light_clock) and reload_lights (hb_reload_lights); both are in
# agent_mcp.py. The client also polls the override file every 500 ms, so Check in client works without the bridge.
BRIDGE_RELOAD_COMMAND = "hb_reload_lights {}   (the client also polls the file every 500 ms, so this only makes it immediate)"
CHECK_IN_BRIDGE_STEPS = [
	"hb_set_time_of_day {\"t01\": 0}   (midnight, so the lamps are lit)",
	"hb_light_clock {\"seconds\": 0}   (optional: pin the flicker so two captures match)",
]

STORE_ROOTS = [os.path.join(ld.REPO, ".claude", "scratch"), os.path.join(ld.REPO, "build")]   # where a test store may live

model = None


def under(path, root):
	path, root = os.path.normcase(os.path.realpath(path)), os.path.normcase(os.path.realpath(root))
	return os.path.commonpath([path, root]) == root and path != root


def assets_stamp():
	"""Changes when a page file does, so an open page can notice it is stale (and say so, never reload by itself)."""
	return max(os.stat(os.path.join(TOOL_DIR, name)).st_mtime_ns for name, _type in STATIC_ROUTES.values())


def pid_path(port):
	return os.path.join(ld.CACHE_DIR, "serve_{}.pid".format(port))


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

	def host_ok(self):
		host = (self.headers.get("Host") or "").lower()
		port = self.server.server_address[1]
		return host in ("127.0.0.1:{}".format(port), "localhost:{}".format(port))

	def read_body(self):
		try:
			length = int(self.headers.get("Content-Length") or 0)
		except ValueError:
			return None
		if length <= 0 or length > MAX_BODY_BYTES:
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

	def send_fault(self, error):
		try:
			self.send_json({"error": "internal error: {}: {}".format(type(error).__name__, error)}, 500)
		except OSError:
			pass   # the client already went away

	def handle_get(self):
		if not self.host_ok():
			self.send_json({"error": "unexpected Host header"}, 403)
			return
		path, _sep, query_text = self.path.partition("?")
		if path == "/api/health":
			self.send_json({"service": SERVICE_MARKER, "pid": os.getpid(), "assets": assets_stamp()})
			return
		if path in STATIC_ROUTES:
			name, content_type = STATIC_ROUTES[path]
			with open(os.path.join(TOOL_DIR, name), "rb") as handle:
				self.send_body(200, handle.read(), content_type)
			return
		if path == "/api/summary":
			self.send_json(model.summary())
			return
		match = FIXTURE_ROUTE.match(path)
		if match:
			detail = model.detail(match.group(1))
			self.send_json(detail if detail else {"error": "no such fixture"}, 200 if detail else 404)
			return
		if path == "/api/browse":
			self.send_json(model.browse())
			return
		match = BROWSE_ROUTE.match(path)
		if match:
			rows = model.browse_group(match.group(1))
			self.send_json(rows if rows is not None else {"error": "no such group"}, 200 if rows is not None else 404)
			return
		if path == "/api/search":
			query = urllib.parse.parse_qs(query_text).get("q", [""])[0][:MAX_QUERY_CHARS]
			self.send_json(model.search(query))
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
		except Exception as error:  # noqa: BLE001 - includes RecursionError from a deeply nested body
			self.send_fault(error)

	def handle_post(self):
		if not self.host_ok() or self.headers.get(WRITE_HEADER) != "1":
			self.send_json({"error": "refused"}, 403)
			return
		body = self.read_body()
		if not isinstance(body, dict):
			self.send_json({"error": "bad body"}, 400)
			return
		path = self.path.split("?", 1)[0]
		try:
			if path == "/api/area":
				self.area(body)
			elif path == "/api/strays":
				self.strays(body)
			elif path == "/api/store":
				self.save(body)
			elif path == "/api/add_object":
				self.add_object(body)
			elif path == "/api/export":
				self.export(body)
			elif path == "/api/check_in":
				self.check_in(body)
			else:
				self.send_json({"error": "not found"}, 404)
		except (ValueError, le.export_error) as error:
			self.send_json({"error": str(error)}, 400)
		except OSError as error:
			self.send_json({"error": "write failed: {}".format(error)}, 500)

	def area(self, body):
		name, x, y = body.get("map"), body.get("x"), body.get("y")
		radius = body.get("radius", 9)
		if not isinstance(name, str) or name not in model.maps or not all(le.is_int(v) for v in (x, y, radius)):
			self.send_json({"error": "map, x, y and radius are required"}, 400)
			return
		tiles, _attrs = model.maps[name]
		if not (0 <= x < tiles.shape[1] and 0 <= y < tiles.shape[0]):
			self.send_json({"error": "outside the map"}, 400)
			return
		self.send_json(model.area(name, x, y, radius))

	def strays(self, body):
		letter, anchor = body.get("letter"), body.get("anchor")
		found = model.strays_for(letter, anchor) if isinstance(letter, str) and le.is_int(anchor) else None
		if found is None:
			self.send_json({"error": "letter and anchor are required"}, 400)
			return
		self.send_json({"strays": found})

	def save(self, body):
		extra, fixtures = body.get("extra_objects", []), body.get("fixtures")
		if not isinstance(fixtures, dict) or not isinstance(extra, list) or not all(
				le.is_int(i) and 0 < i <= MAX_DISPLAY_ID for i in extra):
			self.send_json({"error": "extra_objects (display ids) and fixtures (an object) are required"}, 400)
			return
		revision = model.save_store(extra, fixtures, body.get("revision"))
		self.send_json({"ok": True, "revision": revision})

	def add_object(self, body):
		display_id = body.get("display_id")
		if not le.is_int(display_id) or not 0 < display_id <= MAX_DISPLAY_ID:
			self.send_json({"error": "display_id must be a positive integer"}, 400)
			return
		if display_id not in {r["display_id"] for r in model.world.catalog.values()}:
			self.send_json({"error": "no object has display id {}".format(display_id)}, 404)
			return
		model.add_extra_object(display_id, body.get("revision"))
		self.send_json(model.summary())

	def export(self, body):
		text, report = model.export(body.get("write") is True, body.get("revision"))
		self.send_json({"ok": True, "report": report, "text": text if body.get("text") else None})

	def check_in(self, body):
		text, report = model.check_in(body.get("revision"))
		report["bridge_steps"] = list(CHECK_IN_BRIDGE_STEPS) + [BRIDGE_RELOAD_COMMAND]
		self.send_json({"ok": True, "report": report})


def stop(port):
	path = pid_path(port)
	if not os.path.isfile(path):
		print("no painter recorded on port", port)
		return
	with open(path, encoding="ascii") as handle:
		pid = int(handle.read().strip() or 0)
	# only a painter that answers on this port with the recorded pid is stopped: a stale pid file must never kill
	# whatever process reused that number
	try:
		with urllib.request.urlopen("http://{}:{}/api/health".format(LOCAL_BIND, port), timeout=HEALTH_TIMEOUT_SECONDS) as res:
			health = json.loads(res.read().decode("utf-8"))
	except (OSError, ValueError):
		health = {}
	if health.get("service") != SERVICE_MARKER or health.get("pid") != pid:
		print("no painter answering on port", port, "with pid", pid, "- removing the stale pid file only")
		os.remove(path)
		return
	os.kill(pid, signal.SIGTERM)
	print("stopped pid", pid)
	os.remove(path)


def main():
	global model
	parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
	parser.add_argument("--port", type=int, default=DEFAULT_PORT)
	parser.add_argument("--hbacli", default=os.environ.get(ld.HBACLI_ENV, ld.HBACLI_DEFAULT))
	parser.add_argument("--world", default="auto", choices=("auto", "mysql", "seed"))
	parser.add_argument("--store", default=ld.STORE_PATH, help="the drafts file (default painted_lights.json beside this script)")
	parser.add_argument("--allow-live", action="store_true", help="with --store: let Check in write bin/client/dev/light_emitters.json")
	parser.add_argument("--stop", action="store_true")
	parser.add_argument("--foreground", action="store_true")
	args = parser.parse_args()
	os.makedirs(ld.CACHE_DIR, exist_ok=True)
	if args.stop:
		stop(args.port)
		return
	store_path = os.path.realpath(args.store)
	if os.path.normcase(store_path) != os.path.normcase(os.path.realpath(ld.STORE_PATH)):
		if not any(under(store_path, root) for root in STORE_ROOTS):
			raise SystemExit("--store refused: {} is outside .claude/scratch/ and build/".format(store_path))
		ld.configure_store(store_path, args.allow_live)
	model = ld.light_model(args.hbacli, args.world)
	server = http.server.ThreadingHTTPServer((LOCAL_BIND, args.port), painter_handler)
	with open(pid_path(args.port), "w", encoding="ascii") as handle:
		handle.write(str(os.getpid()))
	print("light painter: http://{}:{}/".format(LOCAL_BIND, args.port), flush=True)
	try:
		server.serve_forever()
	finally:
		if os.path.isfile(pid_path(args.port)):
			os.remove(pid_path(args.port))


if __name__ == "__main__":
	main()
