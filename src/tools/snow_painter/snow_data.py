"""Data layer of the snow painter (HB-0905): real maps, the client's grass table, object art, painted snow caps and the
snow look presets file.

Reads (never writes): the maps, tile art, object art and world placements through the grass painter's data layer
(grass_data, which itself shares the water painter's painter_data and the footprint editor's footprint_data), with every
cache redirected under build/snow_painter/; the client's grass table data/grass_tiles.json from
stage/client/data/general.hba (extracted once per archive write time into build/snow_painter/).
Writes: painted_snow_caps.json beside this script (atomic temp under build/snow_painter/ + replace) and the snow look
presets file bin/client/dev/snow_look.local.json (the grass look file's writer rule: .claude/design/plans/grass_look_menu.md).
"""

import base64
import hashlib
import json
import os
import re
import subprocess
import sys
import threading

sys.dont_write_bytecode = True      # importing the other tools must not write __pycache__ into their folders

TOOL_DIR = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(TOOL_DIR, "..", "..", ".."))
GRASS_DIR = os.path.join(REPO, "src", "tools", "grass_painter")
sys.path.insert(0, GRASS_DIR)
import grass_data as gd  # noqa: E402 - maps, atlas, object art and placements (and through it painter_data, footprint_data)

pd, fd = gd.pd, gd.fd
CACHE_DIR = os.path.join(REPO, "build", "snow_painter")
# grass_data points the shared caches at build/grass_painter when imported: point them here instead, before any model
gd.CACHE_DIR = CACHE_DIR
gd.BAK_PATH = os.path.join(CACHE_DIR, "unused.bak")      # grass_data's writers are never called from this tool
pd.CACHE_DIR = CACHE_DIR
fd.CACHE_DIR = CACHE_DIR
fd.FRAMES_DIR = os.path.join(CACHE_DIR, "frames")
fd.FRAMES_INDEX = os.path.join(CACHE_DIR, "frames.json")
fd.USE_OBJECT_ART = True      # HB-0916: object art resolves as the client does: data/object_art.json first, then the stride cell
fd.BACKUP_DIR = CACHE_DIR

CAPS_PATH = os.path.join(TOOL_DIR, "painted_snow_caps.json")
LOOK_PATH = os.path.join(REPO, "bin", "client", "dev", "snow_look.local.json")
TABLE_ENTRY = "data/grass_tiles.json"
WATER_TABLE_ENTRY = "data/water_tiles.json"
ENVIRONMENTS_ENTRY = "data/map_environments.json"      # tiles.hba: the client's indoor / dungeon (no sky, so no snow) map lists
ENVIRONMENT_KEYS = ("indoor_maps", "dungeon_maps")
SPRITE_ARCHIVES = ("entities", "items")   # players and creatures; worn item models
SPRITE_PATH_RE = re.compile(r"^sprites/[a-z0-9_]+(/[a-z0-9_]+)?/\d{2}$")
SPRITE_CACHE_DIR = os.path.join(CACHE_DIR, "sprites")
PLAYER_LAYERS_ENTRY = "data/player_layers.json"
APPEARANCE_SQL = os.path.join(REPO, "stage", "server", "db", "world", "data", "0036_appearance_colors.sql")
APPEARANCE_ROW_RE = re.compile(r"\((\d+),\s*(\d+),\s*(\d+),\s*(\d+),\s*(\d+)\)")
APPEARANCE_USAGES = {"skin": 1, "hair": 2, "underwear": 3}   # shared/game/appearance.h appearance_usage
ITEM_TINT_USAGES = {"armor": 4, "weapon": 5}
ITEM_TINT_INSERT_RE = re.compile(r"INSERT INTO `appearance_colors` \(`usage`, `id`, `blend_mode`, `red`, `green`, `blue`\) VALUES(.*?);", re.S)
ITEM_TINT_ROW_RE =re.compile(r"\((\d+),\s*(\d+),\s*([01]),\s*(-?\d+),\s*(-?\d+),\s*(-?\d+)\)")
HBACLI_TIMEOUT_SECONDS = 180
# hbacli.exe is the documented tool; this machine has only hba-lib's C# build (same inspect / extract command line)
HBACS_FALLBACK = os.path.abspath(os.path.join(REPO, "..", "hba-lib", "projects", "hbatool", "Hba.Cli", "bin", "Release",
	"net8.0", "hbacs.exe"))
