"""Run the Helbreath Forge (Items | Shops | Recipes | Affix Store tabs) locally, with no claude.ai.

The pages expect window.claude.use("db"). This server serves a page folder, injects a shim that provides that
database, and backs it with one JSON file per document: <data-dir>/<collection>/<doc_id>.json.

	python -u src/tools/item_editor/local_forge.py               (all tabs, http://127.0.0.1:18520/)
	python src/tools/item_editor/local_forge.py --forge item     (old single forge, :18520)
	python src/tools/item_editor/local_forge.py --forge shop     (old single forge, :18521)
	python src/tools/item_editor/local_forge.py --forge item --seed-from-game [--reseed] [--seed-only]

Bound to 127.0.0.1 only. Pages live in working/forge/<forge>_forge/; data in working/forge/data/<forge>/ by default.
Shop Forge needs no seed command: its own "Import the live shops" button loads seed_shops.json.
Item art is read live from stage/client/data/items.hba (export_icons.build, cached by the archive mtime and size)
and served as icons.json / icons.png from every page folder; the pre-exported files are the fallback.
API (same server): GET/PUT/PATCH/DELETE /api/<collection>/<doc_id>, GET /api/<collection> (list),
GET /api/<collection>/_events (server-sent events; a full snapshot on connect and after every change).
"""

import argparse
import hashlib
import json
import os
import re
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlsplit

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
FORGE_ROOT = os.path.join(REPO, "working", "forge")
LOOPBACK = "127.0.0.1"
DEFAULT_PORTS = {"all": 18520, "item": 18520, "shop": 18521}
COLLECTIONS = {"item": "items", "shop": "shops", "recipe": "recipes", "affix": "affix_stores", "affix_catalog": "affix_catalog"}
COLLECTION_GROUPS = {"affix_catalog": "affix"}  # data folder group when it differs from the COLLECTIONS key
TAB_FOLDERS = {"items": "item_forge", "shops": "shop_forge", "recipes": "recipe_forge", "affixes": "affix_forge"}
AFFIX_ID_WIDTH = 4
CATALOG_DOC = "all"
SHELL_FOLDER = "helbreath_forge"
ITEMS_HBA = os.path.join(REPO, "stage", "client", "data", "items.hba")
RECIPE_SEED_SQL = os.path.join(REPO, "stage", "server", "db", "world", "data", "0118_cooking_recipes.sql")
RECIPE_ID_WIDTH = 4
ICON_FILES = ("icons.json", "icons.png")
ID_PATTERN = re.compile(r"^[A-Za-z0-9_-]{1,64}$")
HEARTBEAT_SECONDS = 15
REPLACE_ATTEMPTS = 20
REPLACE_RETRY_SECONDS = 0.05
JSON_CONTENT_TYPE = "application/json"
KEPT_ON_RESEED = ("notes", "proposals", "status")
MAX_BODY_BYTES = 8 * 1024 * 1024
ITEM_ID_WIDTH = 4
SEED_STATUS = "completed"
NAME_LOCALE = "enUS"
CONTENT_TYPES = {".html": "text/html; charset=utf-8", ".json": "application/json; charset=utf-8",
	".png": "image/png", ".js": "text/javascript; charset=utf-8", ".css": "text/css; charset=utf-8"}

