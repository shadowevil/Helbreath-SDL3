"""Data layer of the grass painter (HB-0741): per-tile grass masks, the classifier's per-tile results listed by map, the
review queue, and a real map area (ground, objects, footprints) for the editor and the blade simulation.

Reads: tile art and compiled maps (water painter's painter_data), object art and world placements (footprint editor's
footprint_data: hb_world SELECT only, seed fallback), the authored object footprints (read only), the classifier's
results (build/grass_painter/classified/, written by classify_tiles.py) and grass_overrides.json (hand checks).
Writes only painted_grass.json (atomic temp + replace, the previous version kept as a .bak under build/grass_painter/)
and grass_reviewed.json (the tiles a person marked reviewed), both beside this script. No .hba is written.

A grass mask is the water painter's format: 32 rows of 8 hex digits, top row first; bit (31 - x) set = pixel x grows grass.
"""

import base64
import hashlib
import io
import json
import os
import re
import shutil
import sys
import threading

import numpy
from PIL import Image

TOOL_DIR = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(TOOL_DIR, "..", "..", ".."))
sys.path.insert(0, os.path.join(REPO, "src", "tools", "water_painter"))
sys.path.insert(0, os.path.join(REPO, "src", "tools", "footprint_editor"))
import painter_data as pd  # noqa: E402 - tile art, load_map, the mask row format
import footprint_data as fd  # noqa: E402 - object art, world placements, authored footprints
sys.path.insert(0, TOOL_DIR)
import grass_classify as gc  # noqa: E402 - the classifier's constants, its results folder and the hand-check overrides

CACHE_DIR = os.path.join(REPO, "build", "grass_painter")
STORE_PATH = os.path.join(TOOL_DIR, "painted_grass.json")
REVIEWED_PATH = os.path.join(TOOL_DIR, "grass_reviewed.json")
UNPLACED = "(unplaced)"        # the list group, and the pseudo map that shows an unplaced tile alone
BAK_PATH = os.path.join(CACHE_DIR, "painted_grass.json.bak")

# the shared caches are redirected so this tool never writes into another tool's build folder
pd.CACHE_DIR = CACHE_DIR
fd.CACHE_DIR = CACHE_DIR
fd.FRAMES_DIR = os.path.join(CACHE_DIR, "frames")
fd.FRAMES_INDEX = os.path.join(CACHE_DIR, "frames.json")
fd.BACKUP_DIR = CACHE_DIR

TILE = pd.TILE
STORE_VERSION = 1
REVISION_HEX_CHARS = 16
EMPTY_REVISION = "empty"
MAX_REGION_RADIUS = 17
ATLAS_COLUMNS = 64             # the map atlas: 2048 px wide; Middleland's 5,117 tile ids make it 2048 x 2560
ATLAS_CACHE_MAPS = 4           # atlases kept in memory (the painter opens one map at a time)
MAX_OCCURRENCES = 12
OBJECT_MARGIN_TILES = 6        # tall objects reach into the area from beside and below
OBJECT_MARGIN_BELOW = 10       # a building anchored well below the area can still stand over it
REVIEW_STATES = ("accepted", "rejected")
# the simulation look the page may save: global keys, then one parameter block per grass pass. key -> (min, max)
LOOK_KEYS = {"speed": (0.0, 4.0), "gust": (0.0, 1.0), "variance": (0.0, 1.0), "base_dark": (0.0, 1.0),
	"tip_light": (0.0, 1.0), "edge_fade": (0.0, 1.0), "bald_tint": (0.0, 1.0),
	"mound_shade": (0.0, 1.0), "object_reach": (0.0, 0.1), "feet_cover": (0.0, 16.0)}   # feet_cover (HB-0827): world px, client default 7
PASS_KEYS = {"density": (0.0, 100.0), "patchiness": (0.0, 1.0), "patch_size": (8.0, 512.0), "seed": (0.0, 999.0),
	"tuft_size": (1.0, 12.0), "spacing": (2.0, 16.0), "fan": (0.0, 1.0), "flicker": (0.0, 1.0), "height_min": (1.0, 32.0),
	"height_max": (1.0, 32.0), "sway": (0.0, 6.0),   # heights 1-32 px (HB-0827)
	# clumps (rounded mounds) and bald spots
	"clump_radius": (2.0, 48.0), "clump_variance": (0.0, 1.0), "clump_merge": (0.0, 1.0), "dome_shape": (0.0, 1.0),
	"dome_lean": (0.0, 1.0), "bald_coverage": (0.0, 1.0), "bald_size": (8.0, 512.0), "bald_edge_softness": (0.0, 1.0),
	"stray_blades": (0.0, 1.0)}
