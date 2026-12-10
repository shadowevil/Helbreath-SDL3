"""Data layer of the footprint editor (HB-0321, plan .claude/design/plans/completed/object_footprints.md P1).

Everything here READS its sources and never writes them: the hb_world catalog and placements (MySQL, SELECT
only; the newest seed baseline as the fallback), the object art in stage/client/data/tiles.hba (through
hba-lib's hbacli on a COPY in the build cache), and the compiled .map files. The one file it writes is the
authored footprint JSON (atomic temp + rename, the previous version kept as a .bak in the build cache, named per authored file).
"""

import hashlib
import json
import math
import os
import re
import shutil
import struct
import subprocess
import sys
import threading
import zlib

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))

# ---- where things live -----------------------------------------------------------------------------------
TILES_HBA = os.path.join(REPO, "stage", "client", "data", "tiles.hba")
MAPS_DIR = os.path.join(REPO, "stage", "shared", "maps")
sys.path.insert(0, os.path.join(REPO, "src", "tools", "map_footprint_strip"))
import hbm_file  # noqa: E402 - the header index (internal name -> .map path)
SEED_DIR = os.path.join(REPO, "stage", "server", "db", "world", "data")
SERVER_CONFIG = os.path.join(REPO, "bin", "server", "worldserver.json")
# The authored footprint JSON. A subdirectory of the world migration chain: Schemata and both verify scripts
# list only *.sql directly inside world/ and world/data/, so a .json one level down is never taken for a step.
AUTHORED_PATH = os.path.join(REPO, "stage", "server", "db", "world", "authoring", "object_footprints.json")
# Regenerable art cache + the authored file's .bak (build/ is throw-away and gitignored; a .bak beside the JSON
# would dirty the tree and ride along with the server/db deploy mirror).
CACHE_DIR = os.path.join(REPO, "build", "footprint_editor")
FRAMES_DIR = os.path.join(CACHE_DIR, "frames")
FRAMES_INDEX = os.path.join(CACHE_DIR, "frames.json")
BACKUP_DIR = CACHE_DIR
HBACLI_DEFAULT = os.path.abspath(os.path.join(REPO, "..", "hba-lib", "build", "bin", "x64", "release", "hbacli.exe"))
HBACLI_ENV = "HB_HBACLI"

# ---- client geometry, mirrored from the C++ -----------------------------------------------------------
TILE_PIXELS = 32                    # shared/game/tile_geometry.h tile_pixels
OBJECTS_PER_SHEET = 256             # shared/game/tile_geometry.h objects_per_sheet
OBJECT_SHEET_PREFIX = "sprites/objects/"
OBJECT_SHEET_NAME_DIGITS = 2        # sprites/objects/00 .. 04
BYTES_PER_PIXEL = 4                 # hbacli extracts a spritesheet as raw 8-bit RGBA
# The client draws objects at native density (sprite_collection.h native_render_density = 1.0): atlas w x h, 1:1,
# top-left at anchor_tile * 32 + pivot (in_game_screen.cpp art_left = tile_x * tile_pixels - object_anchor_offset +
# frame.pivot_x, with object_anchor_offset = 0).
COVER_ALPHA_MIN = 1                 # a tile is COVERED when any sprite pixel over it has alpha >= this

# gameobjects.category (shared/game/gameobject.h gameobject_category)
CATEGORY_NAMES = {1: "tree", 2: "building", 3: "prop", 4: "decal"}

# ---- map file (shared/game/map_file.h, HBM1 v2) -----------------------------------------------------------
MAP_MAGIC = b"HBM1"
MAP_HEADER = struct.Struct("<4sHH32sHHQH")   # magic, version, flags, name, width, height, content_hash, sections
MAP_SECTION = struct.Struct("<HHIII")         # id, flags, offset, stored size, raw size
MAP_SECTION_ATTRIBUTES = 2
MAP_SECTION_FLAG_DEFLATE = 0x0001
MAP_FLAG_BLOCKED = 0x01
MAP_FLAG_WATER = 0x04

# ---- proposer (plan sect. 2) -----------------------------------------------------------------------------
PROPOSE_MIN_FREQUENCY = 0.90        # an offset blocked in >= 90% of placements is proposed blocked
PROPOSE_MIN_PLACEMENTS = 3          # ... over at least this many placements; fewer = low confidence
WINDOW_MARGIN_TILES = 2             # tiles of map data sampled around the covered window
CONFIDENCE_HIGH = "high"
CONFIDENCE_LOW = "low"
CONFIDENCE_NONE = "none"            # never placed: nothing to infer from