SHIM = r"""<script>
(function () {
	"use strict";
	function fail(code, message) { const e = new Error(message || code); e.code = code; return e; }
	async function call(method, path, body) {
		let res;
		try {
			res = await fetch(path, { method: method, headers: { "Content-Type": "application/json" },
				body: body === undefined ? undefined : JSON.stringify(body) });
		} catch (e) { throw fail("unavailable", String(e)); }
		if (res.status === 404 && method === "GET") return null;
		if (!res.ok) {
			let info = {};
			try { info = await res.json(); } catch (e) { info = {}; }
			throw fail(info.code || (res.status === 400 ? "invalid_argument" : "internal"), info.message || ("HTTP " + res.status));
		}
		return res.status === 204 ? null : res.json();
	}
	function snapshotOf(list) {
		const docs = list.map((r) => ({ id: r.id, exists: true, version: r.version, data: () => JSON.parse(JSON.stringify(r.data)) }));
		return { docs: docs, size: docs.length, empty: docs.length === 0, forEach: (fn) => docs.forEach(fn) };
	}
	function docRef(name, id) {
		id = String(id);
		const base = "/api/" + encodeURIComponent(name) + "/" + encodeURIComponent(id);
		return {
			id: id,
			set: (body) => call("PUT", base, body).then(() => undefined),
			update: (fields) => call("PATCH", base, fields).then(() => undefined),
			delete: () => call("DELETE", base).then(() => undefined),
			get: async () => {
				const r = await call("GET", base);
				return { id: id, exists: !!r, version: r ? r.version : 0, data: () => (r ? r.data : undefined) };
			}
		};
	}
	function collection(name) {
		return {
			doc: (id) => docRef(name, id),
			add: async (body) => { const r = await call("POST", "/api/" + encodeURIComponent(name), body); return docRef(name, r.id); },
			get: async () => snapshotOf(await call("GET", "/api/" + encodeURIComponent(name))),
			onSnapshot: (onNext, onError) => {
				const source = new EventSource("/api/" + encodeURIComponent(name) + "/_events");
				source.onmessage = (event) => { try { onNext(snapshotOf(JSON.parse(event.data))); } catch (e) { console.error(e); } };
				source.onerror = () => {
					if (source.readyState === EventSource.CLOSED && onError) { onError(fail("unavailable", "event stream closed")); }
				};
				return () => source.close();
			}
		};
	}
	// Live update (shell <-> page): the shell hands a page its saved view back after a soft reload.
	window.forgeLive = Object.assign(window.forgeLive || {}, {
		take: () => {
			try {
				const key = "forge-view:" + location.pathname;
				const raw = sessionStorage.getItem(key);
				sessionStorage.removeItem(key);
				return raw ? JSON.parse(raw) : null;
			} catch (e) { return null; }
		}
	});
	const db = { collection: collection };
	window.claude = Object.assign(window.claude || {}, {
		use: async (capability) => {
			if (capability === "db") return db;
			throw fail("unsupported", "local forge only provides db, not " + capability);
		}
	});
})();
</script>
"""


class Store:
	"""One JSON file per document, atomic writes, a change counter that wakes the event streams."""

	def __init__(self, root, folders=None):
		self.root = root
		self.folders = folders or {}
		self.condition = threading.Condition()
		self.write_lock = threading.RLock()
		self.serial = 0
		self.reported = set()

	def folder(self, collection):
		return self.folders.get(collection) or os.path.join(self.root, collection)

	def path(self, collection, doc_id):
		if not ID_PATTERN.match(collection) or not ID_PATTERN.match(doc_id):
			raise ValueError("bad id")
		return os.path.join(self.folder(collection), doc_id + ".json")

	def read(self, collection, doc_id):
		path = self.path(collection, doc_id)
		if not os.path.isfile(path):
			return None
		for attempt in range(REPLACE_ATTEMPTS):
			try:
				with open(path, encoding="utf-8") as handle:
					return {"id": doc_id, "version": os.stat(path).st_mtime_ns, "data": json.load(handle)}
			except PermissionError:
				if attempt == REPLACE_ATTEMPTS - 1:
					raise
				time.sleep(REPLACE_RETRY_SECONDS)

	def list(self, collection):
		if not ID_PATTERN.match(collection):
			raise ValueError("bad id")
		folder = self.folder(collection)
		if not os.path.isdir(folder):
			return []
		rows = []
		for name in sorted(os.listdir(folder)):
			if not name.endswith(".json"):
				continue
			try:
				row = self.read(collection, name[:-5])
			except (OSError, ValueError) as error:
				if name not in self.reported:
					self.reported.add(name)
					print("skipping unreadable document %s/%s: %s" % (collection, name, error))
				continue
			if row is not None:
				rows.append(row)
		return rows

	def write(self, collection, doc_id, body):
		with self.write_lock:
			self.write_locked(collection, doc_id, body)
		self.changed()

	def write_locked(self, collection, doc_id, body):
		path = self.path(collection, doc_id)
		os.makedirs(os.path.dirname(path), exist_ok=True)
		handle, temp = tempfile.mkstemp(dir=os.path.dirname(path), suffix=".tmp")
		try:
			with os.fdopen(handle, "w", encoding="utf-8", newline="\n") as out:
				json.dump(body, out, indent="\t", ensure_ascii=True, sort_keys=False)
			for attempt in range(REPLACE_ATTEMPTS):
				try:
					os.replace(temp, path)
					break
				except PermissionError:
					if attempt == REPLACE_ATTEMPTS - 1:
						raise
					time.sleep(REPLACE_RETRY_SECONDS)
		finally:
			if os.path.exists(temp):
				try:
					os.remove(temp)
				except OSError:
					pass

	def update(self, collection, doc_id, fields):
		with self.write_lock:
			row = self.read(collection, doc_id)
			if row is not None and not isinstance(row["data"], dict):
				raise ValueError("the existing document is not a JSON object")
			merged = dict(row["data"]) if row else {}
			merged.update(fields)
			self.write(collection, doc_id, merged)

	def delete(self, collection, doc_id):
		path = self.path(collection, doc_id)
		with self.write_lock:
			if os.path.isfile(path):
				os.remove(path)
		self.changed()

	def changed(self):
		with self.condition:
			self.serial += 1
			self.condition.notify_all()


