"""Data layer of the water tile painter (HB-0714): hand-painted water masks for tiles no automatic rule handles.

Reads the tile art in stage/client/data/tiles.hba (through hba-lib's hbacli, sheets cached under build/), the
compiled .map files, and the water tile table (data/water_tiles.json). The one file it writes is the painted
masks file beside this script (atomic temp + rename, the previous version kept as a .bak under build/).

A painted mask is 32 rows of 8 hex digits, top row first; bit (31 - x) set = pixel x is water. That is the
"painted" list format of data/water_tiles.json, so the masks copy over unchanged.
"""

import base64
import copy
import io
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import threading
import zlib

import numpy
from PIL import Image
from scipy import ndimage

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
TILES_HBA = os.path.join(REPO, "stage", "client", "data", "tiles.hba")
GENERAL_HBA = os.path.join(REPO, "stage", "client", "data", "general.hba")
TABLE_ENTRY = "data/water_tiles.json"
MAPS_DIR = os.path.join(REPO, "stage", "shared", "maps")
sys.path.insert(0, os.path.join(REPO, "src", "tools", "map_footprint_strip"))
import hbm_file  # noqa: E402 - the header index (internal name -> .map path)
PAINTED_PATH = os.path.join(os.path.dirname(os.path.abspath(__file__)), "painted_tiles.json")
CACHE_DIR = os.path.join(REPO, "build", "water_painter")
HBACLI_DEFAULT = os.path.abspath(os.path.join(REPO, "..", "hba-lib", "build", "bin", "x64", "release", "hbacli.exe"))
HBACLI_ENV = "HB_HBACLI"

TILE = 32                     # shared/game/tile_geometry.h tile_pixels
TILES_PER_SHEET = 1000        # tile id = sheet * 1000 + frame + 1
FIRST_TILES2_SHEET = 22       # sheets 22+ live under sprites/tiles2/
WATER_FLAG = 0x04             # map attribute bit: water (gameplay)
ROW_PATTERN = re.compile(r"[0-9a-fA-F]{8}")  # one 32-bit row as exactly 8 hex digits
HBACLI_TIMEOUT_SECONDS = 60   # one sheet inspect / extract; a hang must not hold the art lock forever
MAP_HEADER = struct.Struct("<4sHH32sHHQH")
MAP_ENTRY = struct.Struct("<HHIII")
MAP_TILES_SECTION, MAP_ATTRS_SECTION = 1, 2
SECTION_COMPRESSED = 1
MAX_OCCURRENCES = 12          # map spots listed per tile; enough to pick a good context
BLOCKED_FLAG = 0x01           # map attribute bit: collision (gameplay)
# Per-tile designations: collision = the tile blocks movement wherever it is placed; no_foam = its water edges get
# no shore foam (a hidden waterline, like the canal near lips). Collision is only recorded here: no tool applies it to
# the maps yet (export.py counts it).
PROPERTY_KEYS = ("collision", "no_foam")

# The client bake (water_bake.cpp), mirrored so the preview shows what the game will draw.
BLUE_MARGIN = 10              # masked tiles: water where blue beats red by this much
SPECK_MAX_PX, SPECK_MAX_SPAN = 48, 12
EDGE_SOFTEN_SIGMA = 1.5
SHORE_SMOOTH_SIGMA = 2.0
SHORE_REACH, LAND_REACH = 32, 16
ROUND_HALF = 0.5
NO_FOAM_GROW, NO_FOAM_SIGMA = 13, 3.0
SOLID_SOFTEN_SIGMA = 1.0      # the foam stops at a solid pixel (pier, wall) with a 1 px soft edge
ROOM_CAP_PX = 16.0            # water_bake.h: room past this saturates (the ripple's reach plus clearance is ~7.8 px)
ALPHA_STICKY, ALPHA_FRONT, ALPHA_LAND, ALPHA_ROOM_BASE, ALPHA_ROOM_LEVELS = 0, 1, 2, 3, 252  # water_bake.h alpha codes
LAYER_KEYS = ("shore", "front")  # optional per-tile layers beside the water rows: shore (vs solid), front
BODY_OPEN_RADIUS = 3          # water narrower than 7 px (fingers and pockets between rocks) is not open water
BODY_MIN_PX = 256             # a separate patch of water smaller than this is a pocket, not a body
AUTO_SAMPLES = 3              # map spots per tile id the object finder looks at; a pixel is front where most agree
AUTO_RADIUS = 3               # tiles of context around each spot (the finder's reach is under 2 tiles)
FRONT_REACH = 48              # px from the water a front object may extend; beyond that it is plain land
GREEN_MARGIN = 6              # grass and moss: green above red and blue by this much is land, not a structure