REVISION_HEX_CHARS = 16
EMPTY_REVISION = "empty"
CAPS_VERSION = 1
CAP_KEYS = ("display_id", "w", "h", "bank_shade", "rle")   # a cap line's keys, in this order; rle and bank_shade are optional
BANK_SHADE_DIGITS = 2
MAX_DISPLAY_ID = 65535
MAX_RUN = 255
LOOK_FORMAT = 1
LOOK_SCRATCH_SUFFIX = ".painter.tmp"
LOOK_NAME_RE = re.compile(r"^[ -~]{1,48}$")
LOOK_CONFLICT = "The file changed outside the painter and was reloaded. Save again to keep your changes."

# Every snow value: key -> (min, max, default, step, label). SERVER values belong to the world server's config (the
# month curve, caps, build-up, settle-back); CLIENT values are the look. Defaults: snow.md sect. 3 "Starting values".
SERVER_SPECS = {
	"nov_end_depth": (0.0, 1.0, 0.30, 0.01, "Hold level at 30 Nov (from 0 on 1 Nov, eased)"),
	"peak_depth": (0.0, 1.0, 0.65, 0.01, "Hold level, Dec peak and January"),
	"peak_ramp_days": (1.0, 31.0, 7.0, 1.0, "Days from 1 Dec to the peak hold level (eased)"),
	"feb_end_depth": (0.0, 1.0, 0.0, 0.01, "Hold level at 28 Feb (from the peak, eased)"),
	"cap_light": (0.0, 1.0, 0.25, 0.01, "Storm cap above the hold level, Nov and Feb"),
	"cap_heavy": (0.0, 1.0, 0.30, 0.01, "Storm cap above the hold level, Dec and Jan"),
	"buildup_hours": (0.1, 24.0, 2.0, 0.1, "Build-up: heavy snowfall fills the cap in (h)"),
	"settle_hours": (0.1, 48.0, 4.0, 0.1, "Settle-back: cap to the hold level after snowfall stops (h)"),
	"melt_per_day": (0.01, 1.0, 0.1, 0.01, "Melt below the hold level (depth per day, eased)"),
}
CLIENT_SPECS = {
	"depth_px": (4.0, 40.0, 20.0, 1.0, "Snow depth at 1.0 (px): buries blades, sinks bodies"),
	"drift_strength": (0.0, 1.0, 0.25, 0.01, "Drift strength (broad, low undulation)"),
	"drift_scale": (32.0, 1024.0, 420.0, 8.0, "Drift scale (px)"),
	"step_reach": (0.0, 3.0, 2.0, 0.05, "Step-down reach past grass (tiles)"),
	"step_count": (1.0, 5.0, 3.0, 1.0, "Step-down steps past grass (thick edge .. thin dusting)"),
	"edge_light": (0.0, 1.0, 0.6, 0.01, "Thick edge step (share of the grass depth)"),
	"blanket": (0.0, 0.5, 0.12, 0.01, "Thin blanket on every other ground tile (depth at the month's peak)"),
	"blanket_opacity": (0.0, 1.0, 0.75, 0.01, "Thin blanket opacity off grass (the art faintly shows through)"),
	"bank_width": (0.0, 1.5, 0.75, 0.05, "Drift bank width against objects (tiles)"),
	"bank_height": (0.0, 2.0, 0.8, 0.05, "Drift bank height at an object's base (share of the map depth)"),
	"wrap_height": (0.0, 1.0, 0.45, 0.01, "Drift wrap / front lip height over an object's base (share of the snow depth px)"),
	"unevenness": (0.0, 1.0, 0.5, 0.01, "Drift bank unevenness along an object's base"),
	"overhang": (0.0, 1.0, 0.6, 0.01, "Cap overhang: snow rolled over roof and ledge edges"),
	"cap_thickness": (0.0, 8.0, 3.0, 0.5, "Cap thickness: px the snow layer stands proud of a roof at full cover"),
	"edge_height": (0.0, 2.0, 1.0, 0.05, "Snow edges: crest height (every edge volume, x local depth)"),
	"edge_wave": (0.0, 1.0, 0.5, 0.01, "Snow edges: crest waviness"),
	"edge_shade": (0.0, 1.0, 0.5, 0.01, "Snow edges: face shade below the lit crest (leans blue)"),
	"edge_contact": (0.0, 1.0, 0.5, 0.01, "Snow edges: contact shadow where the snow meets the art"),
	"step_feather": (0.0, 16.0, 6.0, 0.5, "Step-down edge feather (px at 1x; the outer edge onto stone fades most)"),
	"trail_feather": (0.0, 8.0, 2.0, 0.5, "Trail and footprint edge feather (px at 1x)"),
	"frost": (0.0, 1.0, 0.25, 0.01, "Light-snow frost on blades that poke through (snow share of each grass px)"),
	"tint_strength": (0.0, 1.0, 0.35, 0.01, "Blue hue strength (very faint; deepens at night)"),
	"tint_base": (0.0, 1.0, 0.5, 0.01, "Blue hue in lit snow (share of the cool white)"),
	"tint_shadow": (0.0, 1.0, 0.8, 0.01, "Blue hue in shade, furrows and drift walls"),
	"cover_px": (0.5, 8.0, 2.5, 0.1, "Full cover from (px of depth)"),
	"grain": (0.0, 1.0, 0.35, 0.01, "Grain (fine noise, thin-snow breakup)"),
	"shade": (0.0, 2.0, 0.6, 0.05, "Snow shading (depth / disturbance slopes)"),
	"glint": (0.0, 1.0, 0.6, 0.01, "Glint strength"),
	"glint_density": (0.0, 1.0, 0.5, 0.01, "Glint density"),
	"bloom": (0.0, 1.0, 0.5, 0.01, "Glint bloom"),
	"threshold": (0.05, 1.0, 0.35, 0.01, "Light vs deep: footprints below, trails above (depth)"),
	"refill_s": (1.0, 20.0, 5.0, 0.5, "Footprint / trail refill (s)"),
	"trail_depth": (0.0, 1.0, 0.7, 0.01, "Trail carve depth (share of the snow)"),
	"ridge": (0.0, 1.0, 0.35, 0.01, "Trail ridge height"),
	"sink": (0.0, 1.0, 0.8, 0.01, "Body sink (share of the local snow depth)"),
	"cap_edge": (0.01, 0.3, 0.08, 0.01, "Cap soft edge (depth)"),
}
LOOK_GROUPS = {"server": SERVER_SPECS, "client": CLIENT_SPECS}