class LiveIcons:
	"""icons.json / icons.png built from items.hba on demand; rebuilt only when the archive mtime or size changes."""

	def __init__(self):
		self.lock = threading.Lock()
		self.stamp = None
		self.files = None
		self.error = None
		self.build_seconds = None

	def current(self):
		"""Returns {name: bytes}, or None when the archive cannot be read (callers fall back to the exported files)."""
		try:
			info = os.stat(ITEMS_HBA)
		except OSError:
			return None
		stamp = (info.st_mtime_ns, info.st_size)
		with self.lock:
			if stamp != self.stamp:
				self.rebuild(stamp)
			return self.files

	def rebuild(self, stamp):
		started = time.time()
		try:
			sys.path.insert(0, os.path.join(REPO, "src", "tools", "item_editor"))
			import io
			import export_icons
			image, index, placed, missing, _ = export_icons.build()
			buffer = io.BytesIO()
			image.save(buffer, format="PNG")
			self.files = {"icons.json": json.dumps(index, separators=(",", ":")).encode("utf-8"), "icons.png": buffer.getvalue()}
			self.error = None
			self.build_seconds = time.time() - started
			print("live icons: %d displays (%d placed) from items.hba in %.1f s" % (len(index), placed, self.build_seconds))
		except Exception as error:  # the archive or hbacli may be unavailable; the exported files then serve
			self.files = None
			self.error = str(error)
			print("live icons unavailable (%s); serving the exported files" % error)
		self.stamp = stamp
		sys.stdout.flush()


VERSION_ROUTE = "_version"
version_lock = threading.Lock()
last_data_stamp = [None]


def folder_stamp(folder, recursive=True):
	"""A short hash of (name, mtime, size) for every file under a folder: cheap, no file is read."""
	digest = hashlib.md5()
	for base, _, names in os.walk(folder):
		for name in sorted(names):
			try:
				info = os.stat(os.path.join(base, name))
			except OSError:
				continue
			digest.update("{}|{}|{};".format(name, info.st_mtime_ns, info.st_size).encode("utf-8"))
		if not recursive:
			break
	return digest.hexdigest()[:12]


