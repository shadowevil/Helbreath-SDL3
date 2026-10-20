"""Frame namer: a local tool to name the frames of the UI sprite sheets and save data/frames/<group>_<NN>.json.

    python src/tools/frame_namer/serve.py             run in this console (start it as a background task)
    python src/tools/frame_namer/serve.py --stop      stop the recorded server (its PID only)
    python src/tools/frame_namer/serve.py --port N    another port (default 18540)
    python src/tools/frame_namer/serve.py --data-dir D   another archive folder (default stage/client/data)

Loopback only. Sheets are read through hbacli on cached copies. The one write is POST /api/save, which is refused
while the Workbench has the archive open (see hba_frames.workbench_guard) and verifies what it wrote.
"""

import argparse
import hashlib
import json
import os
import signal
import subprocess
import sys
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlsplit

import frame_config as cfg
import hba_frames
import seed
import validate

SERVICE_NAME = "frame_namer"
BIND_ADDRESS = "127.0.0.1"
PID_PATH = os.path.join(cfg.WORK_DIR, "serve.pid")
PAGE_DIR = os.path.dirname(os.path.abspath(__file__))
STATIC = {"/": "index.html", "/app.js": "app.js", "/style.css": "style.css"}
CONTENT_TYPES = {".html": "text/html; charset=utf-8", ".js": "text/javascript; charset=utf-8", ".css": "text/css; charset=utf-8"}
MAX_BODY_BYTES = 4 * 1024 * 1024
DRAFT_KEY_HEX = 16
HTTP_OK = 200
HTTP_BAD_REQUEST = 400
HTTP_FORBIDDEN = 403
HTTP_NOT_FOUND = 404
HTTP_CONFLICT = 409
HTTP_TOO_LARGE = 413
HTTP_UNSUPPORTED_MEDIA = 415
HTTP_INTERNAL_ERROR = 500
CONFLICT_CODES = ("stale", "workbench_open", "confirm_required")
JSON_TYPE = "application/json"
LOOPBACK_HOSTS = ("127.0.0.1", "localhost")


def draft_path(store, archive, sheet):
	"""The draft file for one sheet. The archive must be a real archive name, the sheet a sprites/ path, and the
	resolved file must stay inside DRAFT_DIR (checked for every write and delete)."""
	store.path_of(archive)
	hba_frames.check_sheet(sheet)
	root = os.path.realpath(cfg.DRAFT_DIR)
	key = hashlib.sha1(sheet.encode("utf-8")).hexdigest()[:DRAFT_KEY_HEX]   # "/" and "_" fold together in a file name
	path = os.path.realpath(os.path.join(root, "{}__{}.json".format(archive, key)))
	if os.path.dirname(path) != root:
		raise hba_frames.frame_error("bad_request", "draft path escapes the draft folder")
	return path


