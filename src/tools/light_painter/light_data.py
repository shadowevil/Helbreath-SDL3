"""Data layer of the light painter (HB-0720, plan sect. 4).

Reads: the object art and placements (footprint editor's footprint_data: hb_world SELECT only, seed fallback), the tile
art and compiled maps (water painter's painter_data), data/light_emitters.json, data/map_environments.json and
data/object_animations.json out of tiles.hba (through hbacli, read only). Writes only: painted_lights.json beside this
script, the exported light_emitters.json under build/light_painter/, and the live-reload copy under bin/client/dev/.
No .hba is ever written here (phase 3 belongs to client-assets).
"""

import base64
import hashlib
import io
import json
import os
import subprocess
import sys
import threading
import time

import numpy
from PIL import Image
from scipy import ndimage

TOOL_DIR = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(TOOL_DIR, "..", "..", ".."))
sys.path.insert(0, TOOL_DIR)
sys.path.insert(0, os.path.join(REPO, "src", "tools", "water_painter"))
sys.path.insert(0, os.path.join(REPO, "src", "tools", "footprint_editor"))
import light_export as le  # noqa: E402
import painter_data as pd  # noqa: E402 - tile art, load_map
import footprint_data as fd  # noqa: E402 - object art, world placements

CACHE_DIR = os.path.join(REPO, "build", "light_painter")
STORE_PATH = os.path.join(TOOL_DIR, "painted_lights.json")
EXPORT_PATH = os.path.join(CACHE_DIR, "light_emitters.json")
LIVE_PATH = os.path.join(REPO, "bin", "client", "dev", "light_emitters.json")   # the FROZEN live-reload path
BAK_PATH = os.path.join(CACHE_DIR, "painted_lights.json.bak")
LIVE_ALLOWED = True            # False for an instance run on another --store, unless --allow-live
TILES_HBA = pd.TILES_HBA
HBACLI_DEFAULT = pd.HBACLI_DEFAULT
HBACLI_ENV = pd.HBACLI_ENV
HBACLI_TIMEOUT_SECONDS = 60
REVISION_HEX_CHARS = 16            # length of the drafts revision (a truncated sha256 of the store file)
EMPTY_REVISION = "empty"
REPLACE_RETRIES = 5                  # os.replace can fail for a moment while the client has the file open
REPLACE_RETRY_SECONDS = 0.05

# the shared caches are redirected so this tool never writes into another tool's build folder
pd.CACHE_DIR = CACHE_DIR
fd.CACHE_DIR = CACHE_DIR
fd.FRAMES_DIR = os.path.join(CACHE_DIR, "frames")
fd.FRAMES_INDEX = os.path.join(CACHE_DIR, "frames.json")

TILE = 32
STORE_VERSION = 1
MAX_LIGHTS_PER_FIXTURE = 8
MAX_OCCURRENCES = 400
MAX_STRAYS = 300
MAX_REGION_RADIUS = 17
MAX_VALUE = 100000.0
FLAG_BLOCKED, FLAG_WATER = 0x01, 0x04
# the glow test of the finder (build/lighting_candidates/halos.py): a bright, warm-but-not-saturated pixel
HALO_LUM, HALO_WARM_MIN, HALO_WARM_MAX = 165, 8, 140
LUMA = numpy.array([0.299, 0.587, 0.114])
TEST_MAPS = ["default", "aresden", "elvine", "godh", "inferniaa"]   # where an unplaced object is shown
TEST_SPOTS_PER_MAP = 1

# the queue: object fixtures by display id, tile clusters by letter (plan sect. 2). Crystals get no light (decision 14),
# the lit windows wait for phase 4, and toh1 clusters F and G are left as painted.
OBJECT_GROUPS = [
	("lamps (authored)", [480, 583]),
	("braziers", [725, 727, 728]),
	("dungeon fire stands", [143, 288, 289, 637, 646, 879, 911]),
]
CLUSTER_GROUP = "dungeon wall lamps"
CLUSTERS = [
	("A", "torch on rock", [9475, 9476, 9496, 9497]),
	("B", "lamp on brick", [15808, 15809, 15817, 15818]),
	("C", "lamp on brick", [15728, 15735, 15736]),
	("D", "torch on stone wall", [38125, 38126, 38127, 38161, 38162, 38163, 38200, 38201, 38202, 38248, 38249, 38296, 38297]),
	("E", "torch on stone wall", [38167, 38168, 38205, 38206, 38207]),
	("H", "green lamp on brick", [39134, 39135, 39136, 39185, 39186]),
	("I", "green lamp on brick", [39139, 39140, 39189, 39190, 39233]),
]
CAMPFIRE_GROUP_NAME = "campfire"
CAMPFIRE_IDS = [1038]
ADDED_GROUP = "added by id"
BROWSE_GROUP = "browse"
MAX_SEARCH_ROWS = 150