# ---- authored JSON ---------------------------------------------------------------------------------------
AUTHORED_VERSION = 1
FLAG_BLOCKS_MOVEMENT = 1            # plan sect. 2 v1 flag; a walk-over (no tiles) carries 0
MAX_OFFSET_TILES = 128              # sanity bound on an authored dx / dy
BACKUP_TAG_DIGITS = 8               # path-hash digits naming a non-default authored file's .bak
CACHE_FORMAT = 1                    # bump when the frames.json layout changes
# HB-0916: client/object_art - data/object_art.json (tiles.hba) maps a display id to its own sheet and first frame;
# unlisted ids keep the stride cell. Off unless a tool sets USE_OBJECT_ART (the snow painter does), so the footprint
# editor and the other painters keep the stride lookup and their cache keys.
USE_OBJECT_ART = False
OBJECT_ART_ENTRY = "data/object_art.json"
OBJECT_ART = {}                     # display id -> (sprite entry path, first frame), filled by load_art
OBJECT_ART_KEY_PREFIX = "dyn_"      # frame_key prefix of an own-sheet frame


def log(text):
	print(text, flush=True)


# =========================================================================================================
# world source: MySQL (SELECT only) or the seed baseline
# =========================================================================================================

class world_data:
	"""The catalog, the placements and the teleport / spawn tiles, keyed on the CATALOG id (gameobjects.id)."""

	def __init__(self):
		self.source = ""
		self.catalog = {}          # id -> {"id", "display_id", "category"}
		self.spawns = {}           # gameobject_id -> [(map_id, x, y)]
		self.maps = {}             # map id -> internal_name
		self.layouts = {}          # map id -> layout_map_id, for layout-instance maps (no .map file of their own)
		self.teleports = []        # (map_id, x, y) teleport SOURCE tiles
		self.spawn_points = []     # (map_id, x, y)

	def finish(self, catalog_rows, spawn_rows, map_rows, teleport_rows, spawn_point_rows):
		for row_id, display_id, category in catalog_rows:
			self.catalog[int(row_id)] = {"id": int(row_id), "display_id": int(display_id), "category": int(category)}
		for gameobject_id, map_id, x, y in spawn_rows:
			self.spawns.setdefault(int(gameobject_id), []).append((int(map_id), int(x), int(y)))
		for row in map_rows:
			self.maps[int(row[0])] = str(row[1])
			if len(row) > 2 and row[2] is not None:  # the seed baseline predates layout_map_id and carries no third column
				self.layouts[int(row[0])] = int(row[2])
		self.teleports = [(int(m), int(x), int(y)) for m, x, y in teleport_rows]
		self.spawn_points = [(int(m), int(x), int(y)) for m, x, y in spawn_point_rows]
		return self


# The column lists read, both sources. gameobjects.footprint_reviewed is deliberately NOT read: it is being
# dropped, and review state lives only in the authored JSON.
CATALOG_QUERY = "SELECT id, display_id, category FROM gameobjects ORDER BY id"
SPAWN_QUERY = "SELECT gameobject_id, map_id, x_pos, y_pos FROM gameobject_spawns ORDER BY id"
MAP_QUERY = "SELECT id, internal_name, layout_map_id FROM maps ORDER BY id"
TELEPORT_QUERY = "SELECT source_map_id, source_x, source_y FROM map_teleports ORDER BY id"
SPAWN_POINT_QUERY = "SELECT map_id, x, y FROM map_spawn_points ORDER BY id"


def read_database_block():
	"""The "database" block of bin/server/worldserver.json, read by extract_world_seed's own reader (one parser
	for that file). Returns {} when it cannot be read. The password is never printed."""
	scripts = os.path.join(REPO, "src", "tools", "scripts")
	if scripts not in sys.path:
		sys.path.insert(0, scripts)
	try:
		import extract_world_seed  # noqa: E402 - the sibling tool owns the config format
		return extract_world_seed.read_database_block(SERVER_CONFIG) or {}
	except (SystemExit, Exception) as error:  # noqa: BLE001 - any failure means "fall back"
		log("database config not readable ({}); the seed fallback will be used".format(type(error).__name__))
		return {}


def connect_world():
	"""(open pymysql connection, schema name) for hb_world, read from worldserver.json or HB_DB_USER / HB_DB_PASSWORD.
	The one place the connection is made; the caller closes it."""
	import pymysql
	block = read_database_block()
	schema = (block.get("schemas") or {}).get("world", "hb_world")
	user = os.environ.get("HB_DB_USER") or block.get("user")
	password = os.environ.get("HB_DB_PASSWORD", block.get("password"))
	if not user or password is None:
		raise RuntimeError("no database credentials in worldserver.json or HB_DB_USER / HB_DB_PASSWORD")
	connection = pymysql.connect(host=block.get("host") or "127.0.0.1", port=int(block.get("port") or 3306),
		user=user, password=password, database=schema, charset="utf8mb4", connect_timeout=5)
	return connection, schema