def log(text):
	print(text, flush=True)


def resolve_hbacli(given):
	"""The hbacli to use: the one given (flag or HB_HBACLI), else the documented default, else hba-lib's hbacs.exe."""
	for path in (given, pd.HBACLI_DEFAULT, HBACS_FALLBACK):
		if path and os.path.isfile(path):
			return path
	raise SystemExit("no hbacli found (tried {}, {}); pass --hbacli or set {}".format(pd.HBACLI_DEFAULT, HBACS_FALLBACK,
		pd.HBACLI_ENV))


def file_revision(path):
	try:
		with open(path, "rb") as handle:
			return hashlib.sha256(handle.read()).hexdigest()[:REVISION_HEX_CHARS]
	except FileNotFoundError:
		return EMPTY_REVISION


def rle_decode(text, count):
	"""base64 of (run, value) byte pairs -> bytes of length count; refuses anything else."""
	try:
		raw = base64.b64decode(text, validate=True)
	except (ValueError, TypeError):
		raise ValueError("rle is not base64")
	if len(raw) % 2:
		raise ValueError("rle has an odd byte count")
	out = bytearray()
	for i in range(0, len(raw), 2):
		run = raw[i]
		if run == 0:
			raise ValueError("rle holds a zero run")
		out.extend(bytes([raw[i + 1]]) * run)
		if len(out) > count:
			raise ValueError("rle is longer than w x h")
	if len(out) != count:
		raise ValueError("rle holds {} px, w x h is {}".format(len(out), count))
	return bytes(out)


