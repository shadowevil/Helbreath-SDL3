"""Archive access for the frame namer: reads through hbacli on cached copies, and the guarded manifest write.

Reads never touch the live archive: each .hba (and its .hbapN sidecars) is copied once per size/mtime stamp and
hbacli reads the copy, so a Workbench save swapping the real file is never blocked by us.

Writes are the only operation on a real archive, and only through `save_manifest`, which refuses unless the
Workbench is shown not to hold the archive (see WorkbenchGuard), takes a backup.ps1 change set, writes with
`hbacli add`, then re-reads the entry and runs `hbacli verify`.
"""

import glob
import hashlib
import json
import os
import shutil
import struct
import subprocess
import threading
import urllib.request
import zlib

import frame_config as cfg
import validate


class frame_error(Exception):
	"""A refusal or failure with a machine code the page can act on."""

	def __init__(self, code, message, detail=None):
		super().__init__(message)
		self.code = code
		self.message = message
		self.detail = detail or {}


def run_hbacli(*arguments):
	exe = os.environ.get(cfg.HBACLI_ENV, cfg.HBACLI_DEFAULT)
	if not os.path.isfile(exe):
		raise frame_error("no_hbacli", "hbacli not found at {} (set {})".format(exe, cfg.HBACLI_ENV))
	result = subprocess.run([exe] + [str(a) for a in arguments], capture_output=True, text=True, encoding="utf-8")
	if result.returncode != 0:
		raise frame_error("hbacli_failed", "hbacli {} failed ({}): {}".format(
			arguments[0], result.returncode, (result.stderr or result.stdout).strip()))
	return result.stdout


def archive_files(path):
	"""The primary plus its spanned sidecars (name.hbapN)."""
	return [path] + sorted(glob.glob(os.path.splitext(path)[0] + ".hbap*"))


def archive_stamp(path):
	"""'size:mtime_ns' per file joined: changes whenever any file of the set is re-saved."""
	parts = []
	for item in archive_files(path):
		info = os.stat(item)
		parts.append("{}:{}".format(info.st_size, info.st_mtime_ns))
	return "|".join(parts)


PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"
PNG_BIT_DEPTH = 8
PNG_COLOR_TYPE_RGBA = 6
PNG_FILTER_NONE = b"\x00"
PNG_CRC_MASK = 0xFFFFFFFF
PNG_IHDR_FORMAT = ">IIBBBBB"      # width, height, bit depth, color type, compression, filter, interlace


def check_sheet(entry):
	"""A sheet path is sprites/<lowercase letters, digits, underscore, slash>: nothing else reaches hbacli."""
	if not isinstance(entry, str) or not cfg.SHEET_PATTERN.match(entry):
		raise frame_error("bad_sheet", "not a sheet path: {!r}".format(entry))
	return entry


def encode_png(width, height, rgba):
	"""Minimal RGBA PNG writer (no third-party imaging library)."""
	stride = width * cfg.BYTES_PER_PIXEL
	rows = b"".join(PNG_FILTER_NONE + rgba[row * stride:(row + 1) * stride] for row in range(height))

	def chunk(kind, data):
		body = kind + data
		return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body) & PNG_CRC_MASK)

	header = struct.pack(PNG_IHDR_FORMAT, width, height, PNG_BIT_DEPTH, PNG_COLOR_TYPE_RGBA, 0, 0, 0)
	return PNG_SIGNATURE + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(rows, cfg.PNG_ZLIB_LEVEL)) + chunk(b"IEND", b"")