def live_version(store, routes, hba_path):
	"""What the shell polls: page-code stamps, the data stamp and the icon archive stamp. A data change made on disk
	(not through the API) wakes the event streams, so every open list updates in place."""
	own = os.stat(os.path.abspath(__file__))
	extra = "{}{}".format(own.st_mtime_ns, own.st_size)
	pages = {(prefix or "shell"): folder_stamp(folder) + extra[-4:] for prefix, folder in routes.items()}
	data = hashlib.md5("".join(folder_stamp(store.folder(name)) for name in sorted(COLLECTIONS.values())).encode("ascii")).hexdigest()[:12]
	try:
		info = os.stat(hba_path)
		icons = "{}-{}".format(info.st_mtime_ns, info.st_size)
	except OSError:
		icons = "none"
	with version_lock:
		moved = last_data_stamp[0] is not None and last_data_stamp[0] != data
		last_data_stamp[0] = data
	if moved:
		store.changed()
	return {"pages": pages, "data": data, "icons": icons}


def make_handler(store, routes, port, icons):
	hosts = {"127.0.0.1:%d" % port, "localhost:%d" % port}
	origins = {"http://" + host for host in hosts}

	class Handler(BaseHTTPRequestHandler):
		protocol_version = "HTTP/1.1"
		server_version = "local_forge"

		def log_message(self, fmt, *args):
			pass

		def send_bytes(self, status, data, content_type, close=False):
			self.send_response(status)
			if close:
				self.send_header("Connection", "close")
			self.send_header("Content-Type", content_type)
			self.send_header("Content-Length", str(len(data)))
			self.send_header("Cache-Control", "no-store")
			self.end_headers()
			self.wfile.write(data)

		def send_json(self, status, payload, close=False):
			self.send_bytes(status, json.dumps(payload).encode("utf-8"), CONTENT_TYPES[".json"], close)

		def fail(self, status, code, message):
			self.close_connection = True  # a body may be unread; never reuse the connection
			self.send_json(status, {"code": code, "message": message}, True)

		def read_body(self):
			text = self.headers.get("Content-Length") or "0"
			if not text.isdigit() or int(text) > MAX_BODY_BYTES:
				self.close_connection = True
				raise ValueError("bad or oversized Content-Length")
			return json.loads(self.rfile.read(int(text)).decode("utf-8") or "null")

		def allowed(self, method, is_api):
			if self.headers.get("Host") not in hosts:
				self.fail(403, "forbidden", "unexpected Host")
				return False
			if is_api and self.headers.get("Origin") not in (None, *origins):
				self.fail(403, "forbidden", "cross-origin request")
				return False
			if method in ("POST", "PUT", "PATCH") and not (self.headers.get("Content-Type") or "").lower().startswith(JSON_CONTENT_TYPE):
				self.fail(415, "invalid_argument", "writes must be application/json")
				return False
			return True

		def dispatch(self, method):
			parts = [part for part in urlsplit(self.path).path.split("/") if part]
			is_api = bool(parts) and parts[0] == "api"
			if not self.allowed(method, is_api):
				return
			if parts == [VERSION_ROUTE] and method == "GET":
				self.send_json(200, live_version(store, routes, ITEMS_HBA))
				return
			if is_api:
				self.api(method, parts[1:])
			elif method == "GET":
				prefix = parts[0] if parts and parts[0] in routes else ""
				if prefix and len(parts) == 1 and not urlsplit(self.path).path.endswith("/"):
					self.send_response(301)
					self.send_header("Location", "/" + prefix + "/")
					self.send_header("Content-Length", "0")
					self.end_headers()
					return
				self.serve_static(routes[prefix], parts[1:] if prefix else parts)
			else:
				self.fail(404, "not_found", "no such route")

		def do_GET(self):
			self.dispatch("GET")

		def do_PUT(self):
			self.dispatch("PUT")

		def do_PATCH(self):
			self.dispatch("PATCH")

		def do_POST(self):
			self.dispatch("POST")

		def do_DELETE(self):
			self.dispatch("DELETE")

		def api(self, method, parts):
			try:
				if len(parts) == 1 and method == "GET":
					self.send_json(200, store.list(parts[0]))
				elif len(parts) == 1 and method == "POST":
					body = self.read_body()
					if not isinstance(body, dict):
						self.fail(400, "invalid_argument", "a document must be a JSON object")
						return
					doc_id = "doc_%d" % time.time_ns()
					store.write(parts[0], doc_id, body)
					self.send_json(200, {"id": doc_id})
				elif len(parts) == 2 and parts[1] == "_events" and method == "GET":
					self.stream(parts[0])
				elif len(parts) == 2 and method == "GET":
					row = store.read(parts[0], parts[1])
					if row is None:
						self.fail(404, "not_found", "no such document")
					else:
						self.send_json(200, row)
				elif len(parts) == 2 and method == "PUT":
					body = self.read_body()
					if not isinstance(body, dict):
						self.fail(400, "invalid_argument", "a document must be a JSON object")
						return
					store.write(parts[0], parts[1], body)
					self.send_json(200, {"id": parts[1]})
				elif len(parts) == 2 and method == "PATCH":
					fields = self.read_body()
					if not isinstance(fields, dict):
						self.fail(400, "invalid_argument", "update fields must be a JSON object")
						return
					store.update(parts[0], parts[1], fields)
					self.send_json(200, {"id": parts[1]})
				elif len(parts) == 2 and method == "DELETE":
					store.delete(parts[0], parts[1])
					self.send_json(200, {"id": parts[1]})
				else:
					self.fail(404, "not_found", "no such route")
			except ValueError as error:
				self.fail(400, "invalid_argument", str(error))
			except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError):
				pass
			except OSError as error:
				self.fail(500, "internal", str(error))

		def stream(self, collection):
			if not ID_PATTERN.match(collection):
				self.fail(400, "invalid_argument", "bad id")
				return
			self.send_response(200)
			self.send_header("Content-Type", "text/event-stream")
			self.send_header("Cache-Control", "no-store")
			self.send_header("Connection", "close")
			self.end_headers()
			self.close_connection = True
			seen = -1
			try:
				while True:
					with store.condition:
						if store.serial == seen:
							store.condition.wait(HEARTBEAT_SECONDS)
						current = store.serial
					if current != seen:
						seen = current
						self.wfile.write(("data: " + json.dumps(store.list(collection)) + "\n\n").encode("utf-8"))
					else:
						self.wfile.write(b": keepalive\n\n")
					self.wfile.flush()
			except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError, OSError):
				pass

		def serve_static(self, page_dir, parts):
			name = "/".join(parts) or "index.html"
			if name in ICON_FILES:
				live = icons.current()
				if live is not None:
					self.send_bytes(200, live[name], CONTENT_TYPES[os.path.splitext(name)[1]])
					return
			target = os.path.abspath(os.path.join(page_dir, *name.split("/")))
			try:
				inside = os.path.commonpath([target, page_dir]) == page_dir
			except ValueError:
				inside = False
			if not inside or not os.path.isfile(target):
				self.fail(404, "not_found", "no such file")
				return
			with open(target, "rb") as handle:
				data = handle.read()
			extension = os.path.splitext(target)[1].lower()
			if extension == ".html":
				text = data.decode("utf-8")
				head = re.search(r"</head\s*>", text, re.IGNORECASE)
				doctype = re.match(r"\s*<!doctype[^>]*>", text, re.IGNORECASE)
				at = head.start() if head else (doctype.end() if doctype else 0)
				text = text[:at] + SHIM + text[at:]
				data = text.encode("utf-8")
			self.send_bytes(200, data, CONTENT_TYPES.get(extension, "application/octet-stream"))

	return Handler