def clean_bank_shade(value):
	"""A cap entry's bank shade: how dark the drift bank against the object's base shades, 0..1."""
	if isinstance(value, bool) or not isinstance(value, (int, float)) or value != value or not 0.0 <= value <= 1.0:
		raise ValueError("bank_shade must be a number in [0, 1]")
	return round(float(value), BANK_SHADE_DIGITS)


def is_int(value):
	return isinstance(value, int) and not isinstance(value, bool)


class snow_model:
	def __init__(self, hbacli, source="auto"):
		self.hbacli = resolve_hbacli(hbacli)
		log("hbacli: {}".format(self.hbacli))
		self.lock = threading.RLock()
		os.makedirs(CACHE_DIR, exist_ok=True)
		self.grass = gd.grass_model(self.hbacli, source)      # read only: none of its writers is ever called
		self.table_look, self.table_view, self.masks = self.load_table()
		log("grass table: {} tiles".format(len(self.masks)))
		self.no_sky_maps = self.load_no_sky_maps()
		log("indoor / dungeon maps hidden: {}".format(len(self.no_sky_maps & set(self.grass.maps))))
		self.water_table = self.load_water_table()
		self.water_cache = {}
		self.players = None
		self.caps = self.load_caps()

	# ---- the client's water table: water stays open (no snow) ------------------------------------------------------
	def load_water_table(self):
		stamp = int(os.path.getmtime(pd.GENERAL_HBA))
		path = os.path.join(CACHE_DIR, "water_tiles_{}.json".format(stamp))
		if not os.path.isfile(path):
			done = subprocess.run([self.hbacli, "extract", pd.GENERAL_HBA, WATER_TABLE_ENTRY, path], capture_output=True, text=True,
				timeout=HBACLI_TIMEOUT_SECONDS)
			if done.returncode != 0 or not os.path.isfile(path):
				log("no water table ({}): water gets snow".format((done.stderr or done.stdout).strip()))
				return {"full": set(), "masked": set(), "painted": {}}
		with open(path, encoding="utf-8") as handle:
			raw = pd.read_jsonc(handle.read())
		return {"full": set(raw.get("full", [])), "masked": set(raw.get("masked", [])),
			"painted": {int(e["id"]): list(e["rows"]) for e in raw.get("painted", [])}}

	def water_rows(self, tid, flagged):
		"""The client's water mask for one tile (painted rows, full, or the blue rule on masked / water-flagged tiles):
		"full", 32 hex rows, or None when dry. The same order as the water painter's tile_mask."""
		key = (tid, flagged)
		if key not in self.water_cache:
			W, rows = self.water_table, None
			if tid in W["painted"]:
				rows = W["painted"][tid]
			elif tid in W["full"]:
				rows = "full"
			elif tid in W["masked"] or flagged:
				art = self.grass.tile_art.art(tid)
				if art is not None:
					m = pd.blue_rule(art)
					rows = pd.mask_to_rows(m) if m.any() else None
			self.water_cache[key] = rows
		return self.water_cache[key]

	def water_view(self, name):
		"""Per cell water key: {"keys": {"tid" or "tid!": rows | "full"}, "flags": "0101..." (the cell's water attribute)}."""
		tiles, attrs = self.grass.maps[name]
		flags = (attrs & pd.WATER_FLAG) != 0
		keys = {}
		for tid, flagged in set(zip(tiles.flatten().tolist(), flags.flatten().tolist())):
			rows = self.water_rows(int(tid), bool(flagged))
			if rows is not None:
				keys["{}{}".format(int(tid), "!" if flagged else "")] = rows
		return {"keys": keys, "flags": "".join("1" if f else "0" for f in flags.flatten().tolist())}

	# ---- the client's grass table: where snow lies ----------------------------------------------------------------
	def load_table(self):
		stamp = int(os.path.getmtime(pd.GENERAL_HBA))
		path = os.path.join(CACHE_DIR, "grass_tiles_{}.json".format(stamp))
		if not os.path.isfile(path):
			done = subprocess.run([self.hbacli, "extract", pd.GENERAL_HBA, TABLE_ENTRY, path], capture_output=True, text=True,
				timeout=HBACLI_TIMEOUT_SECONDS)
			if done.returncode != 0 or not os.path.isfile(path):
				raise SystemExit("cannot extract {} from general.hba: {}".format(TABLE_ENTRY, (done.stderr or done.stdout).strip()))
		with open(path, encoding="utf-8") as handle:
			raw = json.load(handle)
		masks = {}
		for t in raw.get("tiles", []):
			entry = {}
			if t.get("full"):
				entry["full"] = True
			else:
				pd.rows_to_mask(t["rows"])
				entry["rows"] = t["rows"]
			if t.get("dense") is not None:
				entry["dense"] = t["dense"]
			masks[int(t["id"])] = entry
		return raw.get("look", {}), raw.get("view", {}), masks

	def load_no_sky_maps(self):
		"""The client's indoor and dungeon map names (data/map_environments.json): they never get snow. Empty (and a
		warning) when the entry cannot be read, so the painter still lists every map."""
		stamp = int(os.path.getmtime(pd.TILES_HBA))
		path = os.path.join(CACHE_DIR, "map_environments_{}.json".format(stamp))
		try:
			if not os.path.isfile(path):
				done = subprocess.run([self.hbacli, "extract", pd.TILES_HBA, ENVIRONMENTS_ENTRY, path], capture_output=True,
					text=True, timeout=HBACLI_TIMEOUT_SECONDS)
				if done.returncode != 0 or not os.path.isfile(path):
					raise ValueError((done.stderr or done.stdout).strip())
			with open(path, encoding="utf-8-sig") as handle:
				raw = pd.read_jsonc(handle.read())
			return {str(n) for key in ENVIRONMENT_KEYS for n in raw.get(key, [])}
		except (ValueError, OSError, subprocess.SubprocessError) as err:
			log("WARNING: no map environments ({}): indoor and dungeon maps are listed".format(err))
			return set()

	def maps(self):
		return sorted(m for m in self.grass.maps if m not in self.no_sky_maps)

	def map_view(self, name):
		"""grass_data's whole-map view with tiles replaced by the grass table's masks (only the ids that grow grass)."""
		with self.lock:
			view = self.grass.map_view(name)
			ids = view["atlas"]["ids"]
			view["tiles"] = {str(t): self.masks[t] for t in ids if t in self.masks}
			for o in view["objects"]:
				o["category_name"] = fd.CATEGORY_NAMES.get(o["category"], "?")
			view["water"] = self.water_view(name)
			return view

	# ---- real game sprites (players, worn items, creatures): one sheet = a PNG + its frame table with pivots ----------
	def sprite_sheet(self, archive, path):
		"""(png bytes, meta {sheet_w, sheet_h, frames [{x, y, w, h, pivot_x, pivot_y}]}) of one spritesheet entry, cached
		under build/snow_painter/sprites per archive write time; None when the entry is absent."""
		if archive not in SPRITE_ARCHIVES or not SPRITE_PATH_RE.match(path):
			return None
		hba = os.path.join(REPO, "stage", "client", "data", archive + ".hba")
		stamp = int(os.path.getmtime(hba))
		base = os.path.join(SPRITE_CACHE_DIR, "{}_{}_{}".format(archive, stamp, path.replace("/", "_")))
		png_path, meta_path = base + ".png", base + ".json"
		with self.lock:
			if not (os.path.isfile(png_path) and os.path.isfile(meta_path)):
				from PIL import Image
				os.makedirs(SPRITE_CACHE_DIR, exist_ok=True)
				done = subprocess.run([self.hbacli, "inspect", hba, path, "--json"], capture_output=True, text=True, timeout=HBACLI_TIMEOUT_SECONDS)
				if done.returncode != 0:
					return None
				meta = json.loads(done.stdout)["meta"]
				raw_path = base + ".rgba"
				done = subprocess.run([self.hbacli, "extract", hba, path, raw_path], capture_output=True, text=True, timeout=HBACLI_TIMEOUT_SECONDS)
				if done.returncode != 0 or not os.path.isfile(raw_path):
					return None
				with open(raw_path, "rb") as handle:
					raw = handle.read()
				os.remove(raw_path)
				size = (meta["sheet_w"], meta["sheet_h"])
				if len(raw) != size[0] * size[1] * fd.BYTES_PER_PIXEL:
					return None
				Image.frombytes("RGBA", size, raw).save(png_path, optimize=False)
				keep = {"sheet_w": meta["sheet_w"], "sheet_h": meta["sheet_h"],
					"frames": [{k: f[k] for k in ("x", "y", "w", "h", "pivot_x", "pivot_y")} for f in meta["frames"]]}
				with open(meta_path, "w", encoding="utf-8", newline="\n") as handle:
					json.dump(keep, handle, separators=(",", ":"))
			with open(png_path, "rb") as handle:
				png = handle.read()
			with open(meta_path, encoding="utf-8") as handle:
				return png, json.load(handle)

	def player_view(self):
		"""What the page needs to compose players as the client does: the layer rules (entities.hba data/player_layers.json,
		read by player_renderer.cpp) and the appearance tints (the world seed's appearance_colors rows)."""
		with self.lock:
			if self.players is None:
				hba = os.path.join(REPO, "stage", "client", "data", "entities.hba")
				path = os.path.join(CACHE_DIR, "player_layers_{}.json".format(int(os.path.getmtime(hba))))
				if not os.path.isfile(path):
					done = subprocess.run([self.hbacli, "extract", hba, PLAYER_LAYERS_ENTRY, path], capture_output=True, text=True,
						timeout=HBACLI_TIMEOUT_SECONDS)
					if done.returncode != 0 or not os.path.isfile(path):
						raise RuntimeError("no player layer rules: " + (done.stderr or done.stdout).strip())
				with open(path, encoding="utf-8") as handle:
					layers = pd.read_jsonc(handle.read())
				colours = {str(u): {} for u in APPEARANCE_USAGES.values()}
				with open(APPEARANCE_SQL, encoding="utf-8") as handle:
					for usage, cid, r, g, b in APPEARANCE_ROW_RE.findall(handle.read()):
						if usage in colours:
							colours[usage][cid] = [int(r), int(g), int(b)]
				self.players = {"layers": layers, "colours": {name: colours[str(u)] for name, u in APPEARANCE_USAGES.items()},
					"item_tints": self.item_tints()}
			return self.players

	@staticmethod
	def item_tints():
		"""Worn item colours (armor and weapon usages) with their blend mode, {"armor"|"weapon": {id: [mode, r, g, b]}}: the
		six-column appearance_colors rows of every world data migration in order, later rows winning (the seed, not the live
		database; UPDATE statements are not applied). mode 0 = add/subtract offsets, 1 = luminance recolor (tint_recolor.cpp)."""
		out = {name: {} for name in ITEM_TINT_USAGES}
		usages = {str(u): name for name, u in ITEM_TINT_USAGES.items()}
		folder = os.path.dirname(APPEARANCE_SQL)
		for name in sorted(os.listdir(folder)):
			if not name.endswith(".sql"):
				continue
			with open(os.path.join(folder, name), encoding="utf-8") as handle:
				text = handle.read()
			if "appearance_colors" not in text:
				continue
			for block in ITEM_TINT_INSERT_RE.findall(text):
				for usage, cid, mode, r, g, b in ITEM_TINT_ROW_RE.findall(block):
					if usage in usages:
						out[usages[usage]][cid] = [int(mode), int(r), int(g), int(b)]
		return out

	def map_atlas(self, name):
		return self.grass.map_atlas(name)

	def frame_png(self, display_id):
		return self.grass.frame_png(display_id)

	# ---- painted snow caps ----------------------------------------------------------------------------------------
	def load_caps(self):
		caps = {}
		if os.path.isfile(CAPS_PATH):
			with open(CAPS_PATH, encoding="utf-8") as handle:
				raw = json.load(handle)
			for entry in raw.get("caps", []):
				d, w, h = entry["display_id"], entry["w"], entry["h"]
				cap = {"display_id": int(d), "w": int(w), "h": int(h)}
				if entry.get("rle"):
					rle_decode(entry["rle"], w * h)      # refuse to start on a corrupt file
					cap["rle"] = entry["rle"]
				if entry.get("bank_shade") is not None:
					cap["bank_shade"] = clean_bank_shade(entry["bank_shade"])
				caps[int(d)] = cap
		self.caps_revision = file_revision(CAPS_PATH)
		return caps

	def sync_caps(self):
		if file_revision(CAPS_PATH) != self.caps_revision:
			self.caps = self.load_caps()
			log("painted_snow_caps.json changed on disk: reloaded")

	def caps_view(self):
		with self.lock:
			self.sync_caps()
			return {"caps": [self.caps[d] for d in sorted(self.caps)], "revision": self.caps_revision}

	def save_cap(self, body):
		with self.lock:
			self.sync_caps()
			if body.get("revision") != self.caps_revision:
				raise ValueError("painted_snow_caps.json changed in another tab - the page reloads it; save again")
			d, w, h, rle = body.get("display_id"), body.get("w"), body.get("h"), body.get("rle")
			if not is_int(d) or not 0 < d <= MAX_DISPLAY_ID:
				raise ValueError("a display id is required")
			meta = self.grass.frame_meta(d)
			if meta is None:
				raise ValueError("no art for display id {}".format(d))
			if w != meta["w"] or h != meta["h"]:
				raise ValueError("the mask is {}x{}, the art is {}x{}".format(w, h, meta["w"], meta["h"]))
			if not isinstance(rle, str):
				raise ValueError("rle is required")
			values = rle_decode(rle, w * h)
			bank = body.get("bank_shade")
			bank = None if bank is None else clean_bank_shade(bank)
			updated = dict(self.caps)
			entry = {"display_id": d, "w": w, "h": h}
			if any(values):
				entry["rle"] = rle
			if bank is not None:
				entry["bank_shade"] = bank
			if len(entry) > 3:
				updated[d] = entry
			else:
				updated.pop(d, None)      # an all-empty mask with no bank shade is the same as no entry
			self.write_caps(updated)
			return self.caps_revision

	def clear_cap(self, body):
		with self.lock:
			self.sync_caps()
			if body.get("revision") != self.caps_revision:
				raise ValueError("painted_snow_caps.json changed in another tab - the page reloads it; try again")
			d = body.get("display_id")
			if not is_int(d):
				raise ValueError("a display id is required")
			updated = dict(self.caps)
			updated.pop(d, None)
			self.write_caps(updated)
			return self.caps_revision

	def write_caps(self, caps):
		"""Authored JSON: tab indent, LF, no empty lines, one cap per line. Write first, swap after."""
		lines = ["{", '\t"version": {},'.format(CAPS_VERSION), '\t"caps": [']
		body = [json.dumps({k: c[k] for k in CAP_KEYS if k in c}) for _d, c in sorted(caps.items())]
		if body:
			lines.append(",\n".join("\t\t" + b for b in body))
		lines += ["\t]", "}"]
		text = "\n".join(lines) + "\n"
		os.makedirs(CACHE_DIR, exist_ok=True)
		tmp = os.path.join(CACHE_DIR, "painted_snow_caps.json.tmp")
		with open(tmp, "w", encoding="utf-8", newline="\n") as handle:
			handle.write(text)
		os.replace(tmp, CAPS_PATH)
		self.caps = caps
		self.caps_revision = file_revision(CAPS_PATH)