def read_jsonc(text):
	"""data/*.json may carry whole-line // comments (the lang.json form)."""
	return json.loads("\n".join(l for l in text.splitlines() if not l.lstrip().startswith("//")))


def valid_rows(rows):
	return isinstance(rows, list) and len(rows) == TILE and all(
		isinstance(r, str) and ROW_PATTERN.fullmatch(r) for r in rows)


def rows_to_mask(rows):
	if not valid_rows(rows):
		raise ValueError("a painted mask is 32 rows of 8 hex digits")
	words = numpy.array([int(r, 16) for r in rows], numpy.uint64)
	bits = (words[:, None] >> numpy.arange(TILE - 1, -1, -1, dtype=numpy.uint64)) & numpy.uint64(1)
	return bits.astype(bool)


def mask_to_rows(mask):
	return ["%08x" % int(sum(1 << (TILE - 1 - x) for x in range(TILE) if mask[y, x])) for y in range(TILE)]


def png_bytes(array, mode=None):
	buf = io.BytesIO()
	Image.fromarray(array, mode).save(buf, "PNG")
	return buf.getvalue()


def data_uri(array, mode=None):
	return "data:image/png;base64," + base64.b64encode(png_bytes(array, mode)).decode("ascii")


def water_body(wet, clean):
	"""Open water only: an opening with a disc of BODY_OPEN_RADIUS drops fingers and pockets between rocks, and a
	patch under BODY_MIN_PX that does not reach the area's edge is a pocket too. What is dropped becomes shore.
	Clean (full-list) tile water is never dropped, and a patch holding any of it is kept whole. Front pixels are
	passed in as wet: the water carries on behind them."""
	if wet.all() or not wet.any():
		return wet.copy()
	r = BODY_OPEN_RADIUS
	yy, xx = numpy.mgrid[-r:r + 1, -r:r + 1]
	disc = xx * xx + yy * yy <= r * r
	# as in the client: beyond the area counts as wet while eroding and as dry while dilating
	body = ndimage.binary_dilation(ndimage.binary_erosion(wet, disc, border_value=1), disc, border_value=0) | clean
	labels, count = ndimage.label(body, structure=numpy.ones((3, 3), bool))
	if count:
		sizes = ndimage.sum(body, labels, range(1, count + 1))
		edge = numpy.zeros(count + 1, bool)
		for border in (labels[0], labels[-1], labels[:, 0], labels[:, -1]):
			edge[border] = True
		edge[labels[clean]] = True
		keep = numpy.concatenate([[False], (sizes >= BODY_MIN_PX) | edge[1:]])
		body = keep[labels]
	return body


def find_front(ground, wet):
	"""Pixels standing in front of the water: not water, not grass or moss (green above red and blue), part of a
	structure that touches the water, and within FRONT_REACH of it. Moss specks inside masonry are closed over."""
	r, g, b = (ground[..., k].astype(int) for k in range(3))
	natural = (g >= r + GREEN_MARGIN) & (g >= b + GREEN_MARGIN)
	square = numpy.ones((3, 3), bool)
	# padded first: a plain closing erodes a 1 px ring at the area's edge (a map-edge tile would lose its border)
	structure = ndimage.binary_closing(numpy.pad(~wet & ~natural, 1, mode="edge"), square)[1:-1, 1:-1] & ~wet
	labels, _count = ndimage.label(structure, structure=square)
	touching = numpy.unique(labels[ndimage.binary_dilation(wet, square) & structure])
	near = ndimage.distance_transform_edt(~wet) <= FRONT_REACH
	return numpy.isin(labels, touching[touching > 0]) & near