def seed_items(store, reseed):
	"""One item document per hb_world item, in the shape the Item Forge writes; returns the document count."""
	sys.path.insert(0, os.path.join(REPO, "src", "tools", "item_editor"))
	import forge_drift  # reuses the column lists and the MySQL access

	existing = {row["id"]: row["data"] for row in store.list(COLLECTIONS["item"])}
	if existing and not reseed:
		print("items store already holds %d documents; leaving it (use --reseed to rebuild)" % len(existing))
		return None
	connection = forge_drift.player_db.db_connection()
	items, names, effects = forge_drift.load_game(connection)
	ammo = {int(row[0]): int(row[1]) for row in connection.query("SELECT id, ammo_sub_type FROM items", forge_drift.WORLD_SCHEMA)}
	for item_id in sorted(items):
		record = items[item_id]
		doc = {"id": item_id, "name": names.get("item.%s.name" % record["item_name"], record["item_name"]), "notes": ""}
		for column in forge_drift.COLUMNS:
			value = forge_drift.as_int(record[column])
			doc[column] = bool(value) if column == "is_equippable" else value
		doc["ammo_type"] = ammo.get(item_id, 0)
		doc["effects"] = []
		for slot in forge_drift.EFFECT_SLOTS:
			effect_id = forge_drift.as_int(record[slot])
			if effect_id and effect_id in effects:
				effect = effects[effect_id]
				used = forge_drift.LEGACY_NAMED_BY_KIND.get(effect["kind"], ())
				doc["effects"].append({field: effect[column] for field, column in forge_drift.EFFECT_FIELDS
					if (column not in forge_drift.NAMED_EFFECT_COLUMNS or column in used or effect[column])
					and effect[column] != forge_drift.EFFECT_DECIMAL_COLUMNS.get(column, object())})
		doc["proposals"] = []
		doc["status"] = SEED_STATUS
		doc_id = str(item_id).zfill(ITEM_ID_WIDTH)
		for field in KEPT_ON_RESEED:
			if field in existing.get(doc_id, {}):
				doc[field] = existing[doc_id][field]
		store.write(COLLECTIONS["item"], doc_id, doc)
	return len(items)


