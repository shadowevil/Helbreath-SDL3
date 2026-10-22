"""Water tile painter: a local web tool to hand-paint water masks and designate collision / no-foam per tile (HB-0714).

    python -u src/tools/water_painter/serve.py [--foreground]   serve on 127.0.0.1 (prints the URL)
    python src/tools/water_painter/serve.py --stop [--port N]   stop the painter on that port (its pid file)

Options: --port N (default 18530), --table <water_tiles.json> (default: data/water_tiles.json read from
general.hba), --hbacli <path> (default ../hba-lib/.../hbacli.exe, or HB_HBACLI), --queue id,id,... (adds ids
to the paint queue at start), --queue-file <json> ({"ids": [...], "labels": {"id": "group"}} put at the front of
the queue, shown under their group headings).

Bound to 127.0.0.1 only. The writes are the POST routes below, all into painted_tiles.json beside this script.
"""

import argparse
import http.server
import json
import os
import re
import signal
import sys
import urllib.request

try:
	sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:  # noqa: BLE001 - keep going on a stream that cannot be reconfigured
	pass

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import painter_data as pd  # noqa: E402 - the sibling module, found through the path above

TOOL_DIR = os.path.dirname(os.path.abspath(__file__))
LOCAL_BIND = "127.0.0.1"
DEFAULT_PORT = 18530                 # 18480 tickets, 18490 footprints, 18520/18521 forges
SERVICE_MARKER = "hb-water-painter"
MAX_BODY_BYTES = 4 * 1024 * 1024     # a bulk save or override set: ~800 bytes per tile, thousands of tiles
MAX_BULK_TILES = 5000
MAX_TILE_ID = 65535                  # tile ids are uint16 in the map files
WRITE_HEADER = "X-Water-Painter"     # a custom header forces a CORS preflight, which is refused: no cross-site writes
MAX_LABEL_CHARS = 64                 # a queue group name ("canals", a map name)
MAX_AUTO_TILES = 400                # the object finder costs ~30 ms a tile (measured: 85 tiles in 2.7 s)
MAX_REGION_RADIUS = 17              # a 35x35 tile region at most (1120 px square, measured ~0.75 s to bake)
HEALTH_TIMEOUT_SECONDS = 2
STATIC_ROUTES = {
	"/": ("index.html", "text/html; charset=utf-8"),
	"/index.html": ("index.html", "text/html; charset=utf-8"),
	"/app.js": ("app.js", "text/javascript; charset=utf-8"),
	"/style.css": ("style.css", "text/css; charset=utf-8"),
}
TILE_ROUTE = re.compile(r"^/api/tile/(\d{1,5})$")
PAINTED_ROUTE = re.compile(r"^/api/painted/(\d{1,5})$")
CLEAR_ROUTE = re.compile(r"^/api/painted/(\d{1,5})/clear$")
PROPERTY_ROUTE = re.compile(r"^/api/property/(\d{1,5})$")
CONTENT_SECURITY_POLICY = ("default-src 'self'; script-src 'self'; style-src 'self'; img-src 'self' data:; "
	"connect-src 'self'; object-src 'none'; base-uri 'none'; frame-ancestors 'none'; form-action 'none'")

model = None


def pid_path(port):
	return os.path.join(pd.CACHE_DIR, "serve_{}.pid".format(port))


valid_rows = pd.valid_rows
ID_KEY = re.compile(r"[0-9]{1,5}")   # ASCII digits only: str.isdigit() also accepts superscripts


def is_int(value):
	return isinstance(value, int) and not isinstance(value, bool)


def tile_id_ok(tid):
	return is_int(tid) and 0 < tid <= MAX_TILE_ID