def blue_rule(art):
	"""The client's per-pixel rule for masked tiles: blue - red >= 10, 3x3 close, 5x5 majority."""
	m = (art[..., 2].astype(int) - art[..., 0].astype(int)) >= BLUE_MARGIN
	m = ndimage.binary_dilation(m, numpy.ones((3, 3)), border_value=0)
	m = ndimage.binary_erosion(m, numpy.ones((3, 3)), border_value=1)
	return ndimage.uniform_filter(m.astype(float), 5, mode="nearest") >= 0.5


class tile_art_cache:
	"""Tile art straight from tiles.hba; each sheet is extracted once and kept as .npy under build/."""

	def __init__(self, hbacli):
		if not os.path.isfile(hbacli):
			raise SystemExit("hbacli not found: %s (pass --hbacli or set %s)" % (hbacli, HBACLI_ENV))
		self.hbacli = hbacli
		self.sheets = {}
		self.stamp = None
		self.lock = threading.Lock()
		os.makedirs(CACHE_DIR, exist_ok=True)

	def entry(self, sheet):
		if sheet < FIRST_TILES2_SHEET:
			return "sprites/tiles1/%02d" % sheet
		return "sprites/tiles2/%02d" % (sheet - FIRST_TILES2_SHEET)

	def sheet(self, sheet):
		"""(pixels, frames), or None when the sheet cannot be read (the cause is printed once)."""
		with self.lock:
			stamp = int(os.path.getmtime(TILES_HBA))
			if self.stamp != stamp:  # tiles.hba changed under us: drop what we hold
				self.sheets, self.stamp = {}, stamp
			if sheet in self.sheets:
				return self.sheets[sheet]
			npy = os.path.join(CACHE_DIR, "sheet_%02d_%d.npy" % (sheet, stamp))
			meta_path = npy[:-4] + ".json"
			raw = npy[:-4] + ".rgba"
			try:
				if not (os.path.isfile(npy) and os.path.isfile(meta_path)):
					entry = self.entry(sheet)
					meta = json.loads(subprocess.run([self.hbacli, "inspect", TILES_HBA, entry, "--json"],
						capture_output=True, text=True, check=True, timeout=HBACLI_TIMEOUT_SECONDS).stdout)["meta"]
					subprocess.run([self.hbacli, "extract", TILES_HBA, entry, raw], capture_output=True, check=True,
						timeout=HBACLI_TIMEOUT_SECONDS)
					data = numpy.frombuffer(open(raw, "rb").read(), numpy.uint8).reshape(meta["sheet_h"], meta["sheet_w"], 4)
					numpy.save(npy, data)
					with open(meta_path, "w", encoding="utf-8") as handle:
						json.dump(meta["frames"], handle)
				data = numpy.load(npy)
				with open(meta_path, encoding="utf-8") as handle:
					frames = json.load(handle)
				self.sheets[sheet] = (data, frames)
			except (subprocess.SubprocessError, OSError, KeyError, ValueError) as error:
				print("tile sheet %d unreadable: %s" % (sheet, error), flush=True)
				self.sheets[sheet] = None
			finally:
				if os.path.isfile(raw):
					os.remove(raw)
			return self.sheets[sheet]

	def art(self, tid):
		"""32x32 RGBA, or None when the id has no frame."""
		if tid <= 0:
			return None
		sheet, frame = divmod(tid - 1, TILES_PER_SHEET)
		loaded = self.sheet(sheet)
		if loaded is None:
			return None
		data, frames = loaded
		if frame >= len(frames):
			return None
		f = frames[frame]
		return data[f["y"]:f["y"] + TILE, f["x"]:f["x"] + TILE].copy()