# ---- the snow look presets file: bin/client/dev/snow_look.local.json ---------------------------------------------
# Same format and writer rule as the grass look file (grass_look_menu.md sect. 2-3); a look is {"server": {...}, "client":
# {...}} so the two halves export separately. Re-read, check the revision, change one thing, add 1, write
# <file>.painter.tmp, os.replace it. A file that does not parse is never overwritten.
def default_look():
	return {group: {k: spec[2] for k, spec in specs.items()} for group, specs in LOOK_GROUPS.items()}


def clean_look(look):
	if not isinstance(look, dict):
		raise ValueError("a look must be an object")
	out = {}
	for group, value in look.items():
		if group not in LOOK_GROUPS:
			raise ValueError("unknown look group '{}'".format(group))
		if not isinstance(value, dict):
			raise ValueError("look.{} must be an object".format(group))
		specs, block = LOOK_GROUPS[group], {}
		for key in sorted(value):
			if key not in specs:
				raise ValueError("unknown {} key '{}'".format(group, key))
			low, high = specs[key][0], specs[key][1]
			v = value[key]
			if isinstance(v, bool) or not isinstance(v, (int, float)) or v != v or not low <= v <= high:
				raise ValueError("{}.{} must be a number in [{}, {}]".format(group, key, low, high))
			block[key] = round(float(v), 4)
		out[group] = block
	for group in LOOK_GROUPS:
		out.setdefault(group, {})
	return out