def seed_recipes(store):
	"""One recipe doc per row of the 0118 migration, status completed; skipped when the store already has recipes."""
	collection = COLLECTIONS["recipe"]
	if store.list(collection):
		print("recipes store already holds documents; leaving it")
		return None
	with open(RECIPE_SEED_SQL, encoding="utf-8") as handle:
		text = handle.read()

	def block(table):
		return re.search(r"INSERT INTO `%s`[^;]*?VALUES(.*?)\s+AS new" % table, text, re.S).group(1)

	recipes = {}
	fields = ("id", "internal_name", "profession_id", "required_skill", "station_type", "cook_ms", "skill_gain_percent")
	for row in re.findall(r"\(([^()]*)\)", block("recipes")):
		cells = [cell.strip().strip("'") for cell in row.split(",")]
		doc = dict(zip(fields, [int(cell) if cell.isdigit() else cell for cell in cells]))
		doc.update(inputs=[], outputs=[], status=SEED_STATUS)
		recipes[doc["id"]] = doc
	for table, key in (("recipe_inputs", "inputs"), ("recipe_outputs", "outputs")):
		for recipe_id, item_id, qty in re.findall(r"\((\d+),\s*(\d+),\s*(\d+)\)", block(table)):
			recipes[int(recipe_id)][key].append({"item_id": int(item_id), "qty": int(qty)})
	for recipe_id, doc in sorted(recipes.items()):
		store.write(collection, str(recipe_id).zfill(RECIPE_ID_WIDTH), doc)
	return len(recipes)