def load_world_mysql():
	connection, schema = connect_world()
	try:
		with connection.cursor() as cursor:
			results = []
			for query in (CATALOG_QUERY, SPAWN_QUERY, MAP_QUERY, TELEPORT_QUERY, SPAWN_POINT_QUERY):
				cursor.execute(query)
				results.append(cursor.fetchall())
	finally:
		connection.close()
	world = world_data().finish(*results)
	world.source = "mysql {}".format(schema)
	return world


INSERT_PATTERN = re.compile(r"^INSERT INTO `(\w+)` \(([^)]*)\) VALUES\s*$")
VALUE_PATTERN = re.compile(r"'(?:[^'\\]|\\.|'')*'|[^,\s()]+")


def parse_seed_value(token):
	if token.startswith("'"):
		return token[1:-1].replace("''", "'").replace("\\'", "'").replace("\\\\", "\\")
	if token == "NULL":
		return None
	try:
		return int(token)
	except ValueError:
		return token


def read_seed_tables(path, wanted):
	"""{table: (columns, rows)} for the wanted tables of an extract_world_seed baseline (one row per line)."""
	tables = {}
	current = None
	with open(path, "r", encoding="utf-8") as handle:
		for line in handle:
			match = INSERT_PATTERN.match(line)
			if match:
				table = match.group(1)
				current = table if table in wanted else None
				if current:
					columns = [c.strip().strip("`") for c in match.group(2).split(",")]
					tables.setdefault(current, (columns, []))
				continue
			if current is None:
				continue
			stripped = line.strip()
			if not stripped.startswith("("):
				current = None
				continue
			tables[current][1].append([parse_seed_value(t) for t in VALUE_PATTERN.findall(stripped)])
	return tables


def newest_seed():
	"""The newest data migration that seeds gameobject_spawns (the current baseline)."""
	names = sorted((n for n in os.listdir(SEED_DIR) if n.endswith(".sql")), reverse=True)
	for name in names:
		path = os.path.join(SEED_DIR, name)
		with open(path, "r", encoding="utf-8") as handle:
			if "INSERT INTO `gameobject_spawns`" in handle.read():
				return path
	raise RuntimeError("no seed under {} carries gameobject_spawns".format(SEED_DIR))


def load_world_seed():
	path = newest_seed()
	wanted = {"gameobjects", "gameobject_spawns", "maps", "map_teleports", "map_spawn_points"}
	tables = read_seed_tables(path, wanted)

	def pick(table, names):
		columns, rows = tables.get(table, ([], []))
		missing = [n for n in names if n not in columns]
		if missing:
			raise RuntimeError("seed {} table {}: column(s) {} not in its INSERT ({}) - the baseline's schema moved "
			                   "on; update load_world_seed".format(os.path.basename(path), table, missing, columns))
		positions = [columns.index(n) for n in names]
		return [tuple(row[p] for p in positions) for row in rows]

	world = world_data().finish(
		pick("gameobjects", ["id", "display_id", "category"]),
		pick("gameobject_spawns", ["gameobject_id", "map_id", "x_pos", "y_pos"]),
		pick("maps", ["id", "internal_name"]),
		pick("map_teleports", ["source_map_id", "source_x", "source_y"]),
		pick("map_spawn_points", ["map_id", "x", "y"]))
	world.source = "seed {}".format(os.path.relpath(path, REPO).replace("\\", "/"))
	return world


def load_world(source):
	"""source: 'mysql', 'seed' or 'auto' (MySQL, falling back to the seed baseline)."""
	if source in ("mysql", "auto"):
		try:
			return load_world_mysql()
		except Exception as error:  # noqa: BLE001
			if source == "mysql":
				raise
			log("MySQL unavailable ({}: {}); reading the seed baseline instead".format(
				type(error).__name__, str(error).splitlines()[0] if str(error) else ""))
	return load_world_seed()


# =========================================================================================================
# map files
# =========================================================================================================

class map_plane:
	def __init__(self, name, width, height, attributes):
		self.name = name
		self.width = width
		self.height = height
		self.attributes = attributes

	def in_bounds(self, x, y):
		return 0 <= x < self.width and 0 <= y < self.height

	def flags(self, x, y):
		return self.attributes[y * self.width + x]


def read_map(path):
	with open(path, "rb") as handle:
		data = handle.read()
	if len(data) < MAP_HEADER.size or data[:len(MAP_MAGIC)] != MAP_MAGIC:
		raise ValueError("{}: not an HBM1 map".format(path))
	_, _, _, raw_name, width, height, _, section_count = MAP_HEADER.unpack_from(data, 0)
	name = raw_name.split(b"\0", 1)[0].decode("ascii", "replace")
	for index in range(section_count):
		section_id, flags, offset, stored, raw = MAP_SECTION.unpack_from(data, MAP_HEADER.size + index * MAP_SECTION.size)
		if section_id != MAP_SECTION_ATTRIBUTES:
			continue
		body = data[offset:offset + stored]
		if flags & MAP_SECTION_FLAG_DEFLATE:
			body = zlib.decompress(body)
		if len(body) != width * height or len(body) != raw:
			raise ValueError("{}: attributes section is {} bytes for {}x{}".format(path, len(body), width, height))
		return map_plane(name, width, height, body)
	raise ValueError("{}: no attributes section".format(path))


