"""Read-only access to the client .hba archives through hba-lib's hbacli, on cached COPIES.

Same approach as src/tools/item_editor/export_icons.py: list/inspect --json, extract raw RGBA8 into numpy.
The staged archives are never opened in place and never written.
"""

import json
import os
import shutil
import subprocess
import threading

import numpy as np

import npc_config as cfg


def strip_line_comments(text):
	"""The JSON text without // line comments (the shipped data files carry them); string contents are left alone."""
	out = []
	in_string = False
	index = 0
	while index < len(text):
		char = text[index]
		if in_string:
			out.append(char)
			if char == "\\":
				out.append(text[index + 1])
				index += 1
			elif char == '"':
				in_string = False
		elif char == '"':
			in_string = True
			out.append(char)
		elif text.startswith("//", index):
			while index < len(text) and text[index] != "\n":
				index += 1
			continue
		else:
			out.append(char)
		index += 1
	return "".join(out)


class sheet_data:
	"""One spritesheet: RGBA pixels plus its frame table (x, y, w, h, pivot_x, pivot_y)."""

	def __init__(self, pixels, frames):
		self.pixels = pixels
		self.frames = frames

	def frame_image(self, index):
		f = self.frames[index]
		return self.pixels[f["y"]:f["y"] + f["h"], f["x"]:f["x"] + f["w"]]


class archive_store:
	def __init__(self):
		self.hbacli = os.environ.get(cfg.HBACLI_ENV, cfg.HBACLI_DEFAULT)
		if not os.path.isfile(self.hbacli):
			raise RuntimeError("hbacli not found at {} (set {})".format(self.hbacli, cfg.HBACLI_ENV))
		self.copy_dir = os.path.join(cfg.CACHE_DIR, "archives")
		os.makedirs(self.copy_dir, exist_ok=True)
		self.lock = threading.Lock()
		self.paths = {}
		self.entries = {}
		self.sheets = {}
		self.layout = None
		self.extracted_bytes = 0
		self.extracted_sheets = 0

	def run(self, *arguments):
		result = subprocess.run([self.hbacli] + list(arguments), capture_output=True, text=True, encoding="utf-8")
		if result.returncode != 0:
			raise RuntimeError("hbacli {} failed ({}): {}".format(arguments[0], result.returncode,
				(result.stderr or result.stdout).strip()))
		return result.stdout

	def archive_copy(self, name):
		"""The cached copy of stage/client/data/<name>, refreshed when the staged file's size or mtime moved."""
		if name in self.paths:
			return self.paths[name]
		source = os.path.join(cfg.STAGE_DATA, name)
		target = os.path.join(self.copy_dir, name)
		stamp = (os.path.getsize(source), int(os.path.getmtime(source)))
		stamp_path = target + ".stamp"
		current = None
		if os.path.isfile(target) and os.path.isfile(stamp_path):
			with open(stamp_path, "r", encoding="utf-8") as handle:
				current = tuple(json.load(handle))
		if current != stamp:
			shutil.copyfile(source, target)
			with open(stamp_path, "w", encoding="utf-8") as handle:
				json.dump(stamp, handle)
		self.paths[name] = target
		return target

	def entry_set(self, name):
		if name not in self.entries:
			listing = json.loads(self.run("list", self.archive_copy(name), "--json"))
			self.entries[name] = {entry["path"] for entry in listing}
		return self.entries[name]

	def has(self, name, entry):
		return entry in self.entry_set(name)

	def read_text(self, name, entry):
		out_path = os.path.join(cfg.CACHE_DIR, "text_{}.tmp".format(os.getpid()))
		with self.lock:
			self.run("extract", self.archive_copy(name), entry, out_path)
			with open(out_path, "r", encoding="utf-8") as handle:
				text = handle.read()
			os.remove(out_path)
		return text

	def doll_layout(self):
		"""(reference (x, y), {equip_position: (male_x, male_y, female_x, female_y)}) from items.hba doll_layout.json.

		Read once per process. A missing archive or entry is an error, never a built-in copy.
		"""
		with self.lock:
			cached = self.layout
		if cached is not None:
			return cached
		name, entry = cfg.ITEMS_HBA, cfg.DOLL_LAYOUT_ENTRY
		if not os.path.isfile(os.path.join(cfg.STAGE_DATA, name)):
			raise RuntimeError("doll layout: archive {} not found under {}".format(name, cfg.STAGE_DATA))
		if not self.has(name, entry):
			raise RuntimeError("doll layout: entry {} missing from archive {}".format(entry, name))
		document = json.loads(strip_line_comments(self.read_text(name, entry)))
		reference = (document["reference"]["x"], document["reference"]["y"])
		male, female = document["male"], document["female"]
		anchors = {int(position): (point["x"], point["y"], female[position]["x"], female[position]["y"])
			for position, point in male.items()}
		layout = (reference, anchors)
		with self.lock:
			self.layout = layout
		return layout

	def sheet(self, name, entry):
		"""The decoded sheet, or None when the entry is absent. Cached for the process."""
		key = (name, entry)
		with self.lock:
			if key in self.sheets:
				return self.sheets[key]
			result = self.load_sheet(name, entry) if self.has(name, entry) else None
			self.sheets[key] = result
			return result

	def load_sheet(self, name, entry):
		archive = self.archive_copy(name)
		meta = json.loads(self.run("inspect", archive, entry, "--json"))["meta"]
		raw_path = os.path.join(cfg.CACHE_DIR, "sheet_{}.tmp".format(os.getpid()))
		self.run("extract", archive, entry, raw_path)
		with open(raw_path, "rb") as handle:
			raw = handle.read()
		os.remove(raw_path)
		width, height = meta["sheet_w"], meta["sheet_h"]
		if len(raw) != width * height * cfg.BYTES_PER_PIXEL:
			raise RuntimeError("{}: {} bytes for a {}x{} RGBA sheet".format(entry, len(raw), width, height))
		self.extracted_bytes += len(raw)
		self.extracted_sheets += 1
		pixels = np.frombuffer(raw, dtype=np.uint8).reshape(height, width, cfg.BYTES_PER_PIXEL)
		return sheet_data(pixels, meta["frames"])