def seed_affix_stores(store, reseed):
	"""One affix-store doc per hb_world affix_stores row (entries, items using it), plus the affix catalog the Add picker
	uses (always refreshed). A non-empty store is left alone unless reseed; on reseed the edited roll chances, wanted
	values, user-added entries, removals, notes and status are kept, and the live columns are refreshed. Reads only."""
	sys.path.insert(0, os.path.join(REPO, "src", "tools", "item_editor"))
	import forge_drift

	connection = forge_drift.player_db.db_connection()
	schema = forge_drift.WORLD_SCHEMA
	catalog = []
	by_affix = {}
	for row in connection.query("SELECT a.id, a.internal_name, a.attribute_id, t.internal_name, t.affix_kind, a.version, "
			"a.price_multiplier_pct FROM affixes a JOIN affix_attributes t ON t.id = a.attribute_id ORDER BY a.id", schema):
		entry = {"affix_id": int(row[0]), "internal_name": row[1], "attribute_id": int(row[2]), "attribute": row[3],
			"affix_kind": int(row[4]), "version": int(row[5]), "price_multiplier_pct": int(row[6])}
		catalog.append(entry)
		by_affix[entry["affix_id"]] = entry
	store.write(COLLECTIONS["affix_catalog"], CATALOG_DOC, {"affixes": catalog})

	collection = COLLECTIONS["affix"]
	existing = {row["id"]: row["data"] for row in store.list(collection)}
	if existing and not reseed:
		print("affix store already holds %d documents; leaving it (use --reseed to rebuild)" % len(existing))
		return None
	names = {key: text for key, text in connection.query(
		"SELECT `key`, `text` FROM localization WHERE locale = '%s' AND `key` LIKE 'item.%%.name'" % NAME_LOCALE, schema)}
	live_entries = {}
	for store_id, affix_id, chance in connection.query("SELECT store_id, affix_id, roll_chance FROM affix_store_entries ORDER BY store_id, affix_id", schema):
		live_entries.setdefault(int(store_id), {})[int(affix_id)] = round(float(chance), 4)
	users = {}
	for item_id, item_name, store_id in connection.query("SELECT id, item_name, affix_store_id FROM items WHERE affix_store_id IS NOT NULL AND affix_store_id <> 0 ORDER BY id", schema):
		users.setdefault(int(store_id), []).append({"id": int(item_id), "item_name": item_name,
			"name": names.get("item.%s.name" % item_name, item_name)})
	count = 0
	for store_id, internal_name in connection.query("SELECT id, internal_name FROM affix_stores ORDER BY id", schema):
		store_id = int(store_id)
		doc_id = str(store_id).zfill(AFFIX_ID_WIDTH)
		previous = existing.get(doc_id, {})
		old = {entry["affix_id"]: entry for entry in previous.get("entries", [])}
		removed_ids = {entry["affix_id"] for entry in previous.get("removed", [])}
		live = live_entries.get(store_id, {})
		doc = {"id": store_id, "internal_name": internal_name, "entries": [], "removed": [], "items": users.get(store_id, []),
			"notes": "", "status": SEED_STATUS}
		for affix_id, chance in sorted(live.items()):
			entry = dict(by_affix[affix_id], live_roll_chance=chance, roll_chance=chance, wanted=None)
			if affix_id in removed_ids:
				doc["removed"].append(entry)
				continue
			if affix_id in old:
				kept = old[affix_id]
				# only a user edit survives; an untouched entry follows the new live value
				if kept.get("roll_chance", chance) != kept.get("live_roll_chance", chance):
					entry["roll_chance"] = kept["roll_chance"]
				entry["wanted"] = kept.get("wanted")
			doc["entries"].append(entry)
		for affix_id, entry in sorted(old.items()):
			if affix_id not in live and entry.get("live_roll_chance") is None and affix_id in by_affix:  # user-added
				doc["entries"].append(dict(entry, **{key: by_affix[affix_id][key] for key in ("internal_name", "attribute_id", "attribute", "version", "price_multiplier_pct")}))
		for field in KEPT_ON_RESEED:
			if field in previous:
				doc[field] = previous[field]
		store.write(collection, doc_id, doc)
		count += 1
	return count


def warn_on_schema_drift():
	"""Print any Forge lookup-table drift (forge_schema_check.py) at startup; a warning only, it never blocks."""
	try:
		import forge_schema_check
		findings, unverified, _ = forge_schema_check.run_checks()
		for line in findings:
			print("WARNING forge lookup drift: " + line)
		for line in unverified:
			print("WARNING forge lookup check unverified: " + line)
		sys.stdout.flush()
	except Exception as error:  # the check is advisory
		print("forge lookup check could not run: %s" % error)