class map_store:
	"""Lazily loaded attribute planes, by hb_world map id."""

	def __init__(self, world):
		self.world = world
		self.planes = {}
		self.files = None
		self.lock = threading.Lock()

	def get(self, map_id):
		with self.lock:
			if map_id not in self.planes:
				if self.files is None:
					self.files = hbm_file.index_maps(MAPS_DIR)
				layout_id = self.world.layouts.get(map_id, map_id)  # a layout instance draws on its layout map's file
				name = self.world.maps.get(layout_id)
				path = self.files.get(name) if name else None
				self.planes[map_id] = read_map(path) if path else None
			return self.planes[map_id]


# =========================================================================================================
# art: tiles.hba -> frame PNGs + covered tiles, cached under build/footprint_editor
# =========================================================================================================

def sheet_cell(display_id):
	"""client object_art::find first (when enabled), else shared/game/tile_geometry.h object_sheet_cell_of: 1-based
	display id -> (sheet, frame); sheet is a stride sheet number, or the own sheet's entry path."""
	own = OBJECT_ART.get(display_id) if USE_OBJECT_ART else None
	if own is not None:
		return own
	index = display_id - 1
	return index // OBJECTS_PER_SHEET, index % OBJECTS_PER_SHEET


def sheet_entry(sheet):
	if isinstance(sheet, str):
		return sheet
	return "{}{:0{}d}".format(OBJECT_SHEET_PREFIX, sheet, OBJECT_SHEET_NAME_DIGITS)


def frame_key(sheet, frame):
	if isinstance(sheet, str):
		return "{}{}_{:03d}".format(OBJECT_ART_KEY_PREFIX, re.sub(r"[^a-z0-9]+", "_", sheet.lower()).strip("_"), frame)
	return "{:02d}_{:03d}".format(sheet, frame)


def strip_json_comments(text):
	"""nlohmann ignore_comments: // to end of line and /* */ outside strings."""
	out, i, n, in_string = [], 0, len(text), False
	while i < n:
		c = text[i]
		if in_string:
			out.append(c)
			if c == "\\" and i + 1 < n:
				out.append(text[i + 1])
				i += 1
			elif c == '"':
				in_string = False
		elif c == '"':
			in_string = True
			out.append(c)
		elif text.startswith("//", i):
			while i < n and text[i] != "\n":
				i += 1
			continue
		elif text.startswith("/*", i):
			end = text.find("*/", i + 2)
			i = n if end < 0 else end + 1
		else:
			out.append(c)
		i += 1
	return "".join(out)


def parse_object_art(text):
	"""client object_art::load rules; ValueError rejects the whole table."""
	table = {}
	for node in json.loads(strip_json_comments(text))["objects"]:
		display_id, first_frame, sprite = node["display_id"], node["first_frame"], node["sprite"]
		if type(display_id) is not int or type(first_frame) is not int or not isinstance(sprite, str):
			raise ValueError("display_id and first_frame must be integers, sprite a string")
		if display_id <= 0 or first_frame < 0 or display_id in table or "/" not in sprite or sprite.endswith("/"):
			raise ValueError("display id {} is zero, listed twice, or has no sheet folder and name".format(display_id))
		table[display_id] = (sprite, first_frame)
	return table


def load_object_art(hbacli):
	"""Fill OBJECT_ART from data/object_art.json in tiles.hba, once per tiles.hba stamp (checked table kept in
	CACHE_DIR). A bad table or a failed read leaves it empty (stride for all); an id whose sheet is missing or too short
	for its first frame is dropped (stride for that id), each with a warning."""
	info = os.stat(TILES_HBA)
	stamp = [info.st_size, info.st_mtime_ns]
	checked = os.path.join(CACHE_DIR, "object_art_checked.json")
	if os.path.isfile(checked):
		with open(checked, "r", encoding="utf-8") as handle:
			saved = json.load(handle)
		if saved.get("stamp") == stamp:
			OBJECT_ART.clear()
			OBJECT_ART.update({int(k): (v[0], v[1]) for k, v in saved["objects"].items()})
			return
	OBJECT_ART.clear()
	os.makedirs(CACHE_DIR, exist_ok=True)
	path = os.path.join(CACHE_DIR, "object_art.json")
	try:
		run_hbacli(hbacli, "extract", TILES_HBA, OBJECT_ART_ENTRY, path)
		with open(path, "r", encoding="utf-8") as handle:
			table = parse_object_art(handle.read())
	except (RuntimeError, OSError, ValueError, KeyError, TypeError) as error:
		log("object art: {} unusable ({}); every object uses its stride cell".format(OBJECT_ART_ENTRY, error))
		return
	finally:
		if os.path.isfile(path):
			os.remove(path)
	counts = {}
	for display_id, (sprite, first_frame) in sorted(table.items()):
		if sprite not in counts:
			try:
				counts[sprite] = len(json.loads(run_hbacli(hbacli, "inspect", TILES_HBA, sprite, "--json"))["meta"]["frames"])
			except (RuntimeError, KeyError, ValueError):
				counts[sprite] = 0
		if first_frame < counts[sprite]:
			OBJECT_ART[display_id] = (sprite, first_frame)
		else:
			log("object art: display id {} has no frame {} in {}; it uses its stride cell".format(display_id, first_frame, sprite))
	with open(checked, "w", encoding="utf-8", newline="\n") as handle:
		json.dump({"stamp": stamp, "objects": {str(k): list(v) for k, v in OBJECT_ART.items()}}, handle, separators=(",", ":"))