def load_map(path):
	data = open(path, "rb").read()
	magic, _ver, _flags, _name, w, h, _hash, count = MAP_HEADER.unpack_from(data, 0)
	if magic != b"HBM1":
		raise ValueError("not an HBM1 map: " + path)
	sections = {}
	for k in range(count):
		sid, sflags, off, stored, _raw = MAP_ENTRY.unpack_from(data, MAP_HEADER.size + k * MAP_ENTRY.size)
		blob = data[off:off + stored]
		sections[sid] = zlib.decompress(blob) if sflags & SECTION_COMPRESSED else blob
	tiles = numpy.frombuffer(sections[MAP_TILES_SECTION], numpy.uint16).reshape(h, w)
	attrs = numpy.frombuffer(sections[MAP_ATTRS_SECTION], numpy.uint8).reshape(h, w)
	return tiles, attrs


class painter_model:
	def __init__(self, hbacli, table_path):
		self.art = tile_art_cache(hbacli)
		self.hbacli = hbacli
		self.maps = {}
		for name, path in hbm_file.index_maps(MAPS_DIR).items():
			self.maps[name] = load_map(path)
		self.table_path, self.table = self.load_table(table_path)
		self.lists = {key: set(self.table.get(key, [])) for key in ("full", "masked", "no_foam")}
		self.lock = threading.Lock()
		self.store = self.load_store()
		self.blue_cache = {}  # tile id -> blue-rule mask; the art does not change while the painter runs

	# ---- the water tile table --------------------------------------------------------------------------
	def load_table(self, path):
		if path:
			with open(path, encoding="utf-8") as handle:
				return path, read_jsonc(handle.read())
		out = os.path.join(CACHE_DIR, "water_tiles.json")
		done = subprocess.run([self.hbacli, "extract", GENERAL_HBA, TABLE_ENTRY, out], capture_output=True)
		if done.returncode != 0 or not os.path.isfile(out):
			return None, {}
		with open(out, encoding="utf-8") as handle:
			return GENERAL_HBA + ":" + TABLE_ENTRY, read_jsonc(handle.read())

	def kind(self, tid):
		if tid in self.store["painted"]:
			return "painted"
		for key in ("full", "masked"):
			if tid in self.lists[key]:
				return key
		return "none"

	# ---- the painted store -----------------------------------------------------------------------------
	def load_store(self):
		store = {"queue": [], "labels": {}, "painted": {}, "shore": {}, "front": {}, "collision": {}, "no_foam": {}}
		if os.path.isfile(PAINTED_PATH):
			with open(PAINTED_PATH, encoding="utf-8") as handle:
				raw = json.load(handle)
			store["queue"] = [int(t) for t in raw.get("queue", [])]
			store["labels"] = {int(t): str(label) for t, label in raw.get("labels", {}).items()}
			for entry in raw.get("painted", []):
				rows_to_mask(entry["rows"])  # refuse to start on a corrupt file
				store["painted"][int(entry["id"])] = list(entry["rows"])
				for key in LAYER_KEYS:
					if entry.get(key) is not None:
						rows_to_mask(entry[key])
						store[key][int(entry["id"])] = list(entry[key])
			for key in PROPERTY_KEYS:
				for entry in raw.get(key, []):
					store[key][int(entry["id"])] = bool(entry["value"])
		return store

	def save_store(self):
		body = {"queue": self.store["queue"],
			"labels": {str(t): self.store["labels"][t] for t in self.store["queue"] if t in self.store["labels"]},
			"painted": [dict({"id": t, "rows": self.store["painted"][t]},
				**{key: self.store[key][t] for key in LAYER_KEYS if t in self.store[key]}) for t in sorted(self.store["painted"])]}
		for key in PROPERTY_KEYS:
			body[key] = [{"id": t, "value": self.store[key][t]} for t in sorted(self.store[key])]
		text = json.dumps(body, indent="\t") + "\n"
		if os.path.isfile(PAINTED_PATH):
			shutil.copyfile(PAINTED_PATH, os.path.join(CACHE_DIR, "painted_tiles.json.bak"))
		tmp = PAINTED_PATH + ".tmp"
		with open(tmp, "w", encoding="utf-8", newline="\n") as handle:
			handle.write(text)
		os.replace(tmp, PAINTED_PATH)

	def commit(self, change):
		"""Apply change to the store and write it; a failed write rolls the store back, so memory never runs ahead."""
		with self.lock:
			before = copy.deepcopy(self.store)
			try:
				change(self.store)
				self.save_store()
			except BaseException:
				self.store = before
				raise

	def save_tiles(self, tiles):
		"""Bulk save: {id: {"rows", "shore"?, "front"?}} in one write, all or nothing. A missing or None layer = no
		layer: no shore layer means every non-water pixel is shore; no front layer means nothing stands in the water."""
		for entry in tiles.values():
			rows_to_mask(entry["rows"])
			for key in LAYER_KEYS:
				if entry.get(key) is not None:
					rows_to_mask(entry[key])

		def change(store):
			for tid, entry in tiles.items():
				store["painted"][tid] = list(entry["rows"])
				for key in LAYER_KEYS:
					if entry.get(key) is None:
						store[key].pop(tid, None)
					else:
						store[key][tid] = list(entry[key])
				if tid not in store["queue"]:
					store["queue"].append(tid)
		self.commit(change)

	def clear_tile(self, tid):
		def change(store):
			store["painted"].pop(tid, None)
			for key in LAYER_KEYS:
				store[key].pop(tid, None)
		self.commit(change)

	def set_property(self, tid, key, value):
		"""value True / False designates the tile; None removes the designation (back to the map / table)."""
		def change(store):
			if value is None:
				store[key].pop(tid, None)
			else:
				store[key][tid] = bool(value)
			if tid not in store["queue"]:
				store["queue"].append(tid)
		self.commit(change)

	def no_foam(self, tid):
		if tid in self.store["no_foam"]:
			return self.store["no_foam"][tid]
		return tid in self.lists["no_foam"]

	def set_queue(self, ids, labels=None):
		"""ids in order; labels (id -> group name, e.g. the map) replace the old ones for the ids they name."""
		def change(store):
			store["queue"] = ids
			store["labels"].update(labels or {})
		self.commit(change)

	# ---- what the page shows ---------------------------------------------------------------------------
	def summary(self):
		return {"queue": [{"id": t, "kind": self.kind(t), "painted": t in self.store["painted"],
				"group": self.store["labels"].get(t, ""),
				"collision": self.store["collision"].get(t), "no_foam": self.store["no_foam"].get(t)}
				for t in self.store["queue"]],
			"table": self.table_path, "painted_path": os.path.relpath(PAINTED_PATH, REPO).replace("\\", "/")}

	def occurrences(self, tid):
		found = []
		for name, (tiles, _attrs) in self.maps.items():
			ys, xs = numpy.nonzero(tiles == tid)
			for y, x in zip(ys[:MAX_OCCURRENCES], xs[:MAX_OCCURRENCES]):
				found.append({"map": name, "x": int(x), "y": int(y)})
				if len(found) >= MAX_OCCURRENCES:
					return found
		return found

	def tile_mask(self, tid, flagged, overrides):
		"""The water mask the client would bake for one tile, or None when it is dry."""
		if tid in overrides:
			return rows_to_mask(overrides[tid]["rows"])
		if tid in self.store["painted"]:
			return rows_to_mask(self.store["painted"][tid])
		art = self.art.art(tid)
		if art is None:
			return None
		if tid in self.lists["full"]:
			return numpy.ones((TILE, TILE), bool)
		if tid in self.lists["masked"] or flagged:
			return self.blue_rule_cached(tid, art)
		return None

	def tile_layer(self, tid, key, overrides):
		"""A painted tile's shore or front layer, or None when it has none."""
		rows = overrides[tid].get(key) if tid in overrides else self.store[key].get(tid)
		return rows_to_mask(rows) if rows is not None else None

	def tile_detail(self, tid):
		art = self.art.art(tid)
		if art is None:
			return None
		return {"id": tid, "kind": self.kind(tid), "art": data_uri(art, "RGBA"),
			"rows": self.store["painted"].get(tid), "blue_rule": mask_to_rows(blue_rule(art)),
			"occurrences": self.occurrences(tid), "map_blocked": self.blocked_share(tid),
			"collision": self.store["collision"].get(tid), "no_foam": self.store["no_foam"].get(tid),
			"table_no_foam": tid in self.lists["no_foam"]}

	def blocked_share(self, tid):
		"""[blocked cells, all cells] for this tile id across every map: how the maps treat it today."""
		blocked = total = 0
		for tiles, attrs in self.maps.values():
			hit = tiles == tid
			total += int(hit.sum())
			blocked += int((hit & ((attrs & BLOCKED_FLAG) != 0)).sum())
		return [blocked, total]

	def blue_rule_cached(self, tid, art):
		if tid not in self.blue_cache:
			self.blue_cache[tid] = blue_rule(art)
		return self.blue_cache[tid]

	def planes(self, map_name, cx, cy, radius, overrides, full=True):
		"""The per-pixel planes the bake starts from, for the tiles around (cx, cy): the ground art, the final water
		(speck fill and water-body pass done, painted pixels as painted), and the painted layers."""
		tiles, attrs = self.maps[map_name]
		h, w = tiles.shape
		x0, y0 = max(0, cx - radius), max(0, cy - radius)
		x1, y1 = min(w, cx + radius + 1), min(h, cy + radius + 1)
		W, H = (x1 - x0) * TILE, (y1 - y0) * TILE
		ground = numpy.zeros((H, W, 3), numpy.uint8)
		wet = numpy.zeros((H, W), bool)
		quiet = numpy.zeros((H, W), bool)
		painted_area = numpy.zeros((H, W), bool)
		painted_wet = numpy.zeros((H, W), bool)
		foam_ok = numpy.ones((H, W), bool)
		front = numpy.zeros((H, W), bool)
		clean = numpy.zeros((H, W), bool)
		no_rule = numpy.ones((H, W), bool)  # pixels of tiles with no water rule: a sticky edge for the ripple
		starting = {}
		grid = []
		for ty in range(y1 - y0):
			row = []
			for tx in range(x1 - x0):
				tid = int(tiles[y0 + ty, x0 + tx])
				blocked = bool(attrs[y0 + ty, x0 + tx] & BLOCKED_FLAG)
				row.append({"id": tid, "kind": self.kind(tid), "blocked": blocked,
					"collision": self.store["collision"].get(tid), "no_foam": self.no_foam(tid)})
				art = self.art.art(tid)
				if art is None:
					continue
				sl = (slice(ty * TILE, ty * TILE + TILE), slice(tx * TILE, tx * TILE + TILE))
				ground[sl] = art[..., :3]
				quiet[sl] = self.no_foam(tid)
				m = self.tile_mask(tid, bool(attrs[y0 + ty, x0 + tx] & WATER_FLAG), overrides)
				if m is not None:
					wet[sl] = m
				shore = front_rows = None
				painted_here = tid in overrides or tid in self.store["painted"]
				if m is not None or painted_here:
					no_rule[sl] = False
				if not painted_here and tid in self.lists["full"]:
					clean[sl] = True
				if painted_here:
					painted_area[sl] = True
					painted_wet[sl] = m
					shore = self.tile_layer(tid, "shore", overrides)
					front_rows = self.tile_layer(tid, "front", overrides)
					if shore is not None:
						# foam only on water and shore pixels, never on solid ones
						foam_ok[sl] = m | shore
					if front_rows is not None:
						# in front of the water (a pillar, a bridge): no foam on it, and the water carries on behind it
						front[sl] = front_rows & ~m
						foam_ok[sl] &= ~front[sl]
				if full and str(tid) not in starting:
					# what the game draws today (dry when no rule applies), plus the blue rule as a starting point
					start = m if m is not None else numpy.zeros((TILE, TILE), bool)
					starting[str(tid)] = {"rows": mask_to_rows(start), "kind": self.kind(tid),
						"shore": mask_to_rows(shore) if shore is not None else None,
						"front": mask_to_rows(front_rows) if front_rows is not None else None,
						"blue_rule": mask_to_rows(self.blue_rule_cached(tid, art))}
			grid.append(row)
		dry, _count = ndimage.label(~wet)
		for k, sl in enumerate(ndimage.find_objects(dry), 1):
			blob = dry[sl] == k
			touches = sl[0].start == 0 or sl[1].start == 0 or sl[0].stop == H or sl[1].stop == W
			if not touches and blob.sum() < SPECK_MAX_PX and sl[0].stop - sl[0].start <= SPECK_MAX_SPAN \
					and sl[1].stop - sl[1].start <= SPECK_MAX_SPAN:
				wet[sl][blob] = True
		wet = water_body(wet | front, clean)
		wet[painted_area] = painted_wet[painted_area]  # as in the client: these passes never change a painted pixel
		return {"origin": [x0, y0], "size": [x1 - x0, y1 - y0], "map_size": [w, h], "grid": grid, "starting": starting,
			"ground": ground, "wet": wet, "quiet": quiet, "foam_ok": foam_ok, "front": front, "painted": painted_area,
			"dry": no_rule}

	def region(self, map_name, cx, cy, radius, overrides, full=True):
		"""A client-equivalent water mask for the tiles around (cx, cy); with full, also the ground art and every
		tile's starting mask for the editor (painted rows, full, the blue rule, or dry).

		Mask channels: R = water (softened), G = foam allowed, B = signed shore distance (128 = the waterline).
		"""
		p = self.planes(map_name, cx, cy, radius, overrides, full)
		wet, front, quiet, foam_ok = p["wet"], p["front"], p["quiet"], p["foam_ok"]
		(x0, y0), (w, h) = p["origin"], p["map_size"]
		soften = lambda plane: ndimage.gaussian_filter(numpy.where(plane, 255.0, 0.0), EDGE_SOFTEN_SIGMA, truncate=3.0,
			mode="nearest")
		# a front object counts as water for the ripple's strength and the water side of the shore distance
		behind = soften(wet | front)
		px = numpy.where(front, 0.0, behind)
		pad = lambda plane: numpy.pad(plane, SHORE_REACH, mode="edge")
		cut = slice(SHORE_REACH, -SHORE_REACH)
		smooth = lambda field: ndimage.gaussian_filter(field, SHORE_SMOOTH_SIGMA, truncate=3.0, mode="nearest")
		water = soften(wet) >= 127.5
		# as in the client: water measures to the nearest pixel that is neither water nor front (no shoreline along a
		# pillar), everything else to the nearest true water (no false shoreline behind it); two fields, so the
		# smoothing never pulls one side into the other
		inside = ndimage.distance_transform_edt(pad(water | front))[cut, cut]
		outside = ndimage.distance_transform_edt(pad(~water))[cut, cut]
		rest = smooth(numpy.where(water, inside, -outside))
		signed = numpy.where(water, smooth(numpy.where(water | front, inside, -outside)), rest) if front.any() else rest
		# as in the client: a front pixel sits at or below the waterline, unsmoothed, so no suds or lap reach it
		signed = numpy.where(front, -outside, signed)
		encoded = numpy.where(signed >= 0, 128 + signed / SHORE_REACH * 127, 128 + signed / LAND_REACH * 128)
		allow = 1.0 - ndimage.gaussian_filter(ndimage.maximum_filter(quiet.astype(float), NO_FOAM_GROW, mode="nearest"),
			NO_FOAM_SIGMA, truncate=3.0, mode="nearest")
		stop_ok = foam_ok
		if front.any():
			# as in the client: a pixel whose nearest edge is a front object meets the front, not a shore, so the
			# foam stops there as at a solid pixel (water: its land edge is `inside` away; land: the water `outside`)
			to_front = ndimage.distance_transform_edt(pad(~front))[cut, cut]
			meets_front = ~front & (to_front <= numpy.where(water & ~front, inside, outside))
			stop_ok = foam_ok & ~meets_front
		allow = numpy.minimum(allow, ndimage.gaussian_filter(stop_ok.astype(float), SOLID_SOFTEN_SIGMA, truncate=3.0,
			mode="nearest"))
		allow[front] = 0.0  # no cling or wet darkening on a front pixel
		mask = numpy.stack([px, numpy.clip(allow, 0, 1) * 255, numpy.clip(encoded, 0, 255)], -1)
		mask = (mask + ROUND_HALF).astype(numpy.uint8)  # the client rounds, not truncates
		# the client's mask alpha, sent as its own grey image (a canvas crop would spoil RGB under a low alpha):
		# 0 sticky (a dry tile, a solid pixel), 1 front, 2 other land, else water with its room to the nearest sticky
		# pixel over 252 levels, truncated so the room is never overstated
		sticky = p["dry"] | (p["painted"] & ~foam_ok & ~front)
		room = ndimage.distance_transform_edt(pad(~sticky))[cut, cut] if sticky.any() else numpy.full(sticky.shape, ROOM_CAP_PX)
		code = ALPHA_ROOM_BASE + numpy.floor(numpy.minimum(room, ROOM_CAP_PX) / ROOM_CAP_PX * ALPHA_ROOM_LEVELS)
		code = numpy.where(water & ~front, code, ALPHA_LAND)
		code = numpy.where(front, ALPHA_FRONT, numpy.where(sticky, ALPHA_STICKY, code)).astype(numpy.uint8)  # client order
		out = {"map": map_name, "origin": [x0, y0], "centre": [cx - x0, cy - y0], "size": p["size"], "map_size": [w, h],
			"grid": p["grid"], "mask": data_uri(mask, "RGB"), "room": data_uri(code, "L")}
		if full:
			out["ground"] = data_uri(p["ground"])
			out["tile_masks"] = p["starting"]
		return out

	def auto_tiles(self, ids, overrides):
		"""For each id that has water today: its painting as it stands (rows, layers) and the object finder's front
		layer, for the editor to apply as unsaved, undoable paint. Ids with no water rule are left out."""
		out = {}
		for tid in ids:
			m = self.tile_mask(tid, False, overrides)
			if m is None:
				continue
			layer = lambda key: self.tile_layer(tid, key, overrides) if (tid in overrides or tid in self.store["painted"]) else None
			shore, front = layer("shore"), layer("front")
			found = self.auto_front(tid, overrides)
			out[str(tid)] = {"rows": mask_to_rows(m), "kind": self.kind(tid),
				"shore": mask_to_rows(shore) if shore is not None else None,
				"front": mask_to_rows(front) if front is not None else None,
				"auto_front": mask_to_rows(found) if found is not None else None}
		return out

	def auto_front(self, tid, overrides):
		"""The object finder's front layer for one tile id: at up to AUTO_SAMPLES map spots, the tile's non-water
		pixels that are not grass or moss and belong to a structure touching the water, within FRONT_REACH of it.
		A pixel is front where most spots agree. None when nothing qualifies."""
		spots = self.occurrences(tid)[:AUTO_SAMPLES]
		if not spots:
			return None
		votes = numpy.zeros((TILE, TILE), int)
		for spot in spots:
			p = self.planes(spot["map"], spot["x"], spot["y"], AUTO_RADIUS, overrides, False)
			found = find_front(p["ground"], p["wet"])
			ox, oy = spot["x"] - p["origin"][0], spot["y"] - p["origin"][1]
			votes += found[oy * TILE:oy * TILE + TILE, ox * TILE:ox * TILE + TILE]
		front = votes * 2 > len(spots)
		return front if front.any() else None