def tile_ok(tid):
	return tile_id_ok(tid) and model.art.art(tid) is not None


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
		if not self.host_ok():
			self.send_json({"error": "unexpected Host header"}, 403)
			return
		path = self.path.split("?", 1)[0]
		if path == "/api/health":
			self.send_json({"service": SERVICE_MARKER, "pid": os.getpid()})
			return
		if path in STATIC_ROUTES:
			name, content_type = STATIC_ROUTES[path]
			with open(os.path.join(TOOL_DIR, name), "rb") as handle:
				self.send_body(200, handle.read(), content_type)
			return
		if path == "/api/summary":
			self.send_json(model.summary())
			return
		match = TILE_ROUTE.match(path)
		if match:
			detail = model.tile_detail(int(match.group(1)))
			if detail is None:
				self.send_json({"error": "no art for that tile id"}, 404)
				return
			self.send_json(detail)
			return
		self.send_json({"error": "not found"}, 404)

	def do_POST(self):
		if not self.host_ok() or self.headers.get(WRITE_HEADER) != "1":
			self.send_json({"error": "refused"}, 403)
			return
		body = self.read_body()
		if not isinstance(body, dict):
			self.send_json({"error": "bad body"}, 400)
			return
		path = self.path.split("?", 1)[0]
		if path == "/api/region":
			self.region(body)
			return
		if path == "/api/auto":
			# the object finder's proposals; nothing is written, the editor applies them as unsaved paint
			ids = body.get("ids")
			if ids == "painted":
				with model.lock:
					ids = sorted(model.store["painted"])
			overrides = body.get("overrides") or {}
			if not isinstance(ids, list) or len(ids) > MAX_AUTO_TILES or not all(tile_id_ok(t) for t in ids):
				self.send_json({"error": "ids must be a list of at most {} tile ids, or \"painted\"".format(MAX_AUTO_TILES)}, 400)
				return
			if not isinstance(overrides, dict) or not all(
					ID_KEY.fullmatch(k) and isinstance(v, dict) and entry_ok(v) for k, v in overrides.items()):
				self.send_json({"error": "overrides map tile ids to {rows, shore?, front?}"}, 400)
				return
			ids = [t for t in dict.fromkeys(ids) if tile_ok(t)]
			self.send_json({"tiles": model.auto_tiles(ids, {int(k): v for k, v in overrides.items()})})
			return
		if path == "/api/painted/bulk":
			tiles = body.get("tiles")
			if not isinstance(tiles, list) or not tiles or len(tiles) > MAX_BULK_TILES or not all(
					isinstance(t, dict) and tile_id_ok(t.get("id")) and entry_ok(t) for t in tiles):
				self.send_json({"error": "tiles must be a list of {id, rows, shore?, front?: 32 strings of 8 hex digits}"}, 400)
				return
			unique = {t["id"]: t for t in tiles}
			missing = sorted(t for t in unique if not tile_ok(t))
			if missing:
				self.send_json({"error": "no art for tile ids {}".format(missing)}, 400)
				return
			try:
				model.save_tiles({tid: clean_entry(t) for tid, t in unique.items()})
			except OSError as error:
				self.send_json({"error": "write failed: {}".format(error)}, 500)
				return
			self.send_json({"ok": True, "saved": len(unique)})
			return
		if path == "/api/queue":
			ids = body.get("ids")
			if not isinstance(ids, list) or not all(is_int(t) and t > 0 for t in ids):
				self.send_json({"error": "ids must be positive integers"}, 400)
				return
			missing = [t for t in ids if not tile_ok(t)]
			if missing:
				self.send_json({"error": "no art for tile ids {}".format(missing)}, 400)
				return
			labels = body.get("labels", {})
			if not isinstance(labels, dict) or not all(re.fullmatch(r"[0-9]{1,5}", t) and int(t) in ids
					and isinstance(v, str) and len(v) <= MAX_LABEL_CHARS for t, v in labels.items()):
				self.send_json({"error": "labels must map queued tile ids to short group names"}, 400)
				return
			model.set_queue(list(dict.fromkeys(ids)), {int(t): v for t, v in labels.items()})
			self.send_json(model.summary())
			return
		match = CLEAR_ROUTE.match(path)
		if match:
			model.clear_tile(int(match.group(1)))
			self.send_json({"ok": True})
			return
		match = PAINTED_ROUTE.match(path) or PROPERTY_ROUTE.match(path)
		if match and not tile_ok(int(match.group(1))):
			self.send_json({"error": "no art for that tile id"}, 400)
			return
		match = PAINTED_ROUTE.match(path)
		if match:
			if not entry_ok(body):
				self.send_json({"error": "rows (and shore, front, if given) must be 32 strings of 8 hex digits"}, 400)
				return
			model.save_tiles({int(match.group(1)): clean_entry(body)})
			self.send_json({"ok": True})
			return
		match = PROPERTY_ROUTE.match(path)
		if match:
			key, value = body.get("key"), body.get("value")
			if key not in pd.PROPERTY_KEYS or value not in (True, False, None):
				self.send_json({"error": "key must be collision or no_foam, value true, false or null"}, 400)
				return
			model.set_property(int(match.group(1)), key, value)
			self.send_json({"ok": True})
			return
		self.send_json({"error": "not found"}, 404)

	def region(self, body):
		name, x, y = body.get("map"), body.get("x"), body.get("y")
		radius = body.get("radius", 4)
		overrides = body.get("overrides") or {}
		if not isinstance(name, str) or name not in model.maps or not all(is_int(v) for v in (x, y, radius)):
			self.send_json({"error": "map, x, y and radius are required"}, 400)
			return
		if not isinstance(overrides, dict) or not all(
				ID_KEY.fullmatch(k) and isinstance(v, dict) and entry_ok(v) for k, v in overrides.items()):
			self.send_json({"error": "overrides map tile ids to {rows, shore?, front?}"}, 400)
			return
		tiles, _attrs = model.maps[name]
		if not (0 <= x < tiles.shape[1] and 0 <= y < tiles.shape[0]):
			self.send_json({"error": "outside the map"}, 400)
			return
		radius = max(1, min(MAX_REGION_RADIUS, radius))
		full = body.get("full", True) is not False  # false: only the baked mask (a shader refresh after a stroke)
		self.send_json(model.region(name, x, y, radius, {int(k): v for k, v in overrides.items()}, full))