def main():
	parser = argparse.ArgumentParser(description="Run an exported Forge page locally.")
	parser.add_argument("--forge", choices=["all", "item", "shop"], default="all", help="all = the tabbed Helbreath Forge (default)")
	parser.add_argument("--port", type=int)
	parser.add_argument("--data-dir")
	parser.add_argument("--foreground", action="store_true", help="accepted for symmetry; the server always runs in the foreground")
	parser.add_argument("--seed-from-game", action="store_true", help="item forge: build one document per hb_world item")
	parser.add_argument("--reseed", action="store_true", help="allow --seed-from-game to rebuild a non-empty store; notes, proposals and status are kept, and documents for items no longer in the game are left in place")
	parser.add_argument("--seed-recipes", action="store_true", help="build the recipe documents from 0118_cooking_recipes.sql when the recipe store is empty")
	parser.add_argument("--seed-affix-stores", action="store_true", help="build the Affix Store documents from hb_world (read only); also runs at startup when that store is empty. --reseed keeps edits")
	parser.add_argument("--seed-only", action="store_true", help="seed and exit without serving")
	args = parser.parse_args()

	icons = LiveIcons()
	if args.forge == "all":
		base = os.path.abspath(args.data_dir or os.path.join(FORGE_ROOT, "data"))
		routes = {"": os.path.join(FORGE_ROOT, SHELL_FOLDER)}
		routes.update({tab: os.path.join(FORGE_ROOT, folder) for tab, folder in TAB_FOLDERS.items()})
		store = Store(base, {name: os.path.join(base, COLLECTION_GROUPS.get(forge, forge), name) for forge, name in COLLECTIONS.items()})
		data_dir = base
	else:
		data_dir = os.path.abspath(args.data_dir or os.path.join(FORGE_ROOT, "data", args.forge))
		routes = {"": os.path.join(FORGE_ROOT, args.forge + "_forge")}
		store = Store(data_dir)
	routes = {prefix: os.path.abspath(folder) for prefix, folder in routes.items()}
	port = args.port or DEFAULT_PORTS[args.forge]
	for folder in routes.values():
		if not os.path.isfile(os.path.join(folder, "index.html")):
			print("no exported page at " + folder)
			return 2

	if args.seed_recipes:
		count = seed_recipes(store)
		if count is not None:
			print("seeded %d recipe documents" % count)
		if args.seed_only and not args.seed_from_game and not args.seed_affix_stores:
			return 0
	if args.seed_affix_stores or (args.forge == "all" and not store.list(COLLECTIONS["affix"])):
		try:
			count = seed_affix_stores(store, args.reseed)
			if count is not None:
				print("seeded %d affix store documents into %s" % (count, store.folder(COLLECTIONS["affix"])))
		except Exception as error:  # the game database may be down; the tab then shows an empty list
			print("affix store seed failed: %s" % error)
			if args.seed_affix_stores:
				return 2
		if args.seed_only and not args.seed_from_game:
			return 0
	if args.seed_from_game:
		if args.forge == "shop":
			print("--seed-from-game applies to the item data; the shop forge imports from its own button")
			return 2
		count = seed_items(store, args.reseed)
		if count is not None:
			print("seeded %d item documents into %s" % (count, store.folder(COLLECTIONS["item"])))
		if args.seed_only:
			return 0

	threading.Thread(target=warn_on_schema_drift, daemon=True).start()
	server = ThreadingHTTPServer((LOOPBACK, port), make_handler(store, routes, port, icons))
	server.daemon_threads = True
	threading.Thread(target=icons.current, daemon=True).start()  # warm the icon cache
	print("%s forge: http://%s:%d/   data: %s   (Ctrl+C to stop)" % (args.forge, LOOPBACK, port, data_dir))
	sys.stdout.flush()
	try:
		server.serve_forever()
	except KeyboardInterrupt:
		pass
	return 0


if __name__ == "__main__":
	sys.exit(main())