def source_stamp():
	info = os.stat(TILES_HBA)
	stamp = {"format": CACHE_FORMAT, "size": info.st_size, "mtime_ns": info.st_mtime_ns}
	if USE_OBJECT_ART:
		stamp["object_art"] = True
	return stamp


def run_hbacli(hbacli, *arguments):
	result = subprocess.run([hbacli] + list(arguments), capture_output=True, text=True)
	if result.returncode != 0:
		raise RuntimeError("hbacli {} failed ({}): {}".format(arguments[0], result.returncode,
			(result.stderr or result.stdout).strip()))
	return result.stdout


def covered_tiles(alpha_mask, pivot_x, pivot_y):
	"""Tiles (dx, dy) relative to the anchor that any opaque pixel of the frame lands on, drawn with its top-left
	at (pivot_x, pivot_y) from the anchor tile's top-left."""
	width, height = alpha_mask.size
	covered = []
	first_dx = math.floor(pivot_x / TILE_PIXELS)
	last_dx = math.floor((pivot_x + width - 1) / TILE_PIXELS)
	first_dy = math.floor(pivot_y / TILE_PIXELS)
	last_dy = math.floor((pivot_y + height - 1) / TILE_PIXELS)
	for dy in range(first_dy, last_dy + 1):
		top = max(0, dy * TILE_PIXELS - pivot_y)
		bottom = min(height, (dy + 1) * TILE_PIXELS - pivot_y)
		for dx in range(first_dx, last_dx + 1):
			left = max(0, dx * TILE_PIXELS - pivot_x)
			right = min(width, (dx + 1) * TILE_PIXELS - pivot_x)
			if left < right and top < bottom and alpha_mask.crop((left, top, right, bottom)).getbbox():
				covered.append([dx, dy])
	return covered


def build_art_cache(display_ids, hbacli):
	"""Extract every sheet the catalog uses from a COPY of tiles.hba, crop each used frame to a PNG and record its
	rect, pivot and covered tiles. The copy and the raw sheets are removed afterwards; only PNGs + the index stay."""
	from PIL import Image

	os.makedirs(FRAMES_DIR, exist_ok=True)
	copy_path = os.path.join(CACHE_DIR, "tiles.hba")
	log("art cache: copying tiles.hba ({:.1f} MB) into {}".format(os.path.getsize(TILES_HBA) / 1e6,
		os.path.relpath(CACHE_DIR, REPO)))
	shutil.copyfile(TILES_HBA, copy_path)
	frames = {}
	sheets = sorted({sheet_cell(d)[0] for d in display_ids}, key=lambda sheet: (isinstance(sheet, str), sheet))
	try:
		for sheet in sheets:
			entry = sheet_entry(sheet)
			meta = json.loads(run_hbacli(hbacli, "inspect", copy_path, entry, "--json"))["meta"]
			raw_path = os.path.join(CACHE_DIR, "sheet.rgba" if isinstance(sheet, str) else "sheet_{:02d}.rgba".format(sheet))
			run_hbacli(hbacli, "extract", copy_path, entry, raw_path)
			with open(raw_path, "rb") as handle:
				raw = handle.read()
			os.remove(raw_path)
			size = (meta["sheet_w"], meta["sheet_h"])
			if len(raw) != size[0] * size[1] * BYTES_PER_PIXEL:
				raise RuntimeError("{}: {} bytes for a {}x{} RGBA sheet".format(entry, len(raw), *size))
			image = Image.frombytes("RGBA", size, raw)
			used = sorted({sheet_cell(d)[1] for d in display_ids if sheet_cell(d)[0] == sheet})
			for frame_index in used:
				if frame_index >= len(meta["frames"]):
					continue
				record = meta["frames"][frame_index]
				crop = image.crop((record["x"], record["y"], record["x"] + record["w"], record["y"] + record["h"]))
				key = frame_key(sheet, frame_index)
				crop.save(os.path.join(FRAMES_DIR, key + ".png"), optimize=False)
				mask = crop.getchannel("A").point(lambda a: 255 if a >= COVER_ALPHA_MIN else 0)
				frames[key] = {"sheet": sheet, "frame": frame_index, "w": record["w"], "h": record["h"],
					"pivot_x": record["pivot_x"], "pivot_y": record["pivot_y"],
					"covered": covered_tiles(mask, record["pivot_x"], record["pivot_y"])}
			log("art cache: {} -> {} frame(s)".format(entry, len(used)))
	finally:
		if os.path.isfile(copy_path):
			os.remove(copy_path)
	index = {"stamp": source_stamp(), "frames": frames}
	with open(FRAMES_INDEX, "w", encoding="utf-8", newline="\n") as handle:
		json.dump(index, handle, separators=(",", ":"))
	return frames