def entry_ok(entry):
	"""A painting: rows, plus each optional layer as 32 strings of 8 hex digits when given."""
	return valid_rows(entry.get("rows")) and all(entry.get(k) is None or valid_rows(entry.get(k)) for k in pd.LAYER_KEYS)


def clean_entry(entry):
	return dict({"rows": [r.lower() for r in entry["rows"]]},
		**{k: [r.lower() for r in entry[k]] for k in pd.LAYER_KEYS if entry.get(k) is not None})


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
	parser.add_argument("--table")
	parser.add_argument("--hbacli", default=os.environ.get(pd.HBACLI_ENV, pd.HBACLI_DEFAULT))
	parser.add_argument("--queue", default="")
	parser.add_argument("--queue-file")
	parser.add_argument("--stop", action="store_true")
	parser.add_argument("--foreground", action="store_true")
	args = parser.parse_args()
	os.makedirs(pd.CACHE_DIR, exist_ok=True)
	if args.stop:
		stop(args.port)
		return
	model = pd.painter_model(args.hbacli, args.table)
	extra = [int(t) for t in args.queue.split(",") if t.strip()]
	if extra:
		model.set_queue(list(dict.fromkeys(model.store["queue"] + extra)))
	if args.queue_file:
		# {"ids": [...], "labels": {"id": "group"}}: these go to the FRONT of the queue, in their order
		with open(args.queue_file, encoding="utf-8") as handle:
			wanted = json.load(handle)
		ids = [int(t) for t in wanted["ids"]]
		labels = {int(t): str(label) for t, label in wanted.get("labels", {}).items()}
		model.set_queue(list(dict.fromkeys(ids + model.store["queue"])), labels)
	server = http.server.ThreadingHTTPServer((LOCAL_BIND, args.port), painter_handler)
	with open(pid_path(args.port), "w", encoding="ascii") as handle:
		handle.write(str(os.getpid()))
	print("water painter: http://{}:{}/  (table: {})".format(LOCAL_BIND, args.port, model.table_path or "none"), flush=True)
	try:
		server.serve_forever()
	finally:
		if os.path.isfile(pid_path(args.port)):
			os.remove(pid_path(args.port))


if __name__ == "__main__":
	main()