class look_error(Exception):
	"""The look file cannot be read as the format; saving stays off until it is fixed by hand."""


class snow_looks:
	def __init__(self, path):
		self.path = path
		self.lock = threading.RLock()

	def stamp(self):
		try:
			info = os.stat(self.path)
		except OSError:
			return None
		return [info.st_mtime_ns, info.st_size]

	def load_raw(self):
		try:
			with open(self.path, encoding="utf-8") as handle:
				raw = json.load(handle)
		except FileNotFoundError:
			return None
		except (OSError, ValueError) as error:
			raise look_error("snow_look.local.json does not parse: {}".format(error))
		try:
			if not isinstance(raw, dict) or raw.get("format") != LOOK_FORMAT:
				raise ValueError("format is not {}".format(LOOK_FORMAT))
			if not is_int(raw.get("revision")) or raw["revision"] < 0 or not is_int(raw.get("active")):
				raise ValueError("revision or active is not an integer")
			clean_look(raw.get("base"))
			if not isinstance(raw.get("presets"), list):
				raise ValueError("presets is not a list")
			for preset in raw["presets"]:
				if not isinstance(preset, dict) or not isinstance(preset.get("name"), str):
					raise ValueError("a preset has no name")
				clean_look(preset.get("look"))
		except ValueError as error:
			raise look_error("snow_look.local.json is not in the format: {}".format(error))
		return raw

	def view(self):
		with self.lock:
			stamp = self.stamp()
			try:
				raw = self.load_raw()
			except look_error as error:
				return {"present": True, "error": str(error), "stamp": stamp, "revision": None, "active": 0, "presets": []}
			if raw is None:
				return {"present": False, "error": None, "stamp": stamp, "revision": 0, "active": 0, "presets": []}
			active = raw["active"] if 0 <= raw["active"] < len(raw["presets"]) else 0
			return {"present": bool(raw["presets"]), "error": None, "stamp": stamp, "revision": raw["revision"], "active": active,
				"presets": [{"name": p["name"], "look": clean_look(p["look"])} for p in raw["presets"]]}

	def change(self, revision, edit):
		with self.lock:
			raw = self.load_raw()
			if raw is None:      # missing: a new file, revision starts at 1, base = the built-in starting values
				raw = {"format": LOOK_FORMAT, "revision": 0, "active": 0, "base": default_look(), "presets": []}
			elif raw["revision"] != revision:
				raise ValueError(LOOK_CONFLICT)
			edit(raw)
			raw["revision"] += 1
			text = json.dumps(raw, indent="\t") + "\n"
			os.makedirs(os.path.dirname(self.path), exist_ok=True)
			tmp = self.path + LOOK_SCRATCH_SUFFIX
			with open(tmp, "w", encoding="utf-8", newline="\n") as handle:
				handle.write(text)
			os.replace(tmp, self.path)
			return raw["revision"]

	def set_active(self, index, revision):
		def edit(raw):
			if not is_int(index) or not 0 <= index < len(raw["presets"]):
				raise ValueError("no such preset")
			raw["active"] = index
		return self.change(revision, edit)

	def save_preset(self, index, look, revision):
		cleaned = clean_look(look)

		def edit(raw):
			if not is_int(index) or not 0 <= index < len(raw["presets"]):
				raise ValueError("no such preset")
			raw["presets"][index]["look"] = cleaned
		return self.change(revision, edit)

	def add_preset(self, name, look, revision):
		cleaned = clean_look(look)
		if not isinstance(name, str) or not LOOK_NAME_RE.fullmatch(name) or not name.strip():
			raise ValueError("a preset name is 1-48 printable ASCII characters")

		def edit(raw):
			if any(p["name"].lower() == name.lower() for p in raw["presets"]):
				raise ValueError("a preset with that name exists")
			raw["presets"].append({"name": name, "look": cleaned})
			raw["active"] = len(raw["presets"]) - 1
		return self.change(revision, edit)


def specs_view():
	return {group: {k: list(v) for k, v in specs.items()} for group, specs in LOOK_GROUPS.items()}