class tool_state:
	def __init__(self, data_dir, cache_dir=cfg.CACHE_DIR):
		self.store = hba_frames.archive_store(data_dir, cache_dir)
		self.guard = hba_frames.workbench_guard()
		self.seed_cache = None

	def seeds(self):
		if self.seed_cache is None:
			self.seed_cache = seed.seed_all()
		return self.seed_cache

	def sheet_list(self, archive):
		sheets = self.store.sheet_entries(archive)
		seeded = self.seeds()["sheets"]
		for item in sheets:
			item["seed_count"] = len(seeded.get(item["entry"], {}).get("frames", {}))
			item["has_draft"] = os.path.isfile(draft_path(self.store, archive, item["entry"]))
		return sheets

	def sheet_view(self, archive, sheet):
		meta, _ = self.store.sheet(archive, sheet)
		text, content_hash = self.store.read_manifest(archive, cfg.manifest_entry(sheet))
		saved = json.loads(text) if text else None
		draft = None
		path = draft_path(self.store, archive, sheet)
		if os.path.isfile(path):
			with open(path, "r", encoding="utf-8") as handle:
				draft = json.load(handle)
		return {"archive": archive, "sheet": sheet, "manifest_entry": cfg.manifest_entry(sheet), "meta": meta,
			"saved": saved, "draft": draft, "stamp": self.store.stamp(archive), "manifest_hash": content_hash}

	def save_draft(self, archive, sheet, draft):
		if draft is None:                      # the page has nothing unsaved
			self.clear_draft(archive, sheet)
			return {"ok": True}
		os.makedirs(cfg.DRAFT_DIR, exist_ok=True)
		with open(draft_path(self.store, archive, sheet), "w", encoding="utf-8") as handle:
			json.dump(draft, handle, indent="\t")
		return {"ok": True}

	def clear_draft(self, archive, sheet):
		try:
			os.remove(draft_path(self.store, archive, sheet))
		except FileNotFoundError:
			pass                                # already gone is the goal

	def validate_body(self, body):
		meta, _ = self.store.sheet(body["archive"], body["sheet"])
		return validate.validate(body["manifest"], meta["frame_count"])

	def save(self, body):
		result = hba_frames.save_manifest(self.store, body["archive"], body["sheet"], body["manifest"],
			{"stamp": body.get("stamp"), "manifest_hash": body.get("manifest_hash")}, self.guard,
			bool(body.get("confirm_closed")))
		self.clear_draft(body["archive"], body["sheet"])
		return result


class handler(BaseHTTPRequestHandler):
	state = None

	def log_message(self, fmt, *args):
		print("%s %s" % (self.command, self.path), flush=True)    # a foreground run shows its traffic live

	def send_bytes(self, status, content_type, data):
		self.send_response(status)
		self.send_header("Content-Type", content_type)
		self.send_header("Content-Length", str(len(data)))
		self.send_header("Cache-Control", "no-store")
		self.end_headers()
		self.wfile.write(data)

	def send_json(self, payload, status=HTTP_OK):
		self.send_bytes(status, JSON_TYPE, json.dumps(payload).encode("utf-8"))

	def fail(self, error):
		if isinstance(error, hba_frames.frame_error):
			self.send_json({"error": error.code, "message": error.message, "detail": error.detail},
				HTTP_CONFLICT if error.code in CONFLICT_CODES else HTTP_BAD_REQUEST)
		else:
			self.send_json({"error": "internal", "message": "{}: {}".format(type(error).__name__, error)}, HTTP_INTERNAL_ERROR)

	def request_allowed(self, is_post):
		"""Loopback Host only (DNS rebinding), no foreign Origin (cross-site posts), JSON-only POST bodies."""
		port = self.server.server_address[1]
		allowed = {"{}:{}".format(host, port) for host in LOOPBACK_HOSTS}
		if self.headers.get("Host", "") not in allowed:
			self.send_json({"error": "forbidden_host"}, HTTP_FORBIDDEN)
			return False
		origin = self.headers.get("Origin")
		if origin is not None and origin not in {"http://" + host for host in allowed}:
			self.send_json({"error": "forbidden_origin"}, HTTP_FORBIDDEN)
			return False
		if is_post and not self.headers.get("Content-Type", "").lower().startswith(JSON_TYPE):
			self.send_json({"error": "json_required"}, HTTP_UNSUPPORTED_MEDIA)
			return False
		return True

	def do_GET(self):
		if not self.request_allowed(False):
			return
		parts = urlsplit(self.path)
		query = {k: v[0] for k, v in parse_qs(parts.query).items()}
		try:
			if parts.path in STATIC:
				name = STATIC[parts.path]
				with open(os.path.join(PAGE_DIR, name), "rb") as handle:
					self.send_bytes(HTTP_OK, CONTENT_TYPES[os.path.splitext(name)[1]], handle.read())
			elif parts.path == "/api/health":
				self.send_json({"service": SERVICE_NAME, "pid": os.getpid()})
			elif parts.path == "/api/archives":
				self.send_json({"archives": self.state.store.archives(), "default": cfg.DEFAULT_ARCHIVE,
					"presets": cfg.ORDER_PRESETS})
			elif parts.path == "/api/sheets":
				self.send_json({"sheets": self.state.sheet_list(query["archive"]),
					"stamp": self.state.store.stamp(query["archive"])})
			elif parts.path == "/api/sheet":
				self.send_json(self.state.sheet_view(query["archive"], query["sheet"]))
			elif parts.path == "/api/version":
				self.send_json({"stamp": self.state.store.stamp(query["archive"])})
			elif parts.path == "/api/guard":
				self.send_json(self.state.guard.check(self.state.store.path_of(query["archive"])))
			elif parts.path == "/sheet.png":
				_, png = self.state.store.sheet(query["archive"], query["sheet"])
				self.send_bytes(HTTP_OK, "image/png", png)
			else:
				self.send_json({"error": "not_found"}, HTTP_NOT_FOUND)
		except Exception as error:
			self.fail(error)

	def do_POST(self):
		if not self.request_allowed(True):
			return
		parts = urlsplit(self.path)
		try:
			try:
				length = int(self.headers.get("Content-Length", "0"))
			except ValueError:
				length = -1
			if length < 0:
				self.send_json({"error": "bad_content_length"}, HTTP_BAD_REQUEST)
				return
			if length > MAX_BODY_BYTES:
				self.send_json({"error": "too_large"}, HTTP_TOO_LARGE)
				return
			body = json.loads(self.rfile.read(length) or b"{}")
			if parts.path == "/api/seed":
				self.send_json(seed.seed_for(body["sheet"]))
			elif parts.path == "/api/validate":
				self.send_json(self.state.validate_body(body))
			elif parts.path == "/api/draft":
				self.send_json(self.state.save_draft(body["archive"], body["sheet"], body["draft"]))
			elif parts.path == "/api/save":
				self.send_json(self.state.save(body))
			else:
				self.send_json({"error": "not_found"}, HTTP_NOT_FOUND)
		except Exception as error:
			self.fail(error)