def load_art(display_ids, hbacli):
	"""{frame_key: record}, rebuilt when tiles.hba changed or a used frame is missing."""
	if USE_OBJECT_ART:
		if not os.path.isfile(hbacli):
			raise RuntimeError("hbacli not found at {} (set {} or --hbacli)".format(hbacli, HBACLI_ENV))
		load_object_art(hbacli)
	if os.path.isfile(FRAMES_INDEX):
		with open(FRAMES_INDEX, "r", encoding="utf-8") as handle:
			index = json.load(handle)
		frames = index.get("frames", {})
		wanted = {frame_key(*sheet_cell(d)) for d in display_ids}
		present = all(os.path.isfile(os.path.join(FRAMES_DIR, k + ".png")) for k in frames)
		if index.get("stamp") == source_stamp() and present and wanted.issubset(frames.keys()):
			return frames
	if not os.path.isfile(hbacli):
		raise RuntimeError("hbacli not found at {} (set {} or --hbacli)".format(hbacli, HBACLI_ENV))
	return build_art_cache(display_ids, hbacli)


# =========================================================================================================
# proposer
# =========================================================================================================

def window_of(covered):
	"""(x0, y0, x1, y1) inclusive: the covered tiles plus the anchor, grown by the sampling margin."""
	xs = [0] + [t[0] for t in covered]
	ys = [0] + [t[1] for t in covered]
	return (min(xs) - WINDOW_MARGIN_TILES, min(ys) - WINDOW_MARGIN_TILES,
		max(xs) + WINDOW_MARGIN_TILES, max(ys) + WINDOW_MARGIN_TILES)


def sample_placements(placements, window, maps):
	"""Per offset in the window: [in-bounds placements, blocked, water]."""
	x0, y0, x1, y1 = window
	counts = {}
	for map_id, ax, ay in placements:
		plane = maps.get(map_id)
		if plane is None:
			continue
		for dy in range(y0, y1 + 1):
			y = ay + dy
			if not 0 <= y < plane.height:
				continue
			row = y * plane.width
			for dx in range(x0, x1 + 1):
				x = ax + dx
				if not 0 <= x < plane.width:
					continue
				flags = plane.attributes[row + x]
				cell = counts.get((dx, dy))
				if cell is None:
					cell = counts[(dx, dy)] = [0, 0, 0]
				cell[0] += 1
				if flags & MAP_FLAG_BLOCKED:
					cell[1] += 1
				if flags & MAP_FLAG_WATER:
					cell[2] += 1
	return counts


NEIGHBOURS_8 = [(-1, -1), (0, -1), (1, -1), (-1, 0), (1, 0), (-1, 1), (0, 1), (1, 1)]


def anchor_component(plane, ax, ay, window):
	"""The 8-connected blocked area holding the anchor, as offsets, bounded by the window."""
	x0, y0, x1, y1 = window
	if not plane.in_bounds(ax, ay) or not plane.flags(ax, ay) & MAP_FLAG_BLOCKED:
		return set()
	found = {(0, 0)}
	stack = [(0, 0)]
	while stack:
		dx, dy = stack.pop()
		for ox, oy in NEIGHBOURS_8:
			nx, ny = dx + ox, dy + oy
			if (nx, ny) in found or not (x0 <= nx <= x1 and y0 <= ny <= y1):
				continue
			if plane.in_bounds(ax + nx, ay + ny) and plane.flags(ax + nx, ay + ny) & MAP_FLAG_BLOCKED:
				found.add((nx, ny))
				stack.append((nx, ny))
	return found