class archive_store:
	def __init__(self, data_dir=cfg.STAGE_DATA, cache_dir=cfg.CACHE_DIR):
		self.data_dir = data_dir
		self.copy_dir = os.path.join(cache_dir, "archives")
		os.makedirs(self.copy_dir, exist_ok=True)
		self.lock = threading.Lock()
		self.copies = {}       # name -> (stamp, copy path)
		self.listings = {}     # name -> (stamp, entries)
		self.sheets = {}       # (name, entry, stamp) -> (meta, png bytes)

	def path_of(self, name):
		if os.sep in name or "/" in name or "\\" in name or ":" in name or not name.endswith(".hba"):
			raise frame_error("bad_archive", "not an archive name: " + name)
		path = os.path.join(self.data_dir, name)
		if not os.path.isfile(path):
			raise frame_error("no_archive", "archive not found: " + name)
		return path

	def invalidate(self, name):
		"""Forgets the cached copy so the next read re-copies the archive."""
		with self.lock:
			self.copies.pop(name, None)

	def archives(self):
		return [{"name": os.path.basename(p), "size": os.path.getsize(p)}
			for p in sorted(glob.glob(os.path.join(self.data_dir, "*.hba")))]

	def stamp(self, name):
		return archive_stamp(self.path_of(name))

	def copy_of(self, name):
		source = self.path_of(name)
		stamp = archive_stamp(source)
		cached = self.copies.get(name)
		if cached and cached[0] == stamp:
			return cached[1]
		target = os.path.join(self.copy_dir, name)
		for old in glob.glob(os.path.splitext(target)[0] + ".hba*"):
			os.remove(old)
		for item in archive_files(source):
			shutil.copyfile(item, os.path.join(self.copy_dir, os.path.basename(item)))
		self.copies[name] = (stamp, target)
		self.listings.pop(name, None)
		return target

	def entries(self, name):
		with self.lock:
			copy = self.copy_of(name)
			stamp = self.copies[name][0]
			cached = self.listings.get(name)
			if cached and cached[0] == stamp:
				return cached[1]
			listing = json.loads(run_hbacli("list", copy, "--json"))
			self.listings[name] = (stamp, listing)
			return listing

	def sheet_entries(self, name):
		known = {e["path"] for e in self.entries(name)}
		out = []
		for entry in self.entries(name):
			if entry["type"] != "spritesheet" or not cfg.SHEET_PATTERN.match(entry["path"]):
				continue
			out.append({"entry": entry["path"], "manifest": cfg.manifest_entry(entry["path"]),
				"has_manifest": cfg.manifest_entry(entry["path"]) in known})
		return out

	def manifest_hash(self, name, manifest_path):
		for entry in self.entries(name):
			if entry["path"] == manifest_path:
				return entry["content_hash"]
		return None

	def sheet(self, name, entry):
		"""(meta, png bytes) for one spritesheet entry, cached by archive stamp."""
		check_sheet(entry)
		with self.lock:
			copy = self.copy_of(name)
			stamp = self.copies[name][0]
			key = (name, entry, stamp)
			if key in self.sheets:
				return self.sheets[key]
			meta = json.loads(run_hbacli("inspect", copy, entry, "--json"))["meta"]
			raw_path = os.path.join(self.copy_dir, "sheet_{}.raw".format(os.getpid()))
			run_hbacli("extract", copy, entry, raw_path)
			with open(raw_path, "rb") as handle:
				raw = handle.read()
			os.remove(raw_path)
			width, height = meta["sheet_w"], meta["sheet_h"]
			if len(raw) != width * height * cfg.BYTES_PER_PIXEL:
				raise frame_error("bad_sheet", "{}: {} bytes for a {}x{} RGBA sheet".format(entry, len(raw), width, height))
			result = ({"width": width, "height": height, "frame_count": meta["frame_count"],
				"frames": [{k: f[k] for k in ("x", "y", "w", "h")} for f in meta["frames"]]},
				encode_png(width, height, raw))
			for stale in [k for k in self.sheets if k[0] == name and k[2] != stamp]:
				del self.sheets[stale]
			self.sheets[key] = result
			return result

	def read_manifest(self, name, manifest_path):
		"""(text or None, content_hash or None) of a manifest entry in the archive."""
		content_hash = self.manifest_hash(name, manifest_path)
		if content_hash is None:
			return None, None
		with self.lock:
			copy = self.copy_of(name)
			out_path = os.path.join(self.copy_dir, "manifest_{}.tmp".format(os.getpid()))
			run_hbacli("extract", copy, manifest_path, out_path)
			with open(out_path, "r", encoding="utf-8") as handle:
				text = handle.read()
			os.remove(out_path)
		return text, content_hash