# booleans: the pass is drawn; its patchiness field is used; it grows in mounds; painted Dense beats bald spots
PASS_FLAGS = ("on", "noise", "clumps", "dense_overrides_bald")
PASS_MASKS = ("grass", "dense")          # what a pass grows on: every grass pixel, or only the painted Dense layer
# how bald spots are placed (HB-0816): the map-wide noise sheet, or patches grown through connected grass. No key = noise
PASS_BALD_MODES = ("noise", "connected")
PASS_NAME_RE = re.compile(r"^[a-z0-9_]{1,24}$")
MAX_PASSES = 4
# look.high (HB-0745): the High-quality blade shape. key -> (min, max); defaults 2.5 / 0.6 / 0.18 live in sim.js and the client
HIGH_KEYS = {"blade_width": (1.0, 6.0), "taper": (0.2, 2.0), "midrib": (0.0, 0.5)}
# look.variation (HB-0812): the meadow / skew / tuft swings. key -> (min, max); a missing key means 0 (meadow_size: 256), client side
VARIATION_KEYS = {"meadow_size": (64.0, 1024.0), "meadow_height": (0.0, 1.0), "meadow_fullness": (0.0, 1.0),
	"height_skew": (0.0, 1.0), "tuft_variance": (0.0, 1.0), "blade_spread": (0.0, 1.0)}
# HB-0745: how strongly a map object pushes grass aside. Stored per display id; only the user's edits are stored. Displacement
# is OFF by default (user, 2026-10-24): a display id with no entry has weight 0, nothing is seeded.
MAX_DISPLAY_ID = 65535


def log(text):
	print(text, flush=True)


def png_bytes(array):
	buf = io.BytesIO()
	Image.fromarray(numpy.ascontiguousarray(array), "RGBA").save(buf, "PNG")
	return buf.getvalue()


def data_uri(array):
	return "data:image/png;base64," + base64.b64encode(png_bytes(array)).decode("ascii")


def clean_displacement(raw):
	"""The user's weights as {display id: 0..1}; refuses anything else."""
	if not isinstance(raw, dict):
		raise ValueError("object_displacement must be an object of display id -> weight")
	out = {}
	for key, value in raw.items():
		try:
			display_id = int(key)
		except (TypeError, ValueError):
			raise ValueError("displacement key '{}' is not a display id".format(key))
		if not 0 < display_id <= MAX_DISPLAY_ID:
			raise ValueError("display id {} is out of range".format(display_id))
		out[display_id] = round(clean_number("weight", value, 0.0, 1.0), 2)
	return out


def effective_displacement(user):
	"""{display id: weight} with weight > 0: only what the user authored (zeros are not written)."""
	return {d: w for d, w in sorted(user.items()) if w > 0}