def propose(catalog_row, frame, placements, maps):
	"""The proposal for one catalog type: window, per-offset counts, proposed blocked tiles, confidence, notes."""
	covered = frame["covered"] if frame else []
	window = window_of(covered)
	candidates = {tuple(t) for t in covered} | {(0, 0)}
	counts = sample_placements(placements, window, maps)
	notes = []
	if not placements:
		return {"window": window, "counts": counts, "tiles": [], "confidence": CONFIDENCE_NONE,
			"notes": ["never placed: nothing to infer from, author by hand"]}
	if len(placements) >= PROPOSE_MIN_PLACEMENTS:
		tiles = sorted(d for d in candidates if d in counts and counts[d][0] >= PROPOSE_MIN_PLACEMENTS
			and counts[d][1] / counts[d][0] >= PROPOSE_MIN_FREQUENCY)
		outside = sorted(d for d, c in counts.items() if d not in candidates and c[0] >= PROPOSE_MIN_PLACEMENTS
			and c[1] / c[0] >= PROPOSE_MIN_FREQUENCY)
		if outside:
			notes.append("{} uncovered tile(s) in the window are also >= {:.0%} blocked (terrain, or a footprint "
				"wider than the art)".format(len(outside), PROPOSE_MIN_FREQUENCY))
		return {"window": window, "counts": counts, "tiles": [list(t) for t in tiles], "confidence": CONFIDENCE_HIGH,
			"notes": notes}
	# fewer than PROPOSE_MIN_PLACEMENTS: the blocked area holding the anchor, clipped to the art, in every placement
	proposal = None
	merges = False
	for map_id, ax, ay in placements:
		plane = maps.get(map_id)
		if plane is None:
			continue
		component = anchor_component(plane, ax, ay, window)
		if component - candidates:
			merges = True
		clipped = component & candidates
		proposal = clipped if proposal is None else proposal & clipped
	notes.append("only {} placement(s): low confidence".format(len(placements)))
	if merges:
		notes.append("needs hand authoring: the blocked area at the anchor runs past the art (merges with terrain)")
	return {"window": window, "counts": counts, "tiles": [list(t) for t in sorted(proposal or [])],
		"confidence": CONFIDENCE_LOW, "notes": notes}


# =========================================================================================================
# authored JSON
# =========================================================================================================

class authored_store:
	"""The user's authored footprints: {gameobject_id: {"tiles": [[dx, dy]], "reviewed": bool}}."""

	def __init__(self, path):
		self.path = path
		self.backup_path = self.backup_path_for(path)
		self.lock = threading.Lock()
		self.entries = {}
		self.load()

	def load(self):
		self.entries = {}
		if not os.path.isfile(self.path):
			return
		with open(self.path, "r", encoding="utf-8") as handle:
			document = json.load(handle)
		if document.get("version") != AUTHORED_VERSION:
			raise RuntimeError("{}: version {} (this tool reads {})".format(self.path, document.get("version"),
				AUTHORED_VERSION))
		for entry in document.get("objects", []):
			self.entries[int(entry["gameobject_id"])] = {
				"tiles": [[int(t[0]), int(t[1])] for t in entry.get("tiles", [])],
				"reviewed": bool(entry.get("reviewed", False))}

	@staticmethod
	def backup_path_for(path):
		"""The .bak in the build cache, named for this authored file (a test run on a scratch file never replaces the
		real file's backup)."""
		if os.path.abspath(path) == os.path.abspath(AUTHORED_PATH):
			return os.path.join(BACKUP_DIR, os.path.basename(path) + ".bak")
		tag = hashlib.sha1(os.path.abspath(path).lower().encode("utf-8")).hexdigest()[:BACKUP_TAG_DIGITS]
		return os.path.join(BACKUP_DIR, "{}.{}.bak".format(os.path.basename(path), tag))

	def status(self, gameobject_id):
		entry = self.entries.get(gameobject_id)
		if entry is None:
			return "unreviewed"
		if not entry["reviewed"]:
			return "draft"
		return "reviewed" if entry["tiles"] else "walkover"

	@staticmethod
	def clean_tiles(tiles):
		if not isinstance(tiles, list):
			raise ValueError("tiles must be a list of [dx, dy]")
		clean = set()
		for tile in tiles:
			if (not isinstance(tile, list) or len(tile) != 2 or not all(isinstance(v, int) and not isinstance(v, bool)
					for v in tile) or not all(abs(v) <= MAX_OFFSET_TILES for v in tile)):
				raise ValueError("bad tile {!r}".format(tile))
			clean.add((tile[0], tile[1]))
		return [list(t) for t in sorted(clean, key=lambda t: (t[1], t[0]))]

	def render(self):
		lines = ["{", '\t"version": {},'.format(AUTHORED_VERSION), '\t"objects": [']
		rows = []
		for gameobject_id in sorted(self.entries):
			entry = self.entries[gameobject_id]
			flags = FLAG_BLOCKS_MOVEMENT if entry["tiles"] else 0
			rows.append('\t\t{{"gameobject_id": {}, "flags": {}, "reviewed": {}, "tiles": {}}}'.format(
				gameobject_id, flags, "true" if entry["reviewed"] else "false", json.dumps(entry["tiles"])))
		lines.append(",\n".join(rows))
		lines.append("\t]")
		lines.append("}")
		return "\n".join(line for line in lines if line != "") + "\n"

	def save(self, gameobject_id, tiles, reviewed):
		"""Set one entry and write the file atomically. An unreviewed entry is a draft for the user to review (an empty
		one drafts a walk-over), and a draft never replaces a reviewed entry. The previous file is kept as
		self.backup_path."""
		tiles = self.clean_tiles(tiles)
		with self.lock:
			existing = self.entries.get(gameobject_id)
			if not reviewed and existing is not None and existing["reviewed"]:
				raise ValueError("catalog id {} is already reviewed; a draft never replaces it".format(gameobject_id))
			self.entries[gameobject_id] = {"tiles": tiles, "reviewed": bool(reviewed)}
			text = self.render()
			directory = os.path.dirname(self.path)
			os.makedirs(directory, exist_ok=True)
			temp_path = self.path + ".tmp"
			with open(temp_path, "w", encoding="utf-8", newline="\n") as handle:
				handle.write(text)
				handle.flush()
				os.fsync(handle.fileno())
			if os.path.isfile(self.path):
				os.makedirs(os.path.dirname(self.backup_path), exist_ok=True)
				shutil.copyfile(self.path, self.backup_path)
			os.replace(temp_path, self.path)
		return self.status(gameobject_id)