class workbench_guard:
	"""Decides whether the Workbench has an archive open. Read-only: initialize + get_state, nothing else.

	Result states: 'not_open' (Workbench answered and does not list it), 'open' (it lists it), 'unknown' (token file
	unreadable, Workbench not reachable, or an answer we cannot read). Only 'not_open' passes by itself; 'unknown'
	needs the user's explicit confirmation. This class never calls quit, open_archive or close_archive.
	"""

	def __init__(self, settings_path=None, transport=None):
		self.settings_path = settings_path or os.environ.get(cfg.WORKBENCH_SETTINGS_ENV, cfg.WORKBENCH_SETTINGS_DEFAULT)
		self.transport = transport or self.http_transport
		self.endpoint = None
		self.token = None

	def read_settings(self):
		"""True when the settings file gave a port and token; the token is never logged or returned."""
		try:
			with open(self.settings_path, "r", encoding="utf-8-sig") as handle:
				settings = json.load(handle)
			self.endpoint = "http://127.0.0.1:{}/mcp".format(int(settings["IntegrationPort"]))
			self.token = settings["IntegrationToken"]
			return bool(self.token)
		except (OSError, ValueError, KeyError, TypeError):
			return False

	@staticmethod
	def parse_body(text):
		text = text.strip()
		if text.startswith("{"):
			return json.loads(text)
		for line in text.splitlines():             # server-sent-event framing: "data: {...}"
			if line.startswith("data:"):
				return json.loads(line[5:].strip())
		raise ValueError("unreadable response")

	def http_transport(self, body, session):
		headers = {"Authorization": "Bearer " + self.token, "Content-Type": "application/json",
			"Accept": "application/json, text/event-stream"}
		if session:
			headers["Mcp-Session-Id"] = session
		request = urllib.request.Request(self.endpoint, json.dumps(body).encode("utf-8"), headers, method="POST")
		with urllib.request.urlopen(request, timeout=cfg.HTTP_TIMEOUT_SECONDS) as response:
			session_id = response.headers.get("Mcp-Session-Id") or session
			text = response.read().decode("utf-8")
		return (self.parse_body(text) if text.strip() else {}), session_id

	def fetch_state(self):
		initialize = {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {
			"protocolVersion": cfg.MCP_PROTOCOL_VERSION, "capabilities": {},
			"clientInfo": {"name": "frame_namer", "version": "1"}}}
		_, session = self.transport(initialize, None)
		self.transport({"jsonrpc": "2.0", "method": "notifications/initialized"}, session)
		reply, _ = self.transport({"jsonrpc": "2.0", "id": 2, "method": "tools/call",
			"params": {"name": "get_state", "arguments": {}}}, session)
		return json.loads(reply["result"]["content"][0]["text"])

	@staticmethod
	def strings_of(node):
		if isinstance(node, str):
			yield node
		elif isinstance(node, dict):
			for value in node.values():
				yield from workbench_guard.strings_of(value)
		elif isinstance(node, list):
			for value in node:
				yield from workbench_guard.strings_of(value)

	def check(self, archive_path):
		"""{'state': 'not_open'|'open'|'unknown', 'detail': text}."""
		if not self.read_settings():
			return {"state": "unknown", "detail": "the Workbench token file is not readable ({})".format(self.settings_path)}
		try:
			state = self.fetch_state()
			archives = state["archives"]
		except Exception as error:                 # unreachable, refused, or an unreadable answer: never a pass
			return {"state": "unknown", "detail": "the Workbench did not answer get_state ({})".format(type(error).__name__)}
		wanted = os.path.normcase(os.path.abspath(archive_path))
		base = os.path.basename(wanted)
		for text in self.strings_of(archives):
			candidate = os.path.normcase(os.path.abspath(text)) if os.path.isabs(text) else os.path.normcase(text)
			if candidate == wanted or os.path.basename(candidate) == base:
				return {"state": "open", "detail": "the Workbench has {} open".format(os.path.basename(archive_path))}
		return {"state": "not_open", "detail": "the Workbench answered and lists {} open archive(s), not this one".format(len(archives))}