class grass_model:
	def __init__(self, hbacli, source="auto"):
		if not os.path.isfile(hbacli):
			raise SystemExit("hbacli not found: {} (pass --hbacli or set {})".format(hbacli, pd.HBACLI_ENV))
		self.hbacli = hbacli
		self.lock = threading.RLock()
		os.makedirs(CACHE_DIR, exist_ok=True)
		self.world = fd.load_world(source)
		log("world: {}".format(self.world.source))
		self.maps = {}
		for name, path in pd.hbm_file.index_maps(pd.MAPS_DIR).items():
			self.maps[name] = pd.load_map(path)
		self.by_map = {}
		for gid, spawns in self.world.spawns.items():
			row = self.world.catalog.get(gid)
			if row is None:
				continue
			for map_id, x, y in spawns:
				name = self.world.maps.get(map_id)
				if name in self.maps:
					self.by_map.setdefault(name, []).append((row["display_id"], gid, x, y, row["category"]))
		self.footprints = fd.authored_store(fd.AUTHORED_PATH)   # read only: this tool never calls save()
		log("footprints: {} authored entries".format(len(self.footprints.entries)))
		self.frames = fd.load_art({row["display_id"] for row in self.world.catalog.values()}, hbacli)
		log("art: {} object frame(s)".format(len(self.frames)))
		self.tile_art = pd.tile_art_cache(hbacli)
		self.atlases = {}
		# every map's distinct tile ids and how often each is placed there (the per-map list)
		self.map_uses = {}
		for name, (tiles, _a) in self.maps.items():
			ids, counts = numpy.unique(tiles, return_counts=True)
			keep = ids > 0
			self.map_uses[name] = dict(zip(ids[keep].tolist(), counts[keep].tolist()))
		self.placed = set().union(*(set(u) for u in self.map_uses.values())) if self.map_uses else set()
		self.results, self.review_items, self.results_stamp = {}, [], None
		self.load_results()
		self.reviewed = self.load_reviewed()
		self.store = self.load_store()

	# ---- the classifier's results (classify_tiles.py) ----------------------------------------------
	def results_files(self):
		return [os.path.join(gc.RESULTS_DIR, "summary.json"), gc.OVERRIDES_PATH]

	def load_results(self):
		stamp = tuple(os.stat(p).st_mtime_ns if os.path.isfile(p) else 0 for p in self.results_files())
		if stamp == self.results_stamp:
			return
		self.results_stamp = stamp
		results = {}
		if os.path.isdir(gc.RESULTS_DIR):
			for name in sorted(os.listdir(gc.RESULTS_DIR)):
				if name.startswith("sheet_") and name.endswith(".json"):
					with open(os.path.join(gc.RESULTS_DIR, name), encoding="utf-8") as handle:
						for r in json.load(handle)["tiles"]:
							results[int(r["id"])] = r
		overrides = gc.read_overrides()
		for tid, o in overrides.items():
			if tid in results:
				results[tid] = gc.apply_override(results[tid], o)
		self.results = results
		review = os.path.join(gc.RESULTS_DIR, "review.json")
		self.review_items = []
		if os.path.isfile(review):
			with open(review, encoding="utf-8") as handle:
				self.review_items = [i for i in json.load(handle)["items"] if int(i["id"]) not in overrides]
		if results:
			log("classifier: {} tiles, {} at >= {:.0f}%, {} in the review queue, {} hand checks".format(len(results),
				sum(1 for r in results.values() if r["conf"] >= gc.QUALIFY), gc.QUALIFY * 100, len(self.review_items),
				len(overrides)))
		else:
			log("no classifier results: run python src/tools/grass_painter/classify_tiles.py (nothing auto-masks until then)")

	def result(self, tid):
		return self.results.get(tid)

	def qualifies(self, tid):
		r = self.results.get(tid)
		return bool(r and r["conf"] >= gc.QUALIFY and r.get("rows"))

	def note_of(self, r):
		if r is None:
			return "not classified"
		return r.get("reason") or ("auto: {} grass px".format(r["px"]) if r["px"] else "auto: no grass")

	def tile_info(self, tid):
		"""What the page needs for one tile id: its saved painting, the auto-mask (only past the bar), the classifier's
		mask as a suggestion (any confidence), its confidence and the decision behind it."""
		r = self.results.get(tid)
		return {"painted": self.store["tiles"].get(tid), "auto": r["rows"] if self.qualifies(tid) else None,
			"suggest": r.get("rows") if r else None, "conf": r["conf"] if r else None, "note": self.note_of(r),
			"reviewed": tid in self.reviewed}

	# ---- the list: map groups, the unplaced group, the review queue --------------------------------
	def row(self, tid, uses):
		r = self.results.get(tid)
		return {"id": tid, "uses": uses, "conf": r["conf"] if r else None, "px": r["px"] if r else 0,
			"note": self.note_of(r), "painted": tid in self.store["tiles"], "reviewed": tid in self.reviewed}

	def list_view(self):
		"""Group headers: the review queue's counts, every map, then the unplaced tiles."""
		with self.lock:
			self.load_results()
			painted = self.store["tiles"]
			maps = []
			for name, uses in self.map_uses.items():
				maps.append({"id": name, "tiles": len(uses), "qualified": sum(1 for t in uses if self.qualifies(t)),
					"painted": sum(1 for t in uses if t in painted)})
			maps.sort(key=lambda m: (-m["qualified"], m["id"]))
			unplaced = [t for t in self.results if t not in self.placed]
			maps.append({"id": UNPLACED, "tiles": len(unplaced), "qualified": sum(1 for t in unplaced if self.qualifies(t)),
				"painted": sum(1 for t in unplaced if t in painted)})
			queue = self.review_view()
			return {"maps": maps, "review": {"count": len(queue["rows"]), "counts": queue["counts"]},
				"qualify": gc.QUALIFY, "classified": len(self.results)}

	def map_rows(self, name):
		with self.lock:
			self.load_results()
			if name == UNPLACED:
				uses = {t: 0 for t in self.results if t not in self.placed}
			elif name in self.map_uses:
				uses = self.map_uses[name]
			else:
				return None
			rows = [self.row(t, u) for t, u in uses.items()]
			rows.sort(key=lambda r: (not self.qualifies(r["id"]), -r["uses"], -(r["conf"] or 0), r["id"]))
			return {"group": name, "rows": rows}

	def review_view(self):
		"""The queue less what a person dealt with: a tile leaves it once painted or marked reviewed."""
		with self.lock:
			self.load_results()
			rows = []
			for i in self.review_items:
				tid = int(i["id"])
				if tid in self.store["tiles"] or tid in self.reviewed:
					continue
				rows.append(dict(self.row(tid, i["uses"]), reasons=i["reasons"], note=i["note"]))
			counts = {k: sum(1 for r in rows if k in r["reasons"]) for k in ("borderline", "possibly_missing",
				"rare_or_unplaced", "disagreement")}
			return {"group": "review", "rows": rows, "counts": counts}

	# ---- reviewed: the tool's own data, never painted_grass.json -------------------------------------
	def load_reviewed(self):
		if not os.path.isfile(REVIEWED_PATH):
			return set()
		with open(REVIEWED_PATH, encoding="utf-8") as handle:
			return {int(t) for t in json.load(handle).get("reviewed", [])}

	def set_reviewed(self, tid, reviewed):
		with self.lock:
			updated = set(self.reviewed)      # written first, swapped in after: a failed write leaves memory as the disk is
			if reviewed:
				updated.add(tid)
			else:
				updated.discard(tid)
			text = '{{\n\t"version": 1,\n\t"reviewed": {}\n}}\n'.format(json.dumps(sorted(updated)))
			tmp = os.path.join(CACHE_DIR, "grass_reviewed.json.tmp")      # under build/, which the root .gitignore covers
			os.makedirs(CACHE_DIR, exist_ok=True)
			with open(tmp, "w", encoding="utf-8", newline="\n") as handle:
				handle.write(text)
			os.replace(tmp, REVIEWED_PATH)
			self.reviewed = updated
			return sorted(self.reviewed)

	# ---- tiles -------------------------------------------------------------------------------------
	def tile_thumb(self, tid):
		art = self.tile_art.art(tid)
		return None if art is None else png_bytes(art)

	def tile_detail(self, tid):
		with self.lock:
			self.load_results()
			if self.tile_art.art(tid) is None:
				return None
			occurrences, total = [], 0
			# the maps with the most of it first, so the first spot shows the tile in a field of its own kind
			counts = sorted(((self.map_uses[name].get(tid, 0), name) for name in self.maps), reverse=True)
			for count, name in counts:
				if not count:
					break
				total += count
				tiles, _attrs = self.maps[name]
				for y, x in numpy.argwhere(tiles == tid)[:max(0, MAX_OCCURRENCES - len(occurrences))].tolist():
					occurrences.append({"map": name, "x": x, "y": y})
			if not occurrences:
				occurrences.append({"map": UNPLACED, "x": tid, "y": 0})   # the tile alone
			return dict(self.tile_info(tid), id=tid, occurrences=occurrences, placements=total,
				sheet=(tid - 1) // pd.TILES_PER_SHEET)

	# ---- the area ----------------------------------------------------------------------------------
	def frame_meta(self, display_id):
		record = self.frames.get(fd.frame_key(*fd.sheet_cell(display_id)))
		if record is None:
			return None
		return {"w": record["w"], "h": record["h"], "pivot_x": record["pivot_x"], "pivot_y": record["pivot_y"]}

	def footprint_of(self, gid):
		"""The authored footprint tiles ([[dx, dy]]); [] is a walk-over; None = no authored entry (anchor tile only)."""
		entry = self.footprints.entries.get(gid)
		return None if entry is None else entry["tiles"]

	def area(self, name, x, y, radius):
		"""A map area; on the UNPLACED pseudo map, x is a tile id that no map places, shown alone. The page no longer
		loads areas (HB-0826: map_view); kept as the whole-area reference a chunk bake is checked against."""
		with self.lock:
			self.load_results()
			if name == UNPLACED:
				tiles = numpy.array([[x]], numpy.int64)
				x = y = 0
			else:
				tiles, _attrs = self.maps[name]
			height, width = tiles.shape
			radius = max(1, min(MAX_REGION_RADIUS, radius))
			x0, y0 = max(0, x - radius), max(0, y - radius)
			x1, y1 = min(width - 1, x + radius), min(height - 1, y + radius)
			w, h = x1 - x0 + 1, y1 - y0 + 1
			ground = numpy.zeros((h * TILE, w * TILE, 4), numpy.uint8)
			ground[..., 3] = 255
			info = {}
			for ty in range(h):
				for tx in range(w):
					tid = int(tiles[y0 + ty, x0 + tx])
					art = self.tile_art.art(tid)
					if art is not None:
						ground[ty * TILE:(ty + 1) * TILE, tx * TILE:(tx + 1) * TILE] = art
						if tid not in info:
							info[tid] = self.tile_info(tid)
			objects = []
			for d, gid, ox, oy, category in self.by_map.get(name, []):
				if x0 - OBJECT_MARGIN_TILES <= ox <= x1 + OBJECT_MARGIN_TILES and y0 - OBJECT_MARGIN_TILES <= oy <= y1 + OBJECT_MARGIN_BELOW:
					meta = self.frame_meta(d)
					if meta is not None:
						objects.append({"d": d, "gid": gid, "x": ox, "y": oy, "category": category,
							"footprint": self.footprint_of(gid), "frame": meta})
			objects.sort(key=lambda o: (o["y"], o["x"]))      # the client's sort: row, then column (world_draw.cpp:568)
			return {"map": name, "x0": x0, "y0": y0, "w": w, "h": h, "cx": x, "cy": y, "map_size": [width, height],
				"ground": data_uri(ground), "cells": tiles[y0:y1 + 1, x0:x1 + 1].astype(int).flatten().tolist(),
				"tiles": {str(k): v for k, v in info.items()}, "objects": objects}

	# ---- the whole map (HB-0826): the page pans anywhere and streams grass around its view ------------------
	def map_tiles(self, name, tid):
		"""The map's tile grid; on the UNPLACED pseudo map, a 1 x 1 map of tile id tid."""
		if name == UNPLACED:
			return numpy.array([[tid]], numpy.int64)
		return self.maps[name][0]

	def map_view(self, name, tid=0):
		"""Every tile cell, every distinct tile's info and every placed object of a map. The ground is the atlas
		(map_atlas): one 32 px cell per distinct tile id, in `atlas` order, ATLAS_COLUMNS across."""
		with self.lock:
			self.load_results()
			tiles = self.map_tiles(name, tid)
			height, width = tiles.shape
			ids = sorted(int(t) for t in numpy.unique(tiles) if t > 0 and self.tile_art.art(int(t)) is not None)
			objects = []
			for d, gid, ox, oy, category in ([] if name == UNPLACED else self.by_map.get(name, [])):
				meta = self.frame_meta(d)
				if meta is not None:
					objects.append({"d": d, "gid": gid, "x": ox, "y": oy, "category": category,
						"footprint": self.footprint_of(gid), "frame": meta})
			objects.sort(key=lambda o: (o["y"], o["x"]))      # the client's sort: row, then column (world_draw.cpp:568)
			return {"map": name, "w": width, "h": height, "cells": tiles.astype(int).flatten().tolist(),
				"tiles": {str(t): self.tile_info(t) for t in ids}, "objects": objects,
				"atlas": {"columns": ATLAS_COLUMNS, "ids": ids}}

	def map_atlas(self, name, tid=0):
		"""The PNG of map_view's atlas (built once per map and kept: a large map's is a few MB)."""
		key = (name, tid)
		with self.lock:
			if key not in self.atlases:
				tiles = self.map_tiles(name, tid)
				ids = sorted(int(t) for t in numpy.unique(tiles) if t > 0 and self.tile_art.art(int(t)) is not None)
				rows = max(1, -(-len(ids) // ATLAS_COLUMNS))
				sheet = numpy.zeros((rows * TILE, ATLAS_COLUMNS * TILE, 4), numpy.uint8)
				sheet[..., 3] = 255
				for i, t in enumerate(ids):
					ax, ay = (i % ATLAS_COLUMNS) * TILE, (i // ATLAS_COLUMNS) * TILE
					sheet[ay:ay + TILE, ax:ax + TILE] = self.tile_art.art(t)
				if len(self.atlases) >= ATLAS_CACHE_MAPS:
					self.atlases.pop(next(iter(self.atlases)))
				self.atlases[key] = png_bytes(sheet)
			return self.atlases[key]

	def frame_png(self, display_id):
		key = fd.frame_key(*fd.sheet_cell(display_id))
		if key not in self.frames:
			return None
		path = os.path.join(fd.FRAMES_DIR, key + ".png")
		if not os.path.isfile(path):
			return None
		with open(path, "rb") as handle:
			return handle.read()

	# ---- the store -----------------------------------------------------------------------------------
	def load_store(self):
		store = {"tiles": {}, "dense": {}, "look": {}, "review": {}, "queue": [], "displacement": {}}
		if os.path.isfile(STORE_PATH):
			with open(STORE_PATH, encoding="utf-8") as handle:
				raw = json.load(handle)
			for entry in raw.get("tiles", []):
				pd.rows_to_mask(entry["rows"])     # refuse to start on a corrupt file
				store["tiles"][int(entry["id"])] = [r.lower() for r in entry["rows"]]
				if entry.get("dense") is not None:
					pd.rows_to_mask(entry["dense"])
					store["dense"][int(entry["id"])] = [r.lower() for r in entry["dense"]]
			store["look"] = clean_look(raw.get("look", {}))
			for status in REVIEW_STATES:
				for tid in raw.get(status, []):
					store["review"][int(tid)] = status
			store["queue"] = [int(t) for t in raw.get("queue", [])]
			store["displacement"] = clean_displacement(raw.get("object_displacement", {}))
		self.loaded_revision = self.revision()
		return store

	def revision(self):
		try:
			with open(STORE_PATH, "rb") as handle:
				return hashlib.sha256(handle.read()).hexdigest()[:REVISION_HEX_CHARS]
		except FileNotFoundError:
			return EMPTY_REVISION

	def sync_store(self):
		"""Reload the store when the file changed under us (an edit outside the painter): a later save must never
		write back the copy held in memory."""
		if self.revision() != self.loaded_revision:
			self.store = self.load_store()
			log("painted_grass.json changed on disk: reloaded")

	def store_view(self):
		with self.lock:
			self.sync_store()
			return {"tiles": {str(k): v for k, v in self.store["tiles"].items()},
				"dense": {str(k): v for k, v in self.store["dense"].items()}, "look": self.store["look"],
				"review": {str(k): v for k, v in self.store["review"].items()}, "queue": self.store["queue"],
				"displacement": {str(k): v for k, v in self.store["displacement"].items()},
				"revision": self.revision()}

	def check_revision(self, revision):
		self.sync_store()
		if revision != self.revision():
			raise ValueError("painted_grass.json changed in another tab - the page picks it up; try again")

	def save_tiles(self, tiles, revision):
		with self.lock:
			self.check_revision(revision)
			clean, dense = {}, {}
			for entry in tiles:
				tid, rows = entry.get("id"), entry.get("rows")
				if not isinstance(tid, int) or isinstance(tid, bool) or not 0 < tid <= 65535:
					raise ValueError("a tile id is required")
				pd.rows_to_mask(rows)
				clean[tid] = [r.lower() for r in rows]
				# the optional Dense layer: the tile's whole state is sent, so an absent layer means none
				if entry.get("dense") is not None:
					pd.rows_to_mask(entry["dense"])
					dense[tid] = [r.lower() for r in entry["dense"]]
			updated = self.copy_store()
			updated["tiles"].update(clean)
			for tid in clean:
				if tid in dense:
					updated["dense"][tid] = dense[tid]
				else:
					updated["dense"].pop(tid, None)
			self.commit_store(updated)
			return self.revision()

	def clear_tile(self, tid, revision):
		with self.lock:
			self.check_revision(revision)
			updated = self.copy_store()
			updated["tiles"].pop(tid, None)
			updated["dense"].pop(tid, None)
			self.commit_store(updated)
			return self.revision()

	def set_look(self, look, revision):
		with self.lock:
			self.check_revision(revision)
			updated = self.copy_store()
			updated["look"] = clean_look(look)
			self.commit_store(updated)
			return self.revision()

	def set_displacement(self, weights, revision):
		"""weights: the user's whole override map {display id: weight}; an id left out goes back to its seeded default."""
		with self.lock:
			self.check_revision(revision)
			updated = self.copy_store()
			updated["displacement"] = clean_displacement(weights)
			self.commit_store(updated)
			return self.revision()

	def copy_store(self):
		return {"tiles": dict(self.store["tiles"]), "dense": dict(self.store["dense"]), "look": self.store["look"],
			"review": dict(self.store["review"]), "queue": list(self.store["queue"]),
			"displacement": dict(self.store["displacement"])}

	def commit_store(self, updated):
		"""Write first, swap after: a write that raises leaves memory exactly as the disk is."""
		self.write_store(updated)
		self.store = updated

	def write_store(self, store):
		"""Tab indent, no empty lines, LF only (the authored-JSON rule); atomic replace, the old file kept as a .bak.
		The temp file lives under build/ (ignored by the root .gitignore), never beside the tool."""
		review = store["review"]
		look = store["look"]
		body = {"version": STORE_VERSION,
			"accepted": sorted(t for t, s in review.items() if s == "accepted"),
			"rejected": sorted(t for t, s in review.items() if s == "rejected"),
			"queue": store["queue"]}
		# the look: one line for the globals, one line per pass
		globals_ = {k: look[k] for k in sorted(look) if k not in ("passes", "high", "variation")}
		look_lines = ['\t"look": {']
		passes = look.get("passes")
		high = look.get("high")
		variation = look.get("variation")
		look_lines.append('\t\t"globals": {}{}'.format(json.dumps(globals_), "," if passes is not None or high is not None or variation is not None else ""))
		if passes is not None:
			look_lines.append('\t\t"passes": [')
			look_lines.append(",\n".join("\t\t\t" + json.dumps({k: p[k] for k in sorted(p)}) for p in passes))
			look_lines.append("\t\t]" + ("," if high is not None or variation is not None else ""))
		if high is not None:
			look_lines.append('\t\t"high": {}{}'.format(json.dumps({k: high[k] for k in sorted(high)}), "," if variation is not None else ""))
		if variation is not None:
			look_lines.append('\t\t"variation": {}'.format(json.dumps({k: variation[k] for k in sorted(variation)})))
		look_lines.append("\t},")
		displace = ", ".join('"{}": {}'.format(d, json.dumps(w)) for d, w in sorted(store["displacement"].items()))
		lines = ["{", '\t"version": {},'.format(body["version"])] + look_lines + [
			'\t"object_displacement": {{{}}},'.format(displace),
			'\t"accepted": {},'.format(json.dumps(body["accepted"])), '\t"rejected": {},'.format(json.dumps(body["rejected"])),
			'\t"queue": {},'.format(json.dumps(body["queue"])), '\t"tiles": [']

		def tile_line(t):
			extra = ', "dense": {}'.format(json.dumps(store["dense"][t])) if t in store["dense"] else ""
			return '\t\t{{"id": {}, "rows": {}{}}}'.format(t, json.dumps(store["tiles"][t]), extra)
		lines.append(",\n".join(tile_line(t) for t in sorted(store["tiles"])))
		lines += ["\t]", "}"]
		text = "\n".join(line for line in lines if line != "") + "\n"
		os.makedirs(CACHE_DIR, exist_ok=True)
		if os.path.isfile(STORE_PATH):
			shutil.copyfile(STORE_PATH, BAK_PATH)
		tmp = os.path.join(CACHE_DIR, "painted_grass.json.tmp")
		with open(tmp, "w", encoding="utf-8", newline="\n") as handle:
			handle.write(text)
		os.replace(tmp, STORE_PATH)
		self.loaded_revision = self.revision()


def clean_number(key, value, low, high):
	if isinstance(value, bool) or not isinstance(value, (int, float)) or value != value or not low <= value <= high:
		raise ValueError("{} must be a number in [{}, {}]".format(key, low, high))
	return round(float(value), 4)


def clean_high(block):
	"""look.high: the High-quality blade shape. A missing key means its default (client side); only given keys are kept."""
	if not isinstance(block, dict):
		raise ValueError("look.high must be an object")
	out = {}
	for key, value in block.items():
		if key not in HIGH_KEYS:
			raise ValueError("unknown high key '{}'".format(key))
		out[key] = clean_number(key, value, *HIGH_KEYS[key])
	return out


def clean_variation(block):
	"""look.variation: the variation swings. Only given keys are kept; unknown keys are refused."""
	if not isinstance(block, dict):
		raise ValueError("look.variation must be an object")
	out = {}
	for key, value in block.items():
		if key not in VARIATION_KEYS:
			raise ValueError("unknown variation key '{}'".format(key))
		out[key] = clean_number(key, value, *VARIATION_KEYS[key])
	return out


def clean_pass(block):
	if not isinstance(block, dict):
		raise ValueError("a pass must be an object")
	out = {}
	for key, value in block.items():
		if key in PASS_KEYS:
			out[key] = clean_number(key, value, *PASS_KEYS[key])
		elif key in PASS_FLAGS:
			if not isinstance(value, bool):
				raise ValueError("pass {} must be true or false".format(key))
			out[key] = value
		elif key == "mask":
			if value not in PASS_MASKS:
				raise ValueError("pass mask must be one of {}".format(", ".join(PASS_MASKS)))
			out[key] = value
		elif key == "bald_mode":
			if value not in PASS_BALD_MODES:
				raise ValueError("pass bald_mode must be one of {}".format(", ".join(PASS_BALD_MODES)))
			out[key] = value
		elif key == "name":
			if not isinstance(value, str) or not PASS_NAME_RE.match(value):
				raise ValueError("pass name must be 1-24 of a-z, 0-9, _")
			out[key] = value
		else:
			raise ValueError("unknown pass key '{}'".format(key))
	return out


def clean_look(look):
	"""Accepts the page's shape {globals..., passes: [...]}, the file's shape {globals: {...}, passes: [...]}, and the
	first single-pass shape (every key flat), which becomes one pass named normal."""
	if not isinstance(look, dict):
		raise ValueError("look must be an object")
	flat = dict(look.get("globals", {}), **{k: v for k, v in look.items() if k != "globals"})
	out, legacy = {}, {}
	for key, value in flat.items():
		if key == "passes":
			continue
		if key == "high":
			out["high"] = clean_high(value)
		elif key == "variation":
			out["variation"] = clean_variation(value)
		elif key in LOOK_KEYS:
			out[key] = clean_number(key, value, *LOOK_KEYS[key])
		elif key in PASS_KEYS:
			legacy[key] = value
		else:
			raise ValueError("unknown look key '{}'".format(key))
	if "passes" in flat:
		if not isinstance(flat["passes"], list) or len(flat["passes"]) > MAX_PASSES:
			raise ValueError("passes must be a list of at most {}".format(MAX_PASSES))
		out["passes"] = [clean_pass(p) for p in flat["passes"]]
	elif legacy:
		out["passes"] = [clean_pass(dict(legacy, name="normal"))]
	return out


# ---- the shared look presets file (HB-0823): bin/client/dev/grass_look.local.json, written by the Debug client and here ----
# Spec: .claude/design/plans/grass_look_menu.md. Writer rule: re-read, check the revision, change one thing, add 1 to the
# revision, write <file>.painter.tmp and os.replace it over the file. A file that does not parse is never overwritten.
SHARED_PATH = os.path.join(REPO, "bin", "client", "dev", "grass_look.local.json")
SHARED_FORMAT = 1
SHARED_SCRATCH_SUFFIX = ".painter.tmp"     # the client's is .client.tmp: the two writers never share a scratch file
SHARED_NAME_RE = re.compile(r"^[ -~]{1,48}$")
SHARED_CONFLICT = "The file changed outside the painter and was reloaded. Save again to keep your changes."
LOOK_BLOCKS = ("passes", "high", "variation")


class shared_error(Exception):
	"""The shared file cannot be read as the spec's format; saving stays off until it is fixed by hand."""


def to_file_look(flat):
	"""A cleaned flat look -> the file's shape {globals, high, passes, variation}, keys sorted like the client writes them."""
	out = {"globals": {k: flat[k] for k in sorted(flat) if k not in LOOK_BLOCKS}}
	if "high" in flat:
		out["high"] = {k: flat["high"][k] for k in sorted(flat["high"])}
	if "passes" in flat:
		out["passes"] = [{k: p[k] for k in sorted(p)} for p in flat["passes"]]
	if "variation" in flat:
		out["variation"] = {k: flat["variation"][k] for k in sorted(flat["variation"])}
	return out


class shared_looks:
	def __init__(self, path):
		self.path = path
		self.lock = threading.RLock()

	def stamp(self):
		"""[mtime_ns, size] of the file, or None when it is absent: what the page polls to notice a change."""
		try:
			info = os.stat(self.path)
		except OSError:
			return None
		return [info.st_mtime_ns, info.st_size]

	def load_raw(self):
		"""The parsed file, checked against the spec; None when absent; shared_error when unreadable."""
		try:
			with open(self.path, encoding="utf-8") as handle:
				raw = json.load(handle)
		except FileNotFoundError:
			return None
		except (OSError, ValueError) as error:
			raise shared_error("grass_look.local.json does not parse: {}".format(error))
		try:
			if not isinstance(raw, dict) or raw.get("format") != SHARED_FORMAT:
				raise ValueError("format is not {}".format(SHARED_FORMAT))
			if not is_count(raw.get("revision")) or not isinstance(raw.get("active"), int) or isinstance(raw.get("active"), bool):
				raise ValueError("revision or active is not an integer")
			clean_look(raw.get("base"))
			if not isinstance(raw.get("presets"), list):
				raise ValueError("presets is not a list")
			for preset in raw["presets"]:
				if not isinstance(preset, dict) or not isinstance(preset.get("name"), str):
					raise ValueError("a preset has no name")
				if not isinstance(preset.get("look"), dict) or "globals" not in preset["look"] or "passes" not in preset["look"]:
					raise ValueError("preset '{}' has no globals and passes".format(preset["name"]))
				clean_look(preset["look"])
		except ValueError as error:
			raise shared_error("grass_look.local.json is not in the shared format: {}".format(error))
		return raw

	def view(self, store_look):
		"""What the page needs: presets as flat looks (the page's shape), the active index, the revision, base drift."""
		with self.lock:
			stamp = self.stamp()
			try:
				raw = self.load_raw()
			except shared_error as error:
				return {"present": True, "error": str(error), "stamp": stamp, "revision": None, "active": 0, "presets": [], "drift": False}
			if raw is None or not raw["presets"]:
				return {"present": False, "error": None, "stamp": stamp, "revision": 0 if raw is None else raw["revision"],
					"active": 0, "presets": [], "drift": False}
			active = raw["active"] if 0 <= raw["active"] < len(raw["presets"]) else 0
			return {"present": True, "error": None, "stamp": stamp, "revision": raw["revision"], "active": active,
				"presets": [{"name": p["name"], "look": clean_look(p["look"])} for p in raw["presets"]],
				"drift": clean_look(raw["base"]) != store_look}

	def change(self, revision, base_look, edit):
		"""The writer rule: edit(raw) makes exactly one change to the state just read from disk."""
		with self.lock:
			raw = self.load_raw()
			if raw is None:      # missing: a new file (revision starts at 1, base is the archive's look)
				raw = {"format": SHARED_FORMAT, "revision": 0, "active": 0, "base": to_file_look(base_look), "presets": []}
			elif raw["revision"] != revision:
				raise ValueError(SHARED_CONFLICT)
			edit(raw)
			raw["revision"] += 1
			text = json.dumps(raw, indent="\t") + "\n"
			os.makedirs(os.path.dirname(self.path), exist_ok=True)
			tmp = self.path + SHARED_SCRATCH_SUFFIX
			with open(tmp, "w", encoding="utf-8", newline="\n") as handle:
				handle.write(text)
			os.replace(tmp, self.path)
			return raw["revision"]

	def set_active(self, index, revision, base_look):
		def edit(raw):
			if not is_count(index) or index >= len(raw["presets"]):
				raise ValueError("no such preset")
			raw["active"] = index
		return self.change(revision, base_look, edit)

	def save_preset(self, index, look, revision, base_look):
		cleaned = to_file_look(clean_look(look))

		def edit(raw):
			if not is_count(index) or index >= len(raw["presets"]):
				raise ValueError("no such preset")
			raw["presets"][index]["look"] = cleaned
		return self.change(revision, base_look, edit)

	def add_preset(self, name, look, revision, base_look):
		cleaned = to_file_look(clean_look(look))
		if not isinstance(name, str) or not SHARED_NAME_RE.fullmatch(name) or not name.strip():
			raise ValueError("a preset name is 1-48 printable ASCII characters")

		def edit(raw):
			if any(p["name"].lower() == name.lower() for p in raw["presets"]):
				raise ValueError("a preset with that name exists")
			raw["presets"].append({"name": name, "look": cleaned})
			raw["active"] = len(raw["presets"]) - 1
		return self.change(revision, base_look, edit)


def is_count(value):
	return isinstance(value, int) and not isinstance(value, bool) and value >= 0