def health_of(port):
	try:
		with urllib.request.urlopen("http://{}:{}/api/health".format(BIND_ADDRESS, port), timeout=2) as response:
			return json.loads(response.read())
	except Exception:
		return None


def stop_server(port):
	"""Stops the recorded PID only, and only when the port answers as this service with that PID."""
	if not os.path.isfile(PID_PATH):
		print("no recorded frame namer server")
		return 0
	with open(PID_PATH, "r", encoding="utf-8") as handle:
		recorded = json.load(handle)
	health = health_of(port)
	if health and health.get("service") == SERVICE_NAME and health.get("pid") == recorded["pid"]:
		subprocess.run(["taskkill", "/PID", str(recorded["pid"]), "/F"], capture_output=True)
		print("stopped pid {}".format(recorded["pid"]))
	else:
		print("recorded pid {} is not answering as {}; nothing stopped".format(recorded["pid"], SERVICE_NAME))
	os.remove(PID_PATH)
	return 0


def main():
	parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
	parser.add_argument("--port", type=int, default=cfg.DEFAULT_PORT)
	parser.add_argument("--data-dir", default=cfg.STAGE_DATA)
	parser.add_argument("--stop", action="store_true")
	args = parser.parse_args()
	if args.stop:
		return stop_server(args.port)
	existing = health_of(args.port)
	if existing:
		print("port {} already answers as {} (pid {}); run --stop first".format(args.port, existing.get("service"), existing.get("pid")))
		return 1
	handler.state = tool_state(args.data_dir)
	server = ThreadingHTTPServer((BIND_ADDRESS, args.port), handler)
	os.makedirs(cfg.WORK_DIR, exist_ok=True)
	with open(PID_PATH, "w", encoding="utf-8") as handle:
		json.dump({"pid": os.getpid(), "port": args.port}, handle)
	print("frame namer on http://{}:{}/  (data dir {})".format(BIND_ADDRESS, args.port, args.data_dir), flush=True)
	signal.signal(signal.SIGINT, lambda *_: sys.exit(0))
	try:
		server.serve_forever()
	finally:
		if os.path.isfile(PID_PATH):
			os.remove(PID_PATH)
	return 0


if __name__ == "__main__":
	sys.exit(main())