def make_backup(archive_path, label="frame_namer"):
	"""Takes a backup.ps1 change set of the archive set. Raises when the script fails."""
	command = ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", cfg.BACKUP_SCRIPT, "save",
		"-Label", label, "-Files", ",".join(archive_files(archive_path))]
	result = subprocess.run(command, capture_output=True, text=True, encoding="utf-8")
	if result.returncode != 0:
		raise frame_error("backup_failed", "backup.ps1 failed: " + (result.stderr or result.stdout).strip())
	return result.stdout.strip()


save_lock = threading.Lock()      # one save at a time: the stamp check and the write must not interleave


def manifest_text(body):
	return json.dumps(body, indent="\t", ensure_ascii=True) + "\n"


def save_manifest(store, name, sheet, manifest, expected, guard, confirm_closed=False, backup=make_backup):
	"""Serialised by save_lock (stamp check included); see write_manifest."""
	with save_lock:
		return write_manifest(store, name, sheet, manifest, expected, guard, confirm_closed, backup)


def write_manifest(store, name, sheet, manifest, expected, guard, confirm_closed, backup):
	"""Writes one sheet's manifest into the real archive. Returns a result dict or raises frame_error.

	expected = {'stamp': archive stamp, 'manifest_hash': content_hash or None} as the page last saw them.
	Order: validate -> stale check -> Workbench guard -> backup -> hbacli add -> re-read -> hbacli verify.
	"""
	archive_path = store.path_of(name)
	manifest_path = cfg.manifest_entry(sheet)
	meta, _ = store.sheet(name, sheet)
	report = validate.validate(manifest, meta["frame_count"])
	if report["errors"]:
		raise frame_error("invalid", "the manifest has errors", {"errors": report["errors"]})

	if archive_stamp(archive_path) != expected.get("stamp"):
		raise frame_error("stale", "the archive changed since the page loaded it; the page will patch and you can save again")
	if store.manifest_hash(name, manifest_path) != expected.get("manifest_hash"):
		raise frame_error("stale", "this manifest changed in the archive since the page loaded it")

	verdict = guard.check(archive_path)
	if verdict["state"] == "open":
		raise frame_error("workbench_open", verdict["detail"] + "; close it in the Workbench first (it stays running)", verdict)
	if verdict["state"] == "unknown" and not confirm_closed:
		raise frame_error("confirm_required",
			"{}. Confirm: the Workbench does not have {} open.".format(verdict["detail"], name), verdict)

	body = validate.normalize(manifest, sheet)
	text = manifest_text(body)
	os.makedirs(cfg.OUT_DIR, exist_ok=True)
	out_path = os.path.join(cfg.OUT_DIR, manifest_path.replace("/", "_"))
	check_path = out_path + ".check"
	try:
		with open(out_path, "w", encoding="utf-8", newline="\n") as handle:
			handle.write(text)
		backup_note = backup(archive_path) if backup else "skipped"
		try:
			run_hbacli("add", archive_path, manifest_path, out_path, "--type", "data")
			run_hbacli("extract", archive_path, manifest_path, check_path)
			with open(check_path, "rb") as handle:
				written = handle.read()
			if written != text.encode("utf-8"):
				raise frame_error("verify_failed", "the entry re-read from {} does not match what was written".format(name))
			run_hbacli("verify", archive_path)
		except Exception as error:                  # any failure after the write names the backup set
			store.invalidate(name)
			code = error.code if isinstance(error, frame_error) else "write_failed"
			message = error.message if isinstance(error, frame_error) else "{}: {}".format(type(error).__name__, error)
			raise frame_error(code, "{} - restore from backup set: {}".format(message, backup_note),
				{"backup": backup_note}) from error
	finally:
		for leftover in (out_path, check_path):
			if os.path.isfile(leftover):
				os.remove(leftover)
	store.invalidate(name)                          # the archive changed: the next read re-copies
	new_hash = hashlib.md5(text.encode("utf-8")).hexdigest()
	return {"saved": manifest_path, "stamp": archive_stamp(archive_path), "bytes": len(text),
		"manifest_hash": store.manifest_hash(name, manifest_path), "md5": new_hash, "backup": backup_note,
		"guard": verdict["detail"], "warnings": report["warnings"]}