# =========================================================================================================
# the whole model, shared by the server and --report
# =========================================================================================================

class footprint_model:
	def __init__(self, source, hbacli, authored_path):
		self.world = load_world(source)
		log("world: {} ({} catalog types, {} placements, {} maps)".format(self.world.source, len(self.world.catalog),
			sum(len(v) for v in self.world.spawns.values()), len(self.world.maps)))
		self.frames = load_art({row["display_id"] for row in self.world.catalog.values()}, hbacli)
		log("art: {} frame(s) cached in {}".format(len(self.frames), os.path.relpath(CACHE_DIR, REPO)))
		self.maps = map_store(self.world)
		self.authored = authored_store(authored_path)
		log("authored: {} ({} entr{})".format(os.path.relpath(authored_path, REPO), len(self.authored.entries),
			"y" if len(self.authored.entries) == 1 else "ies"))
		self.proposals = {}
		self.proposal_lock = threading.Lock()

	def frame_of(self, gameobject_id):
		row = self.world.catalog[gameobject_id]
		return self.frames.get(frame_key(*sheet_cell(row["display_id"])))

	def proposal(self, gameobject_id):
		with self.proposal_lock:
			if gameobject_id not in self.proposals:
				self.proposals[gameobject_id] = propose(self.world.catalog[gameobject_id], self.frame_of(gameobject_id),
					self.world.spawns.get(gameobject_id, []), self.maps)
			return self.proposals[gameobject_id]

	def summary_rows(self):
		rows = []
		for gameobject_id, row in sorted(self.world.catalog.items()):
			frame = self.frame_of(gameobject_id)
			rows.append({"id": gameobject_id, "display_id": row["display_id"], "category": row["category"],
				"placements": len(self.world.spawns.get(gameobject_id, [])), "status": self.authored.status(gameobject_id),
				"has_art": frame is not None})
		return rows

	def detail(self, gameobject_id):
		row = self.world.catalog[gameobject_id]
		frame = self.frame_of(gameobject_id)
		proposal = self.proposal(gameobject_id)
		entry = self.authored.entries.get(gameobject_id)
		sheet, frame_index = sheet_cell(row["display_id"])
		placements = self.world.spawns.get(gameobject_id, [])
		return {"id": gameobject_id, "display_id": row["display_id"], "category": row["category"],
			"category_name": CATEGORY_NAMES.get(row["category"], "?"),
			"sheet": sheet, "frame": frame_index, "art": frame,
			"tile_pixels": TILE_PIXELS, "window": list(proposal["window"]),
			"counts": [[d[0], d[1]] + c for d, c in sorted(proposal["counts"].items())],
			"proposal": proposal["tiles"], "confidence": proposal["confidence"], "notes": proposal["notes"],
			"placements": len(placements),
			"sample_placements": [[self.world.maps.get(m, "?"), x, y] for m, x, y in placements[:8]],
			"authored": entry, "status": self.authored.status(gameobject_id),
			"thresholds": {"frequency": PROPOSE_MIN_FREQUENCY, "placements": PROPOSE_MIN_PLACEMENTS}}

	def frame_png_path(self, display_id):
		key = frame_key(*sheet_cell(display_id))
		if key not in self.frames:
			return None
		return os.path.join(FRAMES_DIR, key + ".png")

	def effective_tiles(self, gameobject_id):
		"""What the report treats as the footprint: the authored tiles once reviewed, else a HIGH proposal."""
		entry = self.authored.entries.get(gameobject_id)
		if entry is not None and entry["reviewed"]:
			return entry["tiles"], "authored"
		proposal = self.proposal(gameobject_id)
		if proposal["confidence"] == CONFIDENCE_HIGH:
			return proposal["tiles"], "proposed"
		return [], None