def configure_store(path, allow_live):
	"""Point this process at another drafts file (a test instance): its export and backup sit beside it under their own
	names, and check-in to the live path is refused unless allow_live. The default store keeps the default paths."""
	global STORE_PATH, EXPORT_PATH, BAK_PATH, LIVE_ALLOWED
	if os.path.normcase(os.path.realpath(path)) == os.path.normcase(os.path.realpath(STORE_PATH)):
		return
	STORE_PATH = path
	EXPORT_PATH = path + ".export.json"
	BAK_PATH = path + ".bak"
	LIVE_ALLOWED = allow_live


def log(text):
	print(text, flush=True)


tmp_counter = 0
tmp_lock = threading.Lock()


def read_jsonc(text):
	return json.loads(le.strip_comments(text))


class light_model:
	def __init__(self, hbacli, source="auto"):
		if not os.path.isfile(hbacli):
			raise SystemExit("hbacli not found: {} (pass --hbacli or set {})".format(hbacli, HBACLI_ENV))
		self.hbacli = hbacli
		self.lock = threading.RLock()
		os.makedirs(CACHE_DIR, exist_ok=True)
		self.base_text = self.read_archive_text("data/light_emitters.json")
		self.base_error = ""
		self.base_entries = {}
		try:
			self.base_entries = {key: entry for key, entry in le.client_parse(self.base_text)}
		except le.export_error as error:
			self.base_error = str(error)
			log("WARNING: the archive's light_emitters.json does not parse by the client's rules: {}".format(error))
		env = read_jsonc(self.read_archive_text("data/map_environments.json"))
		self.indoor = set(env.get("indoor_maps", []))
		self.dungeon = set(env.get("dungeon_maps", []))
		self.animations = {}
		for node in read_jsonc(self.read_archive_text("data/object_animations.json")).get("animations", []):
			if node.get("sheet") == "objects" and node.get("first_frame") is None:
				self.animations[int(node["display_id"])] = {"frame_count": int(node.get("frame_count", 1)),
					"fps": float(node.get("fps", 1.0))}
		self.world = fd.load_world(source)
		log("world: {}".format(self.world.source))
		self.maps = {}
		for name in sorted(os.listdir(pd.MAPS_DIR)):
			if name.endswith(".map"):
				self.maps[name[:-4]] = pd.load_map(os.path.join(pd.MAPS_DIR, name))
		self.index_placements()
		self.fixtures = self.define_fixtures()
		self.dynamic = {}
		self.tile_use_cache = None
		wanted = {row["display_id"] for row in self.world.catalog.values()}
		for fixture in self.fixtures.values():
			wanted.update(fixture.get("frame_ids", []))
		self.frames = fd.load_art(wanted, hbacli)
		log("art: {} object frame(s)".format(len(self.frames)))
		self.tile_art = pd.tile_art_cache(hbacli)
		self.scan_clusters()
		self.store = self.load_store()

	# ---- archive reads -------------------------------------------------------------------------------
	def read_archive_text(self, entry):
		return read_archive_text(entry, self.hbacli)

	# ---- placements ----------------------------------------------------------------------------------
	def index_placements(self):
		"""display_id -> [(map, x, y)] (indoor maps left out), and map -> [(display_id, x, y)] for the area editor."""
		self.by_display = {}
		self.by_display_all = {}     # indoor maps included: the browse catalogue lists every placed object
		self.placed = {}             # display_id -> {"category": n, "count": n}
		self.by_map = {}
		self.indoor_counts = {}
		for catalog_id, spawns in self.world.spawns.items():
			row = self.world.catalog.get(catalog_id)
			if row is None:
				continue
			display_id = row["display_id"]
			for map_id, x, y in spawns:
				name = self.world.maps.get(map_id)
				if name is None or name not in self.maps:
					continue
				self.by_map.setdefault(name, []).append((display_id, x, y))
				self.by_display_all.setdefault(display_id, []).append((name, x, y))
				info = self.placed.setdefault(display_id, {"category": row["category"], "count": 0})
				info["count"] += 1
				if name in self.indoor:
					self.indoor_counts[display_id] = self.indoor_counts.get(display_id, 0) + 1
				else:
					self.by_display.setdefault(display_id, []).append((name, x, y))
		for placed in list(self.by_display.values()) + list(self.by_display_all.values()):
			placed.sort()

	# ---- the fixture catalogue -----------------------------------------------------------------------
	def object_fixture(self, display_id, group):
		animation = self.animations.get(display_id)
		count = animation["frame_count"] if animation else 1
		return {"key": "object:{}".format(display_id), "kind": "object", "group": group,
			"label": "object {}".format(display_id), "display_id": display_id, "frame_count": count,
			"fps": animation["fps"] if animation else 0.0, "frame_ids": [display_id + i for i in range(count)]}

	def define_fixtures(self):
		fixtures = {}
		for group, ids in OBJECT_GROUPS:
			for display_id in ids:
				fixtures["object:{}".format(display_id)] = self.object_fixture(display_id, group)
		for letter, note, ids in CLUSTERS:
			fixtures["cluster:" + letter] = {"key": "cluster:" + letter, "kind": "cluster", "group": CLUSTER_GROUP,
				"label": "cluster {} ({})".format(letter, note), "letter": letter, "note": note, "tile_ids": ids}
		for display_id in CAMPFIRE_IDS:
			fixtures["object:{}".format(display_id)] = self.object_fixture(display_id, CAMPFIRE_GROUP_NAME)
		return fixtures

	def fixture_for(self, key):
		"""A queue fixture, or one made on demand for any placed object (object:<display id>) or tile (tile:<id>)."""
		fixture = self.fixtures.get(key)
		if fixture is not None:
			return fixture
		kind, _sep, rest = key.partition(":")
		if not rest.isdigit():
			return None
		number = int(rest)
		if kind == "object" and number in self.placed:
			fixture = self.object_fixture(number, BROWSE_GROUP)
			info = self.placed[number]
			fixture["label"] = "object {} ({})".format(number, fd.CATEGORY_NAMES.get(info["category"], "?"))
		elif kind == "tile" and 0 < number <= le.MAX_ID:
			fixture = {"key": key, "kind": "tile", "group": BROWSE_GROUP, "tile_ids": [number], "note": "",
				"label": "tile {} (sheet {})".format(number, (number - 1) // pd.TILES_PER_SHEET)}
		else:
			return None
		self.dynamic[key] = fixture
		return fixture

	def ensure_added_fixtures(self):
		for display_id in self.store["extra_objects"]:
			key = "object:{}".format(display_id)
			if key not in self.fixtures:
				self.fixtures[key] = self.object_fixture(display_id, ADDED_GROUP)
				missing = [i for i in self.fixtures[key]["frame_ids"] if fd.frame_key(*fd.sheet_cell(i)) not in self.frames]
				if missing:
					try:
						wanted = self.frames_display_ids()
						for fixture in self.fixtures.values():
							wanted.update(fixture.get("frame_ids", []))
						self.frames = fd.load_art(wanted, self.hbacli)
					except Exception as error:  # noqa: BLE001 - the fixture just shows no art
						log("art for {} unavailable: {}".format(display_id, error))

	def frames_display_ids(self):
		return {row["display_id"] for row in self.world.catalog.values()}

	# ---- the tile clusters ---------------------------------------------------------------------------
	def glow_px(self, tile_id):
		art = self.tile_art.art(tile_id)
		if art is None:
			return 0
		rgb = art[..., :3].astype(float)
		lum = rgb @ LUMA
		warm = rgb[..., 0] - rgb[..., 2]
		return int(((art[..., 3] >= 128) & (lum >= HALO_LUM) & (warm >= HALO_WARM_MIN) & (warm <= HALO_WARM_MAX)).sum())

	def scan_clusters(self):
		"""Every placed instance of each cluster (8-connected cells holding any of its tile ids, indoor maps skipped),
		the per-tile counts for the anchor check, and a suggested anchor."""
		self.clusters = {}
		outdoor = [(name, tiles) for name, (tiles, _a) in self.maps.items() if name not in self.indoor]
		structure = numpy.ones((3, 3), bool)
		for letter, note, ids in CLUSTERS:
			wanted = set(ids)
			instances = []
			totals = {i: 0 for i in ids}
			for name, tiles in outdoor:
				mask = numpy.isin(tiles, ids)
				if not mask.any():
					continue
				labels, count = ndimage.label(mask, structure=structure)
				for index, box in enumerate(ndimage.find_objects(labels), start=1):
					ys, xs = numpy.nonzero(labels[box] == index)
					cells = [(int(x) + box[1].start, int(y) + box[0].start, int(tiles[int(y) + box[0].start, int(x) + box[1].start]))
						for y, x in zip(ys, xs)]
					present = {c[2] for c in cells}
					for cell in cells:
						totals[cell[2]] += 1
					instances.append({"map": name, "x0": min(c[0] for c in cells), "y0": min(c[1] for c in cells),
						"x1": max(c[0] for c in cells), "y1": max(c[1] for c in cells), "cells": cells,
						"full": present == wanted})
			instances.sort(key=lambda i: (not i["full"], i["map"], i["y0"], i["x0"]))
			full = [i for i in instances if i["full"]]
			reference = full[0] if full else (instances[0] if instances else None)
			stats = []
			for tile_id in ids:
				in_full = sum(1 for i in full for c in i["cells"] if c[2] == tile_id)
				per_instance = max((sum(1 for c in i["cells"] if c[2] == tile_id) for i in full), default=0)
				stats.append({"tile_id": tile_id, "total": totals[tile_id], "in_full": in_full,
					"outside": totals[tile_id] - in_full, "per_instance": per_instance, "glow_px": self.glow_px(tile_id)})
			self.clusters[letter] = {"instances": instances, "stats": stats, "reference": reference,
				"suggested": self.suggest_anchor(stats)}

	@staticmethod
	def suggest_anchor(stats):
		"""The tile that appears once per cluster and only inside it (never the repeated tile); of those, the one with
		the most lamp glow holds the flame."""
		pool = [s for s in stats if s["per_instance"] == 1 and s["outside"] == 0] \
			or [s for s in stats if s["per_instance"] == 1] or list(stats)
		best = max(pool, key=lambda s: (s["glow_px"], -s["outside"]))
		return best["tile_id"] if best else None

	def strays(self, letter, anchor):
		"""Cells holding the anchor tile that sit outside a full cluster: each would light a spot with no lamp."""
		cluster = self.clusters[letter]
		inside = {(i["map"], c[0], c[1]) for i in cluster["instances"] if i["full"] for c in i["cells"]}
		found = []
		for i in cluster["instances"]:
			for x, y, tile_id in i["cells"]:
				if tile_id == anchor and (i["map"], x, y) not in inside:
					found.append({"map": i["map"], "tile_x": x, "tile_y": y})
		return found[:MAX_STRAYS]

	# ---- reads for the UI ----------------------------------------------------------------------------
	def spot_near_centre(self, name):
		tiles, attrs = self.maps[name]
		height, width = tiles.shape
		cx, cy = width // 2, height // 2
		for radius in range(0, max(width, height)):
			for dy in range(-radius, radius + 1):
				for dx in range(-radius, radius + 1):
					x, y = cx + dx, cy + dy
					if 6 <= x < width - 6 and 6 <= y < height - 6 and max(abs(dx), abs(dy)) == radius:
						around = attrs[y - 3:y + 4, x - 3:x + 4]
						if not (around & (FLAG_BLOCKED | FLAG_WATER)).any():
							return x, y
		return cx, cy

	def summary(self):
		with self.lock:
			self.ensure_added_fixtures()
			groups = []
			order = []
			for fixture in self.fixtures.values():
				if fixture["group"] not in order:
					order.append(fixture["group"])
			for group in order:
				items = []
				for fixture in (f for f in self.fixtures.values() if f["group"] == group):
					row = {"key": fixture["key"], "label": fixture["label"], "kind": fixture["kind"]}
					if fixture["kind"] == "object":
						row["placements"] = len(self.by_display.get(fixture["display_id"], []))
						row["indoor_ignored"] = self.indoor_counts.get(fixture["display_id"], 0)
						row["archive"] = ("object_id", fixture["display_id"]) in self.base_entries
						row["archive_lights"] = self.archive_lights(fixture)
						row["has_art"] = fd.frame_key(*fd.sheet_cell(fixture["display_id"])) in self.frames
					else:
						cluster = self.clusters[fixture["letter"]]
						row["placements"] = sum(1 for i in cluster["instances"] if i["full"])
						row["partial"] = sum(1 for i in cluster["instances"] if not i["full"])
						row["maps"] = sorted({i["map"] for i in cluster["instances"] if i["full"]})
						row["archive"] = any(("tile_id", t) in self.base_entries for t in fixture["tile_ids"])
						row["archive_lights"] = self.archive_lights(fixture)
						row["has_art"] = True
					items.append(row)
				groups.append({"group": group, "items": items})
			return {"groups": groups, "store": self.store_view(), "base_error": self.base_error,
				"export_path": os.path.relpath(EXPORT_PATH, REPO).replace("\\", "/"),
				"live_path": os.path.relpath(LIVE_PATH, REPO).replace("\\", "/"),
				"world": self.world.source, "dungeon_maps": sorted(self.dungeon), "indoor_count": len(self.indoor)}

	def archive_lights(self, fixture, anchor=None):
		if fixture["kind"] == "object":
			entry = self.base_entries.get(("object_id", fixture["display_id"]))
		else:
			entry = None
			for tile_id in ([anchor] if anchor else fixture["tile_ids"]):
				entry = entry or self.base_entries.get(("tile_id", tile_id))
		return entry["lights"] if entry else None

	def frame_meta(self, display_id):
		record = self.frames.get(fd.frame_key(*fd.sheet_cell(display_id)))
		if record is None:
			return None
		return {"w": record["w"], "h": record["h"], "pivot_x": record["pivot_x"], "pivot_y": record["pivot_y"]}

	def detail(self, key):
		with self.lock:
			self.ensure_added_fixtures()
			fixture = self.fixture_for(key)
			if fixture is None:
				return None
			out = {"key": key, "kind": fixture["kind"], "label": fixture["label"], "group": fixture["group"]}
			if fixture["kind"] == "tile":
				return self.tile_detail(fixture, out)
			if fixture["kind"] == "object":
				placed = self.by_display_all.get(fixture["display_id"], [])
				occurrences = [{"map": m, "x": x, "y": y, "virtual": False, "indoor": m in self.indoor}
					for m, x, y in placed[:MAX_OCCURRENCES]]
				if not occurrences:
					for name in [n for n in TEST_MAPS if n in self.maps and n not in self.indoor][:TEST_SPOTS_PER_MAP * len(TEST_MAPS)]:
						x, y = self.spot_near_centre(name)
						occurrences.append({"map": name, "x": x, "y": y, "virtual": True})
				out.update({"display_id": fixture["display_id"], "frame_count": fixture["frame_count"],
					"fps": fixture["fps"], "frame_ids": fixture["frame_ids"],
					"frames": {str(i): self.frame_meta(i) for i in fixture["frame_ids"]},
					"occurrences": occurrences, "placements": len(placed),
					"indoor_ignored": 0,
					"archive_lights": self.archive_lights(fixture)})
			else:
				cluster = self.clusters[fixture["letter"]]
				ref = cluster["reference"]
				occurrences = [{"map": i["map"], "x0": i["x0"], "y0": i["y0"], "x1": i["x1"], "y1": i["y1"],
					"cells": i["cells"], "full": i["full"]} for i in cluster["instances"][:MAX_OCCURRENCES]]
				out.update({"tile_ids": fixture["tile_ids"], "note": fixture["note"], "occurrences": occurrences,
					"stats": cluster["stats"], "suggested_anchor": cluster["suggested"],
					"placements": sum(1 for i in cluster["instances"] if i["full"]),
					"reference": {"map": ref["map"], "x0": ref["x0"], "y0": ref["y0"], "x1": ref["x1"], "y1": ref["y1"]} if ref else None,
					"archive_lights": self.archive_lights(fixture)})
			return out

	# ---- the browse catalogue (lazy: nothing here runs at startup) -----------------------------------
	def map_order(self):
		"""Dungeon maps first, then indoor maps, then the rest (map_environments.json)."""
		names = sorted(self.maps)
		return ([n for n in names if n in self.dungeon] + [n for n in names if n in self.indoor and n not in self.dungeon]
			+ [n for n in names if n not in self.dungeon and n not in self.indoor])

	def map_tag(self, name):
		return " (dungeon)" if name in self.dungeon else " (indoor)" if name in self.indoor else ""

	def tile_use(self):
		"""tile id -> {map: uses}, built once on first use."""
		if self.tile_use_cache is None:
			use = {}
			for name, (tiles, _attrs) in self.maps.items():
				ids, counts = numpy.unique(tiles, return_counts=True)
				for tile_id, count in zip(ids.tolist(), counts.tolist()):
					if tile_id > 0:
						use.setdefault(tile_id, {})[name] = count
			self.tile_use_cache = use
		return self.tile_use_cache

	def browse(self):
		"""The collapsed group headers: object categories, then one group per map."""
		with self.lock:
			counts = {}
			for info in self.placed.values():
				counts[info["category"]] = counts.get(info["category"], 0) + 1
			groups = []
			# buildings first: they span the object and tile layers, so they are the likeliest wanted
			for category in sorted(counts, key=lambda c: (c != 2, c)):
				groups.append({"id": "objcat:{}".format(category), "kind": "objects",
					"label": "{} objects".format(fd.CATEGORY_NAMES.get(category, "category {}".format(category))), "count": counts[category]})
			use = self.tile_use()
			per_map = {}
			for tile_id, maps in use.items():
				for name in maps:
					per_map[name] = per_map.get(name, 0) + 1
			for name in self.map_order():
				groups.append({"id": "tiles:{}".format(name), "kind": "tiles", "label": "tiles: {}{}".format(name, self.map_tag(name)),
					"count": per_map.get(name, 0)})
			return {"groups": groups}

	def object_row(self, display_id):
		info = self.placed[display_id]
		return {"key": "object:{}".format(display_id), "kind": "object", "id": display_id, "count": info["count"],
			"label": "object {}".format(display_id), "category": fd.CATEGORY_NAMES.get(info["category"], "?"),
			"thumb": "/api/frame/{}.png".format(display_id)}

	def tile_row(self, tile_id, uses, map_name=None):
		return {"key": "tile:{}".format(tile_id), "kind": "tile", "id": tile_id, "count": uses, "map": map_name,
			"label": "tile {}".format(tile_id), "sheet": (tile_id - 1) // pd.TILES_PER_SHEET,
			"thumb": "/api/tilethumb/{}.png".format(tile_id)}

	def browse_group(self, group_id):
		with self.lock:
			kind, _sep, rest = group_id.partition(":")
			if kind == "objcat" and rest.isdigit():
				rows = [self.object_row(d) for d, info in self.placed.items() if info["category"] == int(rest)]
				rows.sort(key=lambda r: (-r["count"], r["id"]))
				return {"rows": rows}
			if kind == "tiles" and rest in self.maps:
				tiles, _attrs = self.maps[rest]
				ids, counts = numpy.unique(tiles, return_counts=True)
				rows = [self.tile_row(i, c, rest) for i, c in zip(ids.tolist(), counts.tolist()) if i > 0]
				rows.sort(key=lambda r: (r["sheet"], -r["count"], r["id"]))
				return {"rows": rows}
			return None

	def search(self, query):
		"""Rows whose id, label, category, sheet or map name contain every word of the query."""
		words = [w for w in query.lower().split() if w]
		if not words:
			return {"rows": []}
		with self.lock:
			rows = []
			for display_id, info in self.placed.items():
				category = fd.CATEGORY_NAMES.get(info["category"], "?")
				text = "object {} {} {}".format(display_id, category, "objects")
				if all(w in text for w in words):
					rows.append(self.object_row(display_id))
			rows.sort(key=lambda r: (-r["count"], r["id"]))
			rows = rows[:MAX_SEARCH_ROWS]
			tiles = []
			for tile_id, maps in self.tile_use().items():
				text = "tile {} sheet {} {}".format(tile_id, (tile_id - 1) // pd.TILES_PER_SHEET, " ".join(maps))
				if all(w in text for w in words):
					tiles.append(self.tile_row(tile_id, sum(maps.values())))
			tiles.sort(key=lambda r: (-r["count"], r["id"]))
			return {"rows": rows + tiles[:MAX_SEARCH_ROWS]}

	def tile_thumb(self, tile_id):
		art = self.tile_art.art(tile_id)
		if art is None:
			return None
		buf = io.BytesIO()
		Image.fromarray(numpy.ascontiguousarray(art), "RGBA").save(buf, "PNG")
		return buf.getvalue()

	def tile_detail(self, fixture, out):
		"""A single-tile fixture: every cell holding the tile, dungeon and indoor maps first."""
		tile_id = fixture["tile_ids"][0]
		occurrences = []
		total = 0
		for name in self.map_order():
			tiles, _attrs = self.maps[name]
			for y, x in numpy.argwhere(tiles == tile_id).tolist():
				total += 1
				if len(occurrences) < MAX_OCCURRENCES:
					occurrences.append({"map": name, "x0": x, "y0": y, "x1": x, "y1": y, "cells": [[x, y, tile_id]],
						"full": True, "indoor": name in self.indoor})
		out.update({"tile_ids": [tile_id], "note": "", "occurrences": occurrences, "placements": total,
			"stats": [{"tile_id": tile_id, "total": total, "in_full": total, "outside": 0, "per_instance": 1,
				"glow_px": self.glow_px(tile_id)}],
			"suggested_anchor": tile_id, "reference": None,
			"archive_lights": self.archive_lights(fixture)})
		return out

	def strays_for(self, letter, anchor):
		with self.lock:
			if letter not in self.clusters:
				return None
			return self.strays(letter, anchor)

	def area(self, name, x, y, radius):
		with self.lock:
			tiles, attrs = self.maps[name]
			height, width = tiles.shape
			radius = max(1, min(MAX_REGION_RADIUS, radius))
			x0, y0 = max(0, x - radius), max(0, y - radius)
			x1, y1 = min(width - 1, x + radius), min(height - 1, y + radius)
			w, h = x1 - x0 + 1, y1 - y0 + 1
			ground = Image.new("RGBA", (w * TILE, h * TILE), (24, 24, 28, 255))
			for ty in range(h):
				for tx in range(w):
					art = self.tile_art.art(int(tiles[y0 + ty, x0 + tx]))
					if art is not None:
						ground.alpha_composite(Image.fromarray(numpy.ascontiguousarray(art), "RGBA"), (tx * TILE, ty * TILE))
			buf = io.BytesIO()
			ground.save(buf, "PNG")
			margin = 6   # tall objects reach into the region from below and beside
			objects = [{"d": d, "x": ox, "y": oy} for d, ox, oy in self.by_map.get(name, [])
				if x0 - margin <= ox <= x1 + margin and y0 - margin <= oy <= y1 + margin + 4]
			objects.sort(key=lambda o: (o["y"], o["x"]))
			wanted = {o["d"] for o in objects}
			for d in list(wanted):
				wanted.update(range(d, d + self.animations.get(d, {"frame_count": 1})["frame_count"]))
			for fixture in self.fixtures.values():
				if fixture["kind"] == "object":
					wanted.update(fixture["frame_ids"])
			return {"map": name, "x0": x0, "y0": y0, "w": w, "h": h, "indoor": name in self.indoor,
				"dungeon": name in self.dungeon,
				"ground": "data:image/png;base64," + base64.b64encode(buf.getvalue()).decode("ascii"),
				"objects": objects, "cells": tiles[y0:y1 + 1, x0:x1 + 1].astype(int).flatten().tolist(),
				"blocked": (attrs[y0:y1 + 1, x0:x1 + 1] & FLAG_BLOCKED).astype(int).flatten().tolist(),
				"frames": {str(d): self.frame_meta(d) for d in sorted(wanted) if self.frame_meta(d)},
				"animations": {str(d): a for d, a in self.animations.items() if d in wanted}}

	def frame_png(self, display_id):
		key = fd.frame_key(*fd.sheet_cell(display_id))
		if key not in self.frames:
			return None
		path = os.path.join(fd.FRAMES_DIR, key + ".png")
		if not os.path.isfile(path):
			return None
		with open(path, "rb") as handle:
			return handle.read()

	# ---- the painter's own store ---------------------------------------------------------------------
	def load_store(self):
		store = {"extra_objects": [], "fixtures": {}, "exported_keys": []}
		if os.path.isfile(STORE_PATH):
			with open(STORE_PATH, encoding="utf-8") as handle:
				raw = json.load(handle)
			store["extra_objects"] = [int(i) for i in raw.get("extra_objects", [])]
			store["fixtures"] = {str(k): v for k, v in raw.get("fixtures", {}).items()}
			store["exported_keys"] = [list(k) for k in raw.get("exported_keys", [])]
		return store

	def store_view(self):
		return {"extra_objects": self.store["extra_objects"], "fixtures": self.store["fixtures"],
			"revision": self.revision()}

	def revision(self):
		"""The drafts revision: a truncated sha256 of the store file's bytes ('empty' when absent). It lives in the file's
		content, so it survives a restart and adds no field to the user's file."""
		try:
			with open(STORE_PATH, "rb") as handle:
				return hashlib.sha256(handle.read()).hexdigest()[:REVISION_HEX_CHARS]
		except FileNotFoundError:
			return EMPTY_REVISION

	def check_revision(self, revision):
		"""Refuse a write from a page that did not see the current drafts (a stale tab, or an old page with no revision)."""
		if revision != self.revision():
			raise ValueError("drafts changed in another tab - reload the page")

	def add_extra_object(self, display_id, revision):
		with self.lock:
			self.check_revision(revision)
			self.store["extra_objects"] = sorted(set(self.store["extra_objects"]) | {display_id})
			self.write_store()

	def save_store(self, extra_objects, fixtures, revision=None):
		"""Replace the drafts (validated); exported_keys is the exporter's, never the page's. A stale revision is refused
		(ValueError). Returns the new revision, read inside the lock."""
		with self.lock:
			self.check_revision(revision)
			clean = {}
			for key, draft in fixtures.items():
				clean[key] = clean_draft(key, draft)
			self.store["extra_objects"] = sorted({int(i) for i in extra_objects})
			self.store["fixtures"] = clean
			self.write_store()
			self.ensure_added_fixtures()
			return self.revision()

	def write_store(self):
		body = {"version": STORE_VERSION, "extra_objects": self.store["extra_objects"],
			"fixtures": {k: self.store["fixtures"][k] for k in sorted(self.store["fixtures"])},
			"exported_keys": self.store["exported_keys"]}
		text = le.format_json_file(body)
		if os.path.isfile(STORE_PATH):
			with open(STORE_PATH, "rb") as old, open(BAK_PATH, "wb") as bak:
				bak.write(old.read())
		write_bytes_atomic(STORE_PATH, text.encode("utf-8"))

	# ---- export --------------------------------------------------------------------------------------
	def authored_entries(self):
		"""The entries the painter authors, from the included fixtures. Raises export_error with the cause."""
		entries = []
		for key in sorted(self.store["fixtures"]):
			draft = self.store["fixtures"][key]
			if not draft.get("include"):
				continue
			fixture = self.fixture_for(key)
			if fixture is None:
				raise le.export_error("{}: no such fixture".format(key))
			lights = draft.get("lights", [])
			if fixture["kind"] == "object":
				entries.append({"object_id": fixture["display_id"], "lights": lights})
			else:
				anchor = draft.get("anchor")
				if not anchor:
					raise le.export_error("{}: choose the anchor tile first".format(fixture["label"]))
				if anchor not in fixture["tile_ids"]:
					raise le.export_error("{}: anchor {} is not a tile of the cluster".format(fixture["label"], anchor))
				entries.append({"tile_id": anchor, "lights": lights})
				for off in draft.get("offs", []):
					entries.append({"map": off["map"], "tile_x": off["tile_x"], "tile_y": off["tile_y"], "lights": []})
		return entries

	def export(self, write, revision=None):
		with self.lock:
			if write:
				self.check_revision(revision)
			entries = self.authored_entries()
			keys = [le.entry_key(e) for e in entries]
			remove = le.keys_to_remove(self.store["exported_keys"], keys, self.base_entries)
			text, report = le.merge(self.base_text, entries, remove)
			report["base"] = "tiles.hba data/light_emitters.json"
			report["bytes"] = len(text.encode("utf-8"))
			if write:
				data = text.encode("utf-8")
				write_bytes_atomic(EXPORT_PATH, data)
				self.store["exported_keys"] = [list(k) for k in keys]
				self.write_store()
				report["written"] = os.path.relpath(EXPORT_PATH, REPO).replace("\\", "/")
				report["revision"] = self.revision()
			return text, report

	def check_in(self, revision=None):
		with self.lock:
			if not LIVE_ALLOWED:
				raise ValueError("check in refused: this instance runs on its own --store; pass --allow-live to write the live path")
			text, report = self.export(True, revision)
			os.makedirs(os.path.dirname(LIVE_PATH), exist_ok=True)
			write_bytes_atomic(LIVE_PATH, text.encode("utf-8"))
			report["live"] = os.path.relpath(LIVE_PATH, REPO).replace("\\", "/")
			report["revision"] = self.revision()
			return text, report


def read_archive_text(entry, hbacli=None):
	"""One text entry of tiles.hba, through hbacli (read only), decoded as UTF-8."""
	hbacli = hbacli or os.environ.get(HBACLI_ENV, HBACLI_DEFAULT)
	os.makedirs(CACHE_DIR, exist_ok=True)
	out = os.path.join(CACHE_DIR, "extract_" + entry.replace("/", "_"))
	result = subprocess.run([hbacli, "extract", TILES_HBA, entry, out], capture_output=True,
		timeout=HBACLI_TIMEOUT_SECONDS)
	if result.returncode != 0 or not os.path.isfile(out):
		raise RuntimeError("hbacli could not extract {}: {}".format(entry, result.stderr.decode("utf-8", "replace").strip()))
	with open(out, "rb") as handle:
		data = handle.read()
	os.remove(out)
	return data.decode("utf-8")


def write_bytes_atomic(path, data):
	"""Write beside the target under a name unique to this call, then replace; the temp file never outlives a failure."""
	global tmp_counter
	with tmp_lock:
		tmp_counter += 1
		tmp = "{}.{}.{}.tmp".format(path, os.getpid(), tmp_counter)
	try:
		with open(tmp, "wb") as handle:
			handle.write(data)
		for attempt in range(REPLACE_RETRIES):
			try:
				os.replace(tmp, path)
				return
			except PermissionError:
				if attempt == REPLACE_RETRIES - 1:
					raise
				time.sleep(REPLACE_RETRY_SECONDS)
	except BaseException:
		if os.path.isfile(tmp):
			os.remove(tmp)
		raise


def is_finite_number(value):
	return le.is_number(value) and abs(value) <= MAX_VALUE and value == value


def clean_draft(key, draft):
	"""A fixture draft from the page, validated; raises ValueError naming the problem."""
	if not isinstance(draft, dict):
		raise ValueError("{}: draft must be an object".format(key))
	out = {"include": bool(draft.get("include", False)), "lights": []}
	lights = draft.get("lights", [])
	if not isinstance(lights, list) or len(lights) > MAX_LIGHTS_PER_FIXTURE:
		raise ValueError("{}: lights must be a list of at most {}".format(key, MAX_LIGHTS_PER_FIXTURE))
	for light in lights:
		if not isinstance(light, dict):
			raise ValueError("{}: a light must be an object".format(key))
		cleaned = {}
		for name, value in light.items():
			if name not in le.LIGHT_KEY_ORDER:
				raise ValueError("{}: unknown light key '{}'".format(key, name))
			if name in ("tint", "halo_tint"):
				if not (isinstance(value, list) and len(value) == 3 and all(le.is_int(c) and 0 <= c <= 255 for c in value)):
					raise ValueError("{}: {} must be [r, g, b]".format(key, name))
			elif name in ("pool_rim", "casts_shadows", "hidden_by_sprites"):
				if not isinstance(value, bool):
					raise ValueError("{}: {} must be true or false".format(key, name))
			elif name == "frames":
				if not isinstance(value, list):
					raise ValueError("{}: frames must be a list".format(key))
				for item in value:
					if not isinstance(item, dict) or not le.is_int(item.get("frame")) or item["frame"] < 0:
						raise ValueError("{}: a frames item needs an integer 'frame'".format(key))
					for k, v in item.items():
						if k != "frame" and (k not in le.LIGHT_KEY_ORDER or not is_finite_number(v)):
							raise ValueError("{}: frames item key '{}' is not a number light key".format(key, k))
			elif not is_finite_number(value):
				raise ValueError("{}: {} must be a finite number".format(key, name))
			cleaned[name] = value
		out["lights"].append(cleaned)
	if draft.get("anchor") is not None:
		if not le.is_int(draft["anchor"]) or not 0 < draft["anchor"] <= le.MAX_ID:
			raise ValueError("{}: anchor must be a tile id".format(key))
		out["anchor"] = draft["anchor"]
	offs = draft.get("offs", [])
	if not isinstance(offs, list) or len(offs) > MAX_STRAYS:
		raise ValueError("{}: offs must be a list".format(key))
	out["offs"] = []
	for off in offs:
		if not (isinstance(off, dict) and isinstance(off.get("map"), str) and le.is_int(off.get("tile_x"))
				and le.is_int(off.get("tile_y"))):
			raise ValueError("{}: an off needs map, tile_x and tile_y".format(key))
		out["offs"].append({"map": off["map"], "tile_x": off["tile_x"], "tile_y": off["tile_y"]})
	note = draft.get("note", "")
	if isinstance(note, str) and note:
		out["note"] = note[:200]
	return out
