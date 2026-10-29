"""Render .map walkability as PNGs, to plan where mining rocks may spawn.

Reads the compiled HBM1 map through src/tools/map_footprint_strip/hbm_file.py (the format is
shared/game/map_file.h). Tile flags: blocked 0x01, water 0x04. Walkable here = the movement rule,
map_data::is_passable (in bounds, not blocked, not water). A "real wall" is a blocked, non-water,
in-bounds tile (the file cannot tell a dungeon wall from a tree or building footprint).

Mode 1 (default): per map, <map>.png (every wall-adjacent tile orange) and <map>_walls.png (real
wall only), 1 px per tile scaled x4 nearest neighbour.

Mode 2 (--sheets): the narrowed rock candidates, three 6K contact sheets (any shape, straight
runs, nooks and inside corners). Pipeline, each step a flag:
  1 reachable      keep walkable components >= --min-component tiles (--largest-only: just the largest)
  2 choke points   drop articulation points of the walkable grid (iterative Tarjan)
  3 passage width  narrowest walkable run through the tile over 4 axes must be >= --min-width
                   (counts at --min-width+1 are reported too: a rock never leaves less than that)
  5 entrances      drop tiles within --entrance-clearance tiles of an exit tile or fixed arrival tile (map_teleports, seed SQL)
  6 wall shape     any | straight (wall continues 3+ tiles in line) | nook (2+ wall neighbours, or
                   one plus a wall diagonal on the far side = inside corner)
  7 spacing        greedy Poisson-disc thin to --spacing tiles, fixed --seed
A flag value of 0 disables its step. Steps run in the order above (shape before spacing).

usage: python src/tools/scripts/render_walkability.py [--maps-dir DIR] [--out-dir DIR] map [map ...]
       python src/tools/scripts/render_walkability.py --sheets [filter flags] map [map ...]
"""

import argparse
import math
import os
import random
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "map_footprint_strip"))

import hbm_file  # noqa: E402
from PIL import Image, ImageDraw, ImageFont  # noqa: E402

REPO = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
DEFAULT_MAPS_DIR = os.path.join(REPO, "stage", "shared", "maps")
DEFAULT_OUT_DIR = os.path.join(REPO, ".claude", "scratch", "rock_maps")
SEED_DIR = os.path.join(REPO, "stage", "server", "db", "world", "data")
SCALE = 4
HEADER_HEIGHT = 40
MARGIN = 6

COLOR_WALKABLE = (200, 200, 200)
COLOR_BLOCKED = (40, 40, 48)
COLOR_WATER = (60, 110, 190)
COLOR_CANDIDATE = (255, 140, 0)
COLOR_FILTERED = (95, 70, 55)       # a wall-adjacent tile the filters dropped: dark rock
COLOR_NARROW = (225, 40, 40)        # red overlay: walkable tile with passage width <= 2
NARROW_ALPHA = 0.65
COLOR_BACKGROUND = (20, 20, 20)
COLOR_TEXT = (240, 240, 240)
NEIGHBOURS_4 = ((1, 0), (-1, 0), (0, 1), (0, -1))
NEIGHBOURS_8 = NEIGHBOURS_4 + ((1, 1), (1, -1), (-1, 1), (-1, -1))
WIDTH_AXES = ((1, 0), (0, 1), (1, 1), (1, -1))

DEFAULT_MIN_COMPONENT = 100         # tiles: a pocket smaller than this is unreachable decoration
DEFAULT_MIN_WIDTH = 3               # user rule: avoid 2-tile-wide corridors
DEFAULT_ENTRANCE_CLEARANCE = 50     # tiles from an exit tile or a fixed arrival tile (user rule)
DEFAULT_SPACING = 5                 # tiles between kept rocks
DEFAULT_SEED = 1999
COLOR_EXIT = (0, 230, 255)
COLOR_ARRIVAL = (255, 0, 220)
COLOR_MARK_OUTLINE = (10, 10, 10)
MARKER_TILES = 3                    # marker square size in tiles, so it reads at 6K
MARKER_OUTLINE_PX = 3
RING_ALPHA = 70                     # faint clearance ring
LABEL_GAP = 8                      # px between the marker row and a label
MARKER_LABEL_MIN = 34               # label font px floor
MARKER_LABEL_TILES = 5              # label font height in tiles
VEIN_IMAGE_PX = 3000                # target width of a vein render
VEIN_ADJACENT = 2                   # veins this close (tiles) never share a colour
VEIN_LABEL_MIN = 18
VEIN_LABEL_TILES = 1                # label font height in tiles
VEIN_LABEL_STROKE = 3
VEIN_MARKER_LABEL_PX = 34
DEFAULT_VEIN_MAX = 20
DEFAULT_VEIN_MIN = 4
VEIN_PALETTE = ((230, 60, 60), (255, 150, 0), (235, 215, 40), (130, 215, 50), (40, 170, 90), (70, 120, 255),
                (150, 90, 230), (170, 110, 60), (255, 120, 170), (20, 110, 110))
DEFAULT_INFLUENCE = 16              # tiles: a vein with live rocks blocks every vein this close
DEFAULT_SIM_RUNS = 200              # headless seeds for the spread statistics
SNAPSHOTS = 3                       # rendered seeds per map
VEIN_CAP_DIVISOR = 3                # per-vein cap = ceil(length / this)
SIM_IMAGE_PX = 3000                 # width of the whole snapshot strip
SIM_PANEL_GAP = 24
SIM_PANEL_HEADER = 70
SIM_TITLE_HEIGHT = 150
SIM_PANEL_HEADER_SIZE = 30
SIM_MARKER_LABEL_PX = 22
SIM_DIM = 0.25                      # blocked veins keep this share of their colour over the floor
SIM_ROCK_DIAMETER_TILES = 2
SIM_SHARE_HIGH = 0.20               # "often active" threshold
SIM_SHARE_LOW = 0.05                # "rarely active" threshold
SIM_PALETTE = tuple(c for c in VEIN_PALETTE if c != COLOR_CANDIDATE)  # orange is the rock colour
DEFAULT_RESPAWN_HOURS = 2           # a mined-out rock's slot respawns this long after the mining
DEFAULT_TILE_COOLDOWN_HOURS = 24    # a tile cannot hold a rock again for this long after one is mined
DEFAULT_SIM_DAYS = 7
DEFAULT_MINE_MEAN_HOURS = 1         # mean of the exponential time until a live rock is mined out
MINUTES_PER_HOUR = 60
MINUTES_PER_DAY = 1440
SPARK_CHARS = " ._-=+*#"            # ASCII sparkline levels, low to high
SPARK_WIDTH = 84                    # two hours per character over seven days
HEAT_NEVER = (150, 165, 185)        # a vein tile no rock ever spawned on
HEAT_NO_VEIN = (190, 170, 215)      # eligible tile in a run too short to be a vein
HEAT_RAMP = ((255, 240, 150), (255, 140, 0), (200, 30, 30), (80, 0, 90))
HEAT_BAR_PX = 600
DEFAULT_DENSITY = 50                # the one per-map knob, 0-100: 100 = POOL_MAX_FRACTION of the pool live at once
DENSITY_SCALE = 100
POOL_MAX_FRACTION_DIVISOR = 20      # global max_fraction = 1/20: density 100 caps at 5% of the pool
DEFAULT_DENSITY_SWEEP = "25,50,100"
DEFAULT_CLUSTER_CHANCE = 0.5        # near-chance of a new cluster
DEFAULT_CLUSTER_RADIUS = 4          # tiles (Euclidean) from any rock of the cluster
DEFAULT_CLUSTER_STEP = 0.2          # chance lost per hit with --cluster-decay step
CLUSTER_CLOSE_BELOW = 0.05          # a chance under this becomes 0: the cluster is closed
DEFAULT_POOL_RUNS = 20              # timed seeds pooled for the cluster statistics
FREE_TILE_SAMPLES = 300             # random probes for a free pool tile before a full scan
POOL_SIZE_BINS = (1, 2, 3, 4, 5)    # cluster sizes counted; the last bin is "or more"
POOL_LINE_WIDTH = 2
SIM_STACK_ABOVE_TILES = 250         # maps larger than this stack their snapshots vertically
NARROW_MAX = 2                   # a passage this wide or less is a 2-wide (or thinner) corridor
STRAIGHT_RUN_MIN = 3                # wall tiles in a line for a straight run
NOOK_WALL_NEIGHBOURS = 2

SHEET_WIDTH = 6144
SHEET_COLUMNS = 4
SHEET_GAP = 24
SHEET_TITLE_HEIGHT = 150
LABEL_NAME_SIZE = 72
LABEL_COUNT_SIZE = 48
LEGEND_SIZE = 40
TITLE_SIZE = 56
FONT_BOLD = "C:/Windows/Fonts/arialbd.ttf"
FONT_REGULAR = "C:/Windows/Fonts/arial.ttf"
SHAPES = (("any", "any wall shape"), ("straight", "straight wall runs only"),
          ("nook", "nooks and inside corners only"))


# =========================================================================================================
# loading
# =========================================================================================================

class tilemap:
	def __init__(self, name, path):
		m = hbm_file.hbm_file.read(path)
		self.name = name
		self.w = m.width
		self.h = m.height
		attrs = m.attributes()
		self.water = [bool(a & hbm_file.FLAG_WATER) for a in attrs]
		self.blocked = [bool(a & hbm_file.FLAG_BLOCKED) for a in attrs]
		self.walk = [not b and not w for b, w in zip(self.blocked, self.water)]
		self.wall = [b and not w for b, w in zip(self.blocked, self.water)]

	def inb(self, x, y):
		return 0 <= x < self.w and 0 <= y < self.h

	def is_wall(self, x, y):
		return self.inb(x, y) and self.wall[y * self.w + x]

	def is_walk(self, x, y):
		return self.inb(x, y) and self.walk[y * self.w + x]


def load_teleport_rows():
	"""[(source_map, sx, sy, dest_map, dx, dy)] (lowercase names) from the world seed data (map_teleports)."""
	row = re.compile(r"^\s*\((\d+), '([^']+)', (\d+), (\d+), '([^']+)', (-?\d+), (-?\d+)\)")
	by_id = {}
	for fname in sorted(os.listdir(SEED_DIR)):
		if not fname.endswith(".sql"):
			continue
		with open(os.path.join(SEED_DIR, fname), encoding="utf-8", errors="replace") as handle:
			in_block = False
			for line in handle:
				if line.startswith("INSERT OR REPLACE INTO"):
					in_block = '"map_teleports"' in line
					continue
				if in_block:
					found = row.match(line)
					if found:
						by_id[int(found.group(1))] = (found.group(2).lower(), int(found.group(3)), int(found.group(4)),
						                              found.group(5).lower(), int(found.group(6)), int(found.group(7)))
					elif not line.strip().startswith("("):
						in_block = False
	return list(by_id.values())


def load_teleports(rows):
	"""{map_name_lower: [(x, y)]}: exit (source) tiles plus fixed arrival tiles (dest >= 0) per map."""
	result = {}
	for name, x, y, dest, dx, dy in rows:
		result.setdefault(name, []).append((x, y))
		if dx >= 0 and dy >= 0:
			result.setdefault(dest, []).append((dx, dy))
	return {name: sorted(set(tiles)) for name, tiles in result.items()}


def cluster_tiles(tiles):
	"""Group (x, y, key) tiles that share a key and touch 8-way; returns lists of (x, y)."""
	parent = list(range(len(tiles)))

	def find(a):
		while parent[a] != a:
			parent[a] = parent[parent[a]]
			a = parent[a]
		return a

	where = {(x, y, key): n for n, (x, y, key) in enumerate(tiles)}
	for n, (x, y, key) in enumerate(tiles):
		for dx, dy in NEIGHBOURS_8:
			m = where.get((x + dx, y + dy, key))
			if m is not None:
				parent[find(n)] = find(m)
	groups = {}
	for n, (x, y, key) in enumerate(tiles):
		groups.setdefault(find(n), (key, []))[1].append((x, y))
	return list(groups.values())


def map_markers(name, rows):
	"""(exits, arrivals, unresolved): [(label_text, [(x, y)])] for this map's teleports and landings."""
	exits = [(x, y, dest) for src, x, y, dest, _dx, _dy in rows if src == name]
	arrivals = [(dx, dy, src) for src, _x, _y, dest, dx, dy in rows if dest == name and dx >= 0 and dy >= 0]
	unresolved = sum(1 for _src, _x, _y, dest, dx, dy in rows if dest == name and (dx < 0 or dy < 0))
	exit_groups = [("-> " + key, pts) for key, pts in cluster_tiles(exits)]
	arrival_groups = [("<- from " + key, pts) for key, pts in cluster_tiles(sorted(set(arrivals)))]
	return exit_groups, arrival_groups, unresolved


# =========================================================================================================
# legacy per-map render
# =========================================================================================================

def classify(t):
	"""(any-wall-adjacent, real-wall-adjacent) flat bool lists over walkable tiles."""
	cand_any = [False] * (t.w * t.h)
	cand_wall = [False] * (t.w * t.h)
	for y in range(t.h):
		for x in range(t.w):
			i = y * t.w + x
			if not t.walk[i]:
				continue
			for dx, dy in NEIGHBOURS_4:
				nx, ny = x + dx, y + dy
				if not t.inb(nx, ny):
					cand_any[i] = True
				elif t.blocked[ny * t.w + nx]:
					cand_any[i] = True
					if not t.water[ny * t.w + nx]:
						cand_wall[i] = True
	return cand_any, cand_wall


def render(t, cand, title):
	image = Image.new("RGB", (t.w, t.h), COLOR_BLOCKED)
	pixels = image.load()
	for y in range(t.h):
		for x in range(t.w):
			i = y * t.w + x
			if cand[i]:
				pixels[x, y] = COLOR_CANDIDATE
			elif t.walk[i]:
				pixels[x, y] = COLOR_WALKABLE
			elif t.water[i]:
				pixels[x, y] = COLOR_WATER
	image = image.resize((t.w * SCALE, t.h * SCALE), Image.NEAREST)
	canvas_w = max(image.width + 2 * MARGIN, 520)
	canvas = Image.new("RGB", (canvas_w, image.height + HEADER_HEIGHT + 2 * MARGIN), COLOR_BACKGROUND)
	draw = ImageDraw.Draw(canvas)
	draw.text((MARGIN, MARGIN), "{} ({}x{} tiles) - {}".format(t.name, t.w, t.h, title), fill=COLOR_TEXT)
	x = MARGIN
	for label, color in (("walkable", COLOR_WALKABLE), ("unwalkable", COLOR_BLOCKED),
	                     ("water", COLOR_WATER), ("rock candidate", COLOR_CANDIDATE)):
		draw.rectangle((x, MARGIN + 18, x + 10, MARGIN + 28), fill=color, outline=COLOR_TEXT)
		draw.text((x + 14, MARGIN + 17), label, fill=COLOR_TEXT)
		x += 14 + 8 * len(label) + 14
	canvas.paste(image, (MARGIN, HEADER_HEIGHT + MARGIN))
	return canvas


# =========================================================================================================
# filters
# =========================================================================================================

def components(t, connectivity):
	"""(label list, sizes list) of walkable components; label -1 for non-walkable."""
	steps = NEIGHBOURS_4 if connectivity == 4 else NEIGHBOURS_8
	label = [-1] * (t.w * t.h)
	sizes = []
	for start in range(t.w * t.h):
		if not t.walk[start] or label[start] != -1:
			continue
		comp = len(sizes)
		label[start] = comp
		stack = [start]
		count = 0
		while stack:
			i = stack.pop()
			count += 1
			x, y = i % t.w, i // t.w
			for dx, dy in steps:
				nx, ny = x + dx, y + dy
				if t.inb(nx, ny):
					j = ny * t.w + nx
					if t.walk[j] and label[j] == -1:
						label[j] = comp
						stack.append(j)
		sizes.append(count)
	return label, sizes


def articulation_points(t, connectivity):
	"""Set of walkable tile indexes whose removal splits their component. Iterative Tarjan."""
	steps = NEIGHBOURS_4 if connectivity == 4 else NEIGHBOURS_8
	n = t.w * t.h
	disc = [0] * n
	low = [0] * n
	found = set()
	timer = 0

	def nbrs(i):
		x, y = i % t.w, i // t.w
		out = []
		for dx, dy in steps:
			nx, ny = x + dx, y + dy
			if t.inb(nx, ny) and t.walk[ny * t.w + nx]:
				out.append(ny * t.w + nx)
		return out

	for root in range(n):
		if not t.walk[root] or disc[root]:
			continue
		timer += 1
		disc[root] = low[root] = timer
		root_children = 0
		stack = [(root, -1, nbrs(root), 0)]
		while stack:
			node, parent, adj, idx = stack.pop()
			if idx < len(adj):
				stack.append((node, parent, adj, idx + 1))
				nxt = adj[idx]
				if nxt == parent:
					continue
				if disc[nxt]:
					low[node] = min(low[node], disc[nxt])
				else:
					timer += 1
					disc[nxt] = low[nxt] = timer
					if node == root:
						root_children += 1
					stack.append((nxt, node, nbrs(nxt), 0))
			elif stack:
				up = stack[-1][0]
				low[up] = min(low[up], low[node])
				if up != root and low[node] >= disc[up]:
					found.add(up)
		if root_children > 1:
			found.add(root)
	return found


def passage_widths(t):
	"""Per tile: the narrowest walkable run (in tiles) through it over the four axes; 0 if not walkable."""
	n = t.w * t.h
	width = [0] * n
	for i in range(n):
		if t.walk[i]:
			width[i] = n
	for dx, dy in WIDTH_AXES:
		for y in range(t.h):
			for x in range(t.w):
				if not t.walk[y * t.w + x] or t.is_walk(x - dx, y - dy):
					continue
				run = []
				cx, cy = x, y
				while t.is_walk(cx, cy):
					run.append(cy * t.w + cx)
					cx += dx
					cy += dy
				for i in run:
					if len(run) < width[i]:
						width[i] = len(run)
	return width


# HB-0676: a pool tile must lie inside a fully walkable square of this side. A gap at a knight's-move slope crosses
# none of the four width axes (it measures 4+ on each), so only a square clearance catches it.
CLEARANCE_SQUARE = 3


def clearance_ok(t):
	"""Per tile: True when some CLEARANCE_SQUARE x CLEARANCE_SQUARE square containing it is fully walkable."""
	w, h, side = t.w, t.h, CLEARANCE_SQUARE
	sat = [[0] * (w + 1) for _ in range(h + 1)]
	for y in range(h):
		row = 0
		for x in range(w):
			row += 1 if t.walk[y * w + x] else 0
			sat[y + 1][x + 1] = sat[y][x + 1] + row
	full = [False] * (w * h)  # full[top-left] : the square starting there is all walkable
	for y in range(h - side + 1):
		for x in range(w - side + 1):
			total = sat[y + side][x + side] - sat[y][x + side] - sat[y + side][x] + sat[y][x]
			full[y * w + x] = total == side * side
	ok = [False] * (w * h)
	for y in range(h - side + 1):
		for x in range(w - side + 1):
			if full[y * w + x]:
				for oy in range(side):
					for ox in range(side):
						ok[(y + oy) * w + x + ox] = True
	return ok


def wall_dirs(t, x, y):
	return [(dx, dy) for dx, dy in NEIGHBOURS_4 if t.is_wall(x + dx, y + dy)]


def is_straight(t, x, y):
	dirs = wall_dirs(t, x, y)
	if len(dirs) != 1:
		return False
	dx, dy = dirs[0]
	px, py = abs(dy), abs(dx)  # step along the wall

	def good(cx, cy):
		return t.is_walk(cx, cy) and t.is_wall(cx + dx, cy + dy)

	run = 1
	for sign in (1, -1):
		k = 1
		while good(x + sign * px * k, y + sign * py * k):
			run += 1
			k += 1
	return run >= STRAIGHT_RUN_MIN


def is_nook(t, x, y):
	dirs = wall_dirs(t, x, y)
	if len(dirs) >= NOOK_WALL_NEIGHBOURS:
		return True
	if len(dirs) == 1:
		dx, dy = dirs[0]
		px, py = abs(dy), abs(dx)
		for sign in (1, -1):
			if t.is_wall(x - dx + sign * px, y - dy + sign * py):
				return True
	return False


def poisson_thin(t, tiles, spacing, seed):
	if spacing <= 0:
		return set(tiles)
	order = sorted(tiles)
	random.Random("{}:{}".format(seed, t.name)).shuffle(order)
	cell = max(1, spacing)
	grid = {}
	kept = set()
	for i in order:
		x, y = i % t.w, i // t.w
		cx, cy = x // cell, y // cell
		clash = False
		for gx in range(cx - 1, cx + 2):
			for gy in range(cy - 1, cy + 2):
				for ox, oy in grid.get((gx, gy), ()):
					if math.hypot(ox - x, oy - y) < spacing:
						clash = True
						break
				if clash:
					break
			if clash:
				break
		if not clash:
			grid.setdefault((cx, cy), []).append((x, y))
			kept.add(i)
	return kept


def narrow_rocks(t, args, teleports):
	"""Run the pipeline; returns (stats dict, {shape: kept set}, width list)."""
	stats = {}
	cand = {i for i in range(t.w * t.h) if t.walk[i] and wall_dirs(t, i % t.w, i // t.w)}
	stats["base"] = len(cand)
	label, sizes = components(t, args.connectivity)
	stats["components"] = len(sizes)
	if sizes:
		if args.largest_only:
			keep = {sizes.index(max(sizes))}
		else:
			keep = {c for c, s in enumerate(sizes) if s >= args.min_component}
		cand = {i for i in cand if label[i] in keep}
	stats["reachable"] = len(cand)
	if args.no_choke:
		stats["not_choke"] = len(cand)
	else:
		cuts = articulation_points(t, args.connectivity)
		stats["articulation_points"] = len(cuts)
		cand = {i for i in cand if i not in cuts}
		stats["not_choke"] = len(cand)
	width = passage_widths(t)
	stats["w_ge_%d" % (args.min_width + 1)] = sum(1 for i in cand if width[i] >= args.min_width + 1)
	cand = {i for i in cand if width[i] >= args.min_width}
	stats["w_ge_%d" % args.min_width] = len(cand)
	roomy = clearance_ok(t)
	cand = {i for i in cand if roomy[i]}
	stats["clear_%dx%d" % (CLEARANCE_SQUARE, CLEARANCE_SQUARE)] = len(cand)
	near = teleports.get(t.name.lower(), [])
	stats["teleports"] = len(near)
	if args.entrance_clearance > 0 and near:
		cand = {i for i in cand if all(math.hypot(i % t.w - tx, i // t.w - ty) > args.entrance_clearance
		                               for tx, ty in near)}
	stats["entrance_ok"] = len(cand)
	shapes = {}
	for key, _ in SHAPES:
		if key == "straight":
			pool = {i for i in cand if is_straight(t, i % t.w, i // t.w)}
		elif key == "nook":
			pool = {i for i in cand if is_nook(t, i % t.w, i // t.w)}
		else:
			pool = cand
		stats["shape_" + key] = len(pool)
		shapes[key] = poisson_thin(t, pool, args.spacing, args.seed)
		stats["final_" + key] = len(shapes[key])
	shapes["_eligible"] = cand  # the hard filters only (no shape, no spacing): the vein pool
	return stats, shapes, width


# =========================================================================================================
# contact sheets
# =========================================================================================================

def font(path, size):
	try:
		return ImageFont.truetype(path, size)
	except OSError:
		return ImageFont.load_default()


def render_filtered(t, kept, width, base_cand, clean):
	image = Image.new("RGB", (t.w, t.h), COLOR_BLOCKED)
	px = image.load()
	for i in range(t.w * t.h):
		x, y = i % t.w, i // t.w
		if i in kept:
			px[x, y] = COLOR_CANDIDATE
		elif t.walk[i]:
			if clean:
				px[x, y] = COLOR_WALKABLE
			elif width[i] <= NARROW_MAX:
				base = COLOR_WALKABLE
				px[x, y] = tuple(int(base[k] * (1 - NARROW_ALPHA) + COLOR_NARROW[k] * NARROW_ALPHA) for k in range(3))
			elif i in base_cand:
				px[x, y] = COLOR_FILTERED
			else:
				px[x, y] = COLOR_WALKABLE
		elif t.water[i] and not clean:
			px[x, y] = COLOR_WATER
	return image


def clearance_ring(t, tiles, radius):
	"""Boundary tiles of the union of discs of `radius` around the teleport tiles."""
	inside = set()
	for tx, ty in tiles:
		for y in range(ty - radius, ty + radius + 1):
			for x in range(tx - radius, tx + radius + 1):
				if t.inb(x, y) and math.hypot(x - tx, y - ty) <= radius:
					inside.add((x, y))
	return [(x, y) for x, y in inside if any((x + dx, y + dy) not in inside for dx, dy in NEIGHBOURS_4)]


def draw_markers(image, t, scale, exits, arrivals, tele_tiles, radius, clean, label_px=None):
	if radius > 0 and tele_tiles and not clean:
		overlay = Image.new("RGBA", image.size, (0, 0, 0, 0))
		od = ImageDraw.Draw(overlay)
		for x, y in clearance_ring(t, tele_tiles, radius):
			od.rectangle((x * scale, y * scale, (x + 1) * scale - 1, (y + 1) * scale - 1), fill=COLOR_EXIT + (RING_ALPHA,))
		image.paste(Image.alpha_composite(image.convert("RGBA"), overlay).convert("RGB"))
	draw = ImageDraw.Draw(image)
	half = MARKER_TILES * scale / 2.0
	lab_font = font(FONT_BOLD, label_px or max(MARKER_LABEL_MIN, MARKER_LABEL_TILES * scale))
	for groups, color in ((exits, COLOR_EXIT), (arrivals, COLOR_ARRIVAL)):
		for _label, pts in groups:
			for x, y in pts:
				cx, cy = (x + 0.5) * scale, (y + 0.5) * scale
				draw.rectangle((cx - half - MARKER_OUTLINE_PX, cy - half - MARKER_OUTLINE_PX,
				                cx + half + MARKER_OUTLINE_PX, cy + half + MARKER_OUTLINE_PX), fill=COLOR_MARK_OUTLINE)
		for _label, pts in groups:
			for x, y in pts:
				cx, cy = (x + 0.5) * scale, (y + 0.5) * scale
				draw.rectangle((cx - half, cy - half, cx + half, cy + half), fill=color)
	for groups, color, above in ((exits, COLOR_EXIT, True), (arrivals, COLOR_ARRIVAL, False)):
		for label, pts in groups:
			cx = (sum(p[0] for p in pts) / len(pts) + 0.5) * scale
			cy = (sum(p[1] for p in pts) / len(pts) + 0.5) * scale
			box = draw.textbbox((0, 0), label, font=lab_font)
			tw, th = box[2] - box[0], box[3] - box[1]
			lx = cx + half + 10 + (max(abs(p[0] - sum(q[0] for q in pts) / len(pts)) for p in pts) * scale)
			if lx + tw > image.width - 4:
				lx = cx - half - 10 - tw - (max(abs(p[0] - sum(q[0] for q in pts) / len(pts)) for p in pts) * scale)
			lx = max(4, min(lx, image.width - tw - 4))
			# exit labels sit above the marker row, arrival labels below: a landing is often beside its exit
			ly = cy - th - LABEL_GAP if above else cy + LABEL_GAP
			ly = max(4, min(ly, image.height - th - 4))
			draw.rectangle((lx - 5, ly - 5, lx + tw + 5, ly + th + 8), fill=(10, 10, 10))
			draw.text((lx - box[0], ly - box[1]), label, font=lab_font, fill=color)


def build_veins(t, eligible, vein_min, vein_max):
	"""Veins from the eligible tiles: 8-connected runs, split in BFS order from one end into near-equal chunks
	of at most vein_max, runs shorter than vein_min dropped. Returns (veins, dropped_runs, dropped_tiles)."""
	seen = set()
	veins = []
	dropped_runs = 0
	dropped_tiles = 0

	def bfs_order(start, members):
		order = [start]
		visited = {start}
		head = 0
		while head < len(order):
			i = order[head]
			head += 1
			x, y = i % t.w, i // t.w
			for dx, dy in NEIGHBOURS_8:
				nx, ny = x + dx, y + dy
				j = ny * t.w + nx
				if t.inb(nx, ny) and j in members and j not in visited:
					visited.add(j)
					order.append(j)
		return order

	for start in sorted(eligible):
		if start in seen:
			continue
		run = bfs_order(start, eligible)
		seen.update(run)
		if len(run) < vein_min:
			dropped_runs += 1
			dropped_tiles += len(run)
			continue
		order = bfs_order(run[-1], eligible)  # from one end: the tile farthest from the arbitrary start
		parts = max(1, -(-len(order) // vein_max))
		base, extra = divmod(len(order), parts)
		pos = 0
		for k in range(parts):
			size = base + (1 if k < extra else 0)
			veins.append(order[pos:pos + size])
			pos += size
	return veins, dropped_runs, dropped_tiles


def colour_veins(t, veins, palette_size=None):
	"""Greedy colouring: veins within 2 tiles of each other never share a palette colour."""
	owner = {}
	for n, vein in enumerate(veins):
		for i in vein:
			owner[i] = n
	colours = []
	for n, vein in enumerate(veins):
		used = set()
		for i in vein:
			x, y = i % t.w, i // t.w
			for dy in range(-VEIN_ADJACENT, VEIN_ADJACENT + 1):
				for dx in range(-VEIN_ADJACENT, VEIN_ADJACENT + 1):
					m = owner.get((y + dy) * t.w + x + dx) if t.inb(x + dx, y + dy) else None
					if m is not None and m < n:
						used.add(colours[m])
		c = 0
		while c in used:
			c += 1
		colours.append(c % palette_size if palette_size else c)
	return colours


def render_veins(t, eligible, args, markers):
	veins, dropped_runs, dropped_tiles = build_veins(t, eligible, args.vein_min, args.vein_max)
	colours = colour_veins(t, veins)
	scale = max(1, VEIN_IMAGE_PX // max(t.w, t.h))
	image = Image.new("RGB", (t.w, t.h), COLOR_BLOCKED)
	px = image.load()
	for i in range(t.w * t.h):
		if t.walk[i]:
			px[i % t.w, i // t.w] = COLOR_WALKABLE
	for vein, c in zip(veins, colours):
		for i in vein:
			px[i % t.w, i // t.w] = VEIN_PALETTE[c % len(VEIN_PALETTE)]
	image = image.resize((t.w * scale, t.h * scale), Image.NEAREST)
	draw = ImageDraw.Draw(image)
	vfont = font(FONT_BOLD, max(VEIN_LABEL_MIN, VEIN_LABEL_TILES * scale))
	for n, vein in enumerate(veins, 1):
		cx = (sum(i % t.w for i in vein) / len(vein) + 0.5) * scale
		cy = (sum(i // t.w for i in vein) / len(vein) + 0.5) * scale
		draw.text((cx, cy), "V{} ({})".format(n, len(vein)), font=vfont, fill=(255, 255, 255), anchor="mm",
		          stroke_width=VEIN_LABEL_STROKE, stroke_fill=(0, 0, 0))
	exits, arrivals, _unres = markers
	draw_markers(image, t, scale, exits, arrivals, [], 0, True, VEIN_MARKER_LABEL_PX)
	lengths = sorted(len(v) for v in veins)
	mean = sum(lengths) / len(lengths) if lengths else 0.0
	median = (lengths[len(lengths) // 2] + lengths[(len(lengths) - 1) // 2]) / 2.0 if lengths else 0.0
	head_h = 170
	canvas = Image.new("RGB", (image.width + 2 * MARGIN * 4, image.height + head_h + MARGIN * 8), COLOR_BACKGROUND)
	d = ImageDraw.Draw(canvas)
	d.text((MARGIN * 4, 14), "{} - {} veins, {} eligible tiles, mean length {:.1f}, median {:.1f} (vein {}-{} tiles)".format(
		t.name, len(veins), len(eligible), mean, median, args.vein_min, args.vein_max),
		font=font(FONT_BOLD, 52), fill=COLOR_TEXT)
	small = font(FONT_REGULAR, LEGEND_SIZE)
	lx = MARGIN * 4
	for label, color in (("walkable", COLOR_WALKABLE), ("wall", COLOR_BLOCKED), ("exit (-> dest)", COLOR_EXIT),
	                     ("arrival (<- from)", COLOR_ARRIVAL)):
		d.rectangle((lx, 100, lx + 36, 136), fill=color, outline=COLOR_TEXT)
		d.text((lx + 48, 96), label, font=small, fill=COLOR_TEXT)
		lx += 48 + int(d.textlength(label, font=small)) + 60
	for c in range(min(len(VEIN_PALETTE), max(colours) + 1 if colours else 0)):
		d.rectangle((lx, 100, lx + 36, 136), fill=VEIN_PALETTE[c], outline=COLOR_TEXT)
		lx += 44
	d.text((lx + 10, 96), "veins (colour cycles; label = Vn (tiles))", font=small, fill=COLOR_TEXT)
	canvas.paste(image, (MARGIN * 4, head_h + MARGIN * 4))
	return canvas, lengths, mean, median, dropped_runs, dropped_tiles


def vein_neighbours(t, veins, distance):
	"""Per vein, the set of other veins whose nearest tile is within `distance` tiles."""
	pts = [[(i % t.w, i // t.w) for i in v] for v in veins]
	boxes = [(min(p[0] for p in v), min(p[1] for p in v), max(p[0] for p in v), max(p[1] for p in v)) for v in pts]
	limit = distance * distance
	near = [set() for _ in veins]
	for a in range(len(veins)):
		ax0, ay0, ax1, ay1 = boxes[a]
		for b in range(a + 1, len(veins)):
			bx0, by0, bx1, by1 = boxes[b]
			if bx0 - ax1 > distance or ax0 - bx1 > distance or by0 - ay1 > distance or ay0 - by1 > distance:
				continue
			if any((px - qx) ** 2 + (py - qy) ** 2 <= limit for px, py in pts[a] for qx, qy in pts[b]):
				near[a].add(b)
				near[b].add(a)
	return near


def simulate_spawn(veins, near, seed):
	"""The spawn model: cap ceil(len/3) rocks per vein, an active vein blocks its neighbours, weighted random
	pick among unblocked veins under their cap, random free tile. Returns the live rock tiles per vein."""
	rng = random.Random(seed)
	caps = [-(-len(v) // VEIN_CAP_DIVISOR) for v in veins]
	free = [list(v) for v in veins]
	live = [[] for _ in veins]
	blockers = [0] * len(veins)
	while True:
		open_veins = [n for n in range(len(veins)) if blockers[n] == 0 and len(live[n]) < caps[n]]
		if not open_veins:
			return live
		n = rng.choices(open_veins, weights=[len(veins[k]) for k in open_veins])[0]
		tile = free[n].pop(rng.randrange(len(free[n])))
		if not live[n]:
			for m in near[n]:
				blockers[m] += 1
		live[n].append(tile)


def render_sim(t, veins, near, colours, args, markers):
	"""Three snapshot panels side by side; returns (image, summary tuples)."""
	panel_w = (SIM_IMAGE_PX - (SNAPSHOTS + 1) * SIM_PANEL_GAP) // SNAPSHOTS
	scale = max(1, panel_w // max(t.w, t.h))
	base = Image.new("RGB", (t.w, t.h), COLOR_BLOCKED)
	bp = base.load()
	for i in range(t.w * t.h):
		if t.walk[i]:
			bp[i % t.w, i // t.w] = COLOR_WALKABLE
	panel_h = SIM_PANEL_HEADER + t.h * scale
	sheet = Image.new("RGB", (SIM_IMAGE_PX, SIM_TITLE_HEIGHT + panel_h + 2 * SIM_PANEL_GAP), COLOR_BACKGROUND)
	draw = ImageDraw.Draw(sheet)
	draw.text((SIM_PANEL_GAP, 14), "{} - spawn simulation: cap ceil(len/{}) per vein, {} tile influence, {} veins".format(
		t.name, VEIN_CAP_DIVISOR, args.influence, len(veins)), font=font(FONT_BOLD, 52), fill=COLOR_TEXT)
	small = font(FONT_REGULAR, LEGEND_SIZE)
	sample = SIM_PALETTE[5]
	dimmed = tuple(int(COLOR_WALKABLE[k] * (1 - SIM_DIM) + sample[k] * SIM_DIM) for k in range(3))
	lx = SIM_PANEL_GAP
	for label, color in (("walkable", COLOR_WALKABLE), ("wall", COLOR_BLOCKED), ("active vein", sample),
	                     ("blocked vein (dimmed)", dimmed), ("live rock", COLOR_CANDIDATE), ("exit", COLOR_EXIT),
	                     ("arrival", COLOR_ARRIVAL)):
		draw.rectangle((lx, 100, lx + 36, 136), fill=color, outline=COLOR_TEXT)
		draw.text((lx + 48, 96), label, font=small, fill=COLOR_TEXT)
		lx += 48 + int(draw.textlength(label, font=small)) + 50
	lines = []
	for k in range(SNAPSHOTS):
		seed = args.seed + k
		live = simulate_spawn(veins, near, seed)
		active = [n for n in range(len(veins)) if live[n]]
		rocks = sum(len(v) for v in live)
		img = base.copy()
		px = img.load()
		for n, vein in enumerate(veins):
			colour = SIM_PALETTE[colours[n] % len(SIM_PALETTE)]
			if not live[n]:
				colour = tuple(int(COLOR_WALKABLE[c] * (1 - SIM_DIM) + colour[c] * SIM_DIM) for c in range(3))
			for i in vein:
				px[i % t.w, i // t.w] = colour
		img = img.resize((t.w * scale, t.h * scale), Image.NEAREST)
		idraw = ImageDraw.Draw(img)
		radius = SIM_ROCK_DIAMETER_TILES * scale / 2.0
		for rocks_in_vein in live:
			for i in rocks_in_vein:
				cx, cy = (i % t.w + 0.5) * scale, (i // t.w + 0.5) * scale
				idraw.ellipse((cx - radius, cy - radius, cx + radius, cy + radius), fill=COLOR_CANDIDATE,
				              outline=COLOR_MARK_OUTLINE, width=1)
		exits, arrivals, _unres = markers
		draw_markers(img, t, scale, exits, arrivals, [], 0, True, SIM_MARKER_LABEL_PX)
		x0 = SIM_PANEL_GAP + k * (panel_w + SIM_PANEL_GAP)
		y0 = SIM_TITLE_HEIGHT
		pct = 100.0 * len(active) / len(veins) if veins else 0.0
		draw.text((x0, y0), "seed {}: {} active veins, {} live rocks, {:.0f}% active".format(
			seed, len(active), rocks, pct), font=font(FONT_BOLD, SIM_PANEL_HEADER_SIZE), fill=COLOR_CANDIDATE)
		sheet.paste(img, (x0, y0 + SIM_PANEL_HEADER))
		lines.append((seed, len(active), rocks, pct))
	return sheet, lines


def sim_statistics(veins, near, args):
	rocks, actives = [], []
	hits = [0] * len(veins)
	for k in range(args.sim_runs):
		live = simulate_spawn(veins, near, args.seed + k)
		rocks.append(sum(len(v) for v in live))
		actives.append(sum(1 for v in live if v))
		for n, v in enumerate(live):
			if v:
				hits[n] += 1
	return rocks, actives, [h / float(args.sim_runs) for h in hits]


def simulate_timed(veins, near, args, seed):
	"""Timed run with 1-minute steps. Returns (live rock series, spawns per tile, veins ever active, initial rocks).
	The initial fill is the static spawn loop; after that every mined rock leaves a slot that respawns later,
	so the slot count stays at the initial fill (a slot that cannot be placed retries each minute)."""
	import heapq
	rng = random.Random(seed)
	caps = [-(-len(v) // VEIN_CAP_DIVISOR) for v in veins]
	live = [set() for _ in veins]
	live_tiles = set()
	blockers = [0] * len(veins)
	cooldown_until = {}
	spawns = {}
	ever = set()
	events = []
	mine_rate = 1.0 / (args.mine_mean_hours * MINUTES_PER_HOUR)

	def place(now):
		open_veins = []
		for n, vein in enumerate(veins):
			if blockers[n] == 0 and len(live[n]) < caps[n]:
				free = [i for i in vein if i not in live_tiles and cooldown_until.get(i, -1) <= now]
				if free:
					open_veins.append((n, free))
		if not open_veins:
			return False
		n, free = rng.choices(open_veins, weights=[len(veins[k]) for k, _ in open_veins])[0]
		tile = rng.choice(free)
		if not live[n]:
			for m in near[n]:
				blockers[m] += 1
		live[n].add(tile)
		live_tiles.add(tile)
		spawns[tile] = spawns.get(tile, 0) + 1
		ever.add(n)
		heapq.heappush(events, (now + rng.expovariate(mine_rate), tile, n))
		return True

	while place(0):
		pass
	initial = len(live_tiles)
	pending = []
	series = [initial]
	for now in range(1, args.vein_sim_days * MINUTES_PER_DAY + 1):
		while events and events[0][0] <= now:
			_when, tile, n = heapq.heappop(events)
			live[n].discard(tile)
			live_tiles.discard(tile)
			if not live[n]:
				for m in near[n]:
					blockers[m] -= 1
			cooldown_until[tile] = now + args.tile_cooldown_hours * MINUTES_PER_HOUR
			pending.append(now + args.respawn_hours * MINUTES_PER_HOUR)
		while pending and pending[0] <= now:
			if place(now):
				pending.pop(0)
			else:
				break
		series.append(len(live_tiles))
	return series, spawns, ever, initial


def sparkline(series):
	top = max(series) or 1
	chunk = max(1, len(series) // SPARK_WIDTH)
	out = []
	for k in range(0, len(series), chunk):
		part = series[k:k + chunk]
		level = int(round(sum(part) / float(len(part)) / top * (len(SPARK_CHARS) - 1)))
		out.append(SPARK_CHARS[level])
	return "".join(out)


def heat_colour(count, top):
	if top <= 1:
		return HEAT_RAMP[1]
	pos = (count - 1) / float(top - 1) * (len(HEAT_RAMP) - 1)
	k = min(int(pos), len(HEAT_RAMP) - 2)
	f = pos - k
	return tuple(int(HEAT_RAMP[k][c] * (1 - f) + HEAT_RAMP[k + 1][c] * f) for c in range(3))


def render_heat(t, veins, eligible, spawns, args, markers, never_label="vein tile, never used"):
	scale = max(1, VEIN_IMAGE_PX // max(t.w, t.h))
	top = max(spawns.values()) if spawns else 1
	image = Image.new("RGB", (t.w, t.h), COLOR_BLOCKED)
	px = image.load()
	for i in range(t.w * t.h):
		if t.walk[i]:
			px[i % t.w, i // t.w] = COLOR_WALKABLE
	in_vein = set()
	for v in veins:
		in_vein.update(v)
	for i in eligible:
		px[i % t.w, i // t.w] = HEAT_NO_VEIN
	for i in in_vein:
		px[i % t.w, i // t.w] = heat_colour(spawns[i], top) if i in spawns else HEAT_NEVER
	image = image.resize((t.w * scale, t.h * scale), Image.NEAREST)
	exits, arrivals, _unres = markers
	draw_markers(image, t, scale, exits, arrivals, [], 0, True, VEIN_MARKER_LABEL_PX)
	head_h = 170
	canvas = Image.new("RGB", (image.width + 2 * MARGIN * 4, image.height + head_h + MARGIN * 8), COLOR_BACKGROUND)
	d = ImageDraw.Draw(canvas)
	used = len(spawns)
	d.text((MARGIN * 4, 14), "{} - spawn heat over {} days: {} of {} eligible tiles used ({:.0f}%), most reused tile {} spawns".format(
		t.name, args.vein_sim_days, used, len(eligible), 100.0 * used / max(1, len(eligible)), top),
		font=font(FONT_BOLD, 48), fill=COLOR_TEXT)
	small = font(FONT_REGULAR, LEGEND_SIZE)
	lx = MARGIN * 4
	for label, color in (("wall", COLOR_BLOCKED), ("floor", COLOR_WALKABLE), (never_label, HEAT_NEVER),
	                     ("eligible, in no vein", HEAT_NO_VEIN)):
		d.rectangle((lx, 100, lx + 36, 136), fill=color, outline=COLOR_TEXT)
		d.text((lx + 48, 96), label, font=small, fill=COLOR_TEXT)
		lx += 48 + int(d.textlength(label, font=small)) + 50
	d.text((lx, 96), "spawns: 1", font=small, fill=COLOR_TEXT)
	lx += int(d.textlength("spawns: 1 ", font=small))
	for k in range(HEAT_BAR_PX):
		d.line((lx + k, 100, lx + k, 136), fill=heat_colour(1 + (top - 1) * k / float(HEAT_BAR_PX - 1), top))
	d.text((lx + HEAT_BAR_PX + 12, 96), str(top), font=small, fill=COLOR_TEXT)
	canvas.paste(image, (MARGIN * 4, head_h + MARGIN * 4))
	return canvas


def pool_cap(pool_size, density):
	"""Map cap = floor(pool * density / 100 * max_fraction), integer arithmetic."""
	return pool_size * density // (DENSITY_SCALE * POOL_MAX_FRACTION_DIVISOR)


def pool_neighbours(t, pool, radius):
	"""{pool tile: [pool tiles within `radius` tiles, Euclidean, itself excluded]}."""
	pool_set = set(pool)
	near = {}
	for i in pool:
		x, y = i % t.w, i // t.w
		out = []
		for dy in range(-radius, radius + 1):
			for dx in range(-radius, radius + 1):
				if (dx or dy) and dx * dx + dy * dy <= radius * radius and t.inb(x + dx, y + dy):
					j = (y + dy) * t.w + x + dx
					if j in pool_set:
						out.append(j)
		near[i] = out
	return near


def simulate_pool(t, pool, near, args, seed, decay, snapshot_minute=None):
	"""Pool-and-cluster model. Returns dict: cap, series, spawns, sizes (rocks spawned per cluster over its life),
	snapshot (list of clusters, each a list of live tiles, at snapshot_minute or None)."""
	import heapq
	rng = random.Random(seed)
	cap = pool_cap(len(pool), args.density)
	live = set()
	owner = {}
	clusters = {}
	cooldown_until = {}
	spawns = {}
	sizes = []
	events = []
	pending = []
	state = {"next": 0}
	mine_rate = 1.0 / (args.mine_mean_hours * MINUTES_PER_HOUR)

	def is_free(i, now):
		return i not in live and cooldown_until.get(i, -1) <= now

	def add_rock(tile, cid, now):
		live.add(tile)
		owner[tile] = cid
		clusters[cid]["rocks"].add(tile)
		clusters[cid]["total"] += 1
		spawns[tile] = spawns.get(tile, 0) + 1
		heapq.heappush(events, (now + rng.expovariate(mine_rate), tile))

	def decayed(chance):
		chance = chance / 2.0 if decay == "halve" else chance - args.cluster_step
		return 0.0 if chance < CLUSTER_CLOSE_BELOW else chance

	def place(now):
		if len(live) >= cap:
			return False
		# one open cluster, uniformly at random, and only its chance is rolled; a miss or no free tile in range
		# starts a new cluster (never a roll against several clusters per spawn)
		open_ids = sorted(c for c, v in clusters.items() if v["chance"] > 0)
		if open_ids:
			cid = rng.choice(open_ids)
			cl = clusters[cid]
			if rng.random() < cl["chance"]:
				cand = sorted({j for r in cl["rocks"] for j in near[r] if is_free(j, now)})
				if cand:
					add_rock(rng.choice(cand), cid, now)
					cl["chance"] = decayed(cl["chance"])
					return True
		tile = None
		for _ in range(FREE_TILE_SAMPLES):
			probe = pool[rng.randrange(len(pool))]
			if is_free(probe, now):
				tile = probe
				break
		if tile is None:
			frees = [i for i in pool if is_free(i, now)]
			if not frees:
				return False
			tile = rng.choice(frees)
		cid = state["next"]
		state["next"] += 1
		clusters[cid] = {"rocks": set(), "chance": args.cluster_chance, "total": 0}
		add_rock(tile, cid, now)
		return True

	while place(0):
		pass
	snapshot = None
	if snapshot_minute == 0:
		snapshot = [sorted(v["rocks"]) for v in clusters.values()]
	series = [len(live)]
	for now in range(1, args.vein_sim_days * MINUTES_PER_DAY + 1):
		while events and events[0][0] <= now:
			_when, tile = heapq.heappop(events)
			cid = owner.pop(tile)
			clusters[cid]["rocks"].discard(tile)
			live.discard(tile)
			cooldown_until[tile] = now + args.tile_cooldown_hours * MINUTES_PER_HOUR
			pending.append(now + args.respawn_hours * MINUTES_PER_HOUR)
			if not clusters[cid]["rocks"]:
				sizes.append(clusters[cid]["total"])
				del clusters[cid]
		while pending and pending[0] <= now:
			if place(now):
				pending.pop(0)
			else:
				break
		if snapshot_minute == now:
			snapshot = [sorted(v["rocks"]) for v in clusters.values()]
		series.append(len(live))
	sizes.extend(v["total"] for v in clusters.values())
	return {"cap": cap, "series": series, "spawns": spawns, "sizes": sizes, "snapshot": snapshot}


def size_distribution(sizes):
	"""[(label, count, percent)] over the cluster sizes; the last bin is 'n or more'."""
	rows = []
	total = float(len(sizes)) or 1.0
	for b in POOL_SIZE_BINS:
		last = b == POOL_SIZE_BINS[-1]
		count = sum(1 for s in sizes if (s >= b if last else s == b))
		rows.append(("{}+".format(b) if last else str(b), count, 100.0 * count / total))
	return rows


def mst_edges(points):
	"""Prim's minimum spanning tree over (x, y) points: list of index pairs."""
	if len(points) < 2:
		return []
	in_tree = [0]
	edges = []
	rest = list(range(1, len(points)))
	while rest:
		best = min(((a, b) for a in in_tree for b in rest),
		           key=lambda e: (points[e[0]][0] - points[e[1]][0]) ** 2 + (points[e[0]][1] - points[e[1]][1]) ** 2)
		edges.append(best)
		in_tree.append(best[1])
		rest.remove(best[1])
	return edges


def render_pool_snapshots(t, pool, snaps, args, markers, decay, cap):
	"""snaps: [(seed, clusters)] drawn side by side; clusters = list of live-tile lists."""
	stacked = max(t.w, t.h) > SIM_STACK_ABOVE_TILES  # a big map would be ~2 px per tile side by side: stack instead
	across = 1 if stacked else SNAPSHOTS
	panel_w = (SIM_IMAGE_PX - (across + 1) * SIM_PANEL_GAP) // across
	scale = max(1, panel_w // max(t.w, t.h))
	panel_h = SIM_PANEL_HEADER + t.h * scale
	base = Image.new("RGB", (t.w, t.h), COLOR_BLOCKED)
	bp = base.load()
	for i in range(t.w * t.h):
		if t.walk[i]:
			bp[i % t.w, i // t.w] = COLOR_WALKABLE
	for i in pool:
		bp[i % t.w, i // t.w] = HEAT_NO_VEIN
	rows = SNAPSHOTS if stacked else 1
	sheet = Image.new("RGB", (SIM_IMAGE_PX, SIM_TITLE_HEIGHT + rows * (panel_h + SIM_PANEL_GAP) + SIM_PANEL_GAP),
	                  COLOR_BACKGROUND)
	draw = ImageDraw.Draw(sheet)
	draw.text((SIM_PANEL_GAP, 14), "{} - pool {} tiles, density {} -> cap {}, cluster chance {} {}, radius {}, at hour {}".format(
		t.name, len(pool), args.density, cap, args.cluster_chance, decay, args.cluster_radius,
		args.pool_snapshot_hours), font=font(FONT_BOLD, 46), fill=COLOR_TEXT)
	small = font(FONT_REGULAR, LEGEND_SIZE)
	lx = SIM_PANEL_GAP
	for label, color in (("wall", COLOR_BLOCKED), ("floor", COLOR_WALKABLE), ("pool tile", HEAT_NO_VEIN),
	                     ("live rock", COLOR_CANDIDATE), ("exit", COLOR_EXIT), ("arrival", COLOR_ARRIVAL)):
		draw.rectangle((lx, 100, lx + 36, 136), fill=color, outline=COLOR_TEXT)
		draw.text((lx + 48, 96), label, font=small, fill=COLOR_TEXT)
		lx += 48 + int(draw.textlength(label, font=small)) + 50
	draw.text((lx, 96), "rocks of one cluster: same outline colour, joined by a line", font=small, fill=COLOR_TEXT)
	for k, (seed, clusters) in enumerate(snaps):
		img = base.resize((t.w * scale, t.h * scale), Image.NEAREST)
		idraw = ImageDraw.Draw(img)
		radius = SIM_ROCK_DIAMETER_TILES * scale / 2.0
		for cid, rocks in enumerate(clusters):
			colour = SIM_PALETTE[cid % len(SIM_PALETTE)]
			pts = [((i % t.w + 0.5) * scale, (i // t.w + 0.5) * scale) for i in rocks]
			for a, b in mst_edges(pts):
				idraw.line((pts[a], pts[b]), fill=colour, width=POOL_LINE_WIDTH)
		for cid, rocks in enumerate(clusters):
			colour = SIM_PALETTE[cid % len(SIM_PALETTE)]
			for i in rocks:
				cx, cy = (i % t.w + 0.5) * scale, (i // t.w + 0.5) * scale
				idraw.ellipse((cx - radius, cy - radius, cx + radius, cy + radius), fill=COLOR_CANDIDATE,
				              outline=colour, width=POOL_LINE_WIDTH)
		exits, arrivals, _unres = markers
		draw_markers(img, t, scale, exits, arrivals, [], 0, True, SIM_MARKER_LABEL_PX)
		x0 = SIM_PANEL_GAP + (0 if stacked else k * (panel_w + SIM_PANEL_GAP))
		y0 = SIM_TITLE_HEIGHT + (k * (panel_h + SIM_PANEL_GAP) if stacked else 0)
		rocks_n = sum(len(c) for c in clusters)
		biggest = max((len(c) for c in clusters), default=0)
		draw.text((x0, y0), "seed {}: {} live rocks, {} clusters, largest {}".format(
			seed, rocks_n, len(clusters), biggest), font=font(FONT_BOLD, SIM_PANEL_HEADER_SIZE), fill=COLOR_CANDIDATE)
		sheet.paste(img, (x0, y0 + SIM_PANEL_HEADER))
	return sheet


def contact_sheet(tiles, shape_key, shape_title, results, args, teleports, markers):
	cell_w = (SHEET_WIDTH - (SHEET_COLUMNS + 1) * SHEET_GAP) // SHEET_COLUMNS
	label_h = LABEL_NAME_SIZE + LABEL_COUNT_SIZE + 30
	rows = [tiles[k:k + SHEET_COLUMNS] for k in range(0, len(tiles), SHEET_COLUMNS)]
	row_heights = []
	for row in rows:
		row_heights.append(label_h + max(t.h * max(1, cell_w // max(t.w, t.h)) for t in row))
	total_h = SHEET_TITLE_HEIGHT + sum(row_heights) + (len(rows) + 1) * SHEET_GAP
	sheet = Image.new("RGB", (SHEET_WIDTH, total_h), COLOR_BACKGROUND)
	draw = ImageDraw.Draw(sheet)
	draw.text((SHEET_GAP, SHEET_GAP), "Rock candidates: {} (min width {}, entrance {}, spacing {})".format(
		shape_title, args.min_width, args.entrance_clearance, args.spacing), font=font(FONT_BOLD, TITLE_SIZE),
		fill=COLOR_TEXT)
	lx = SHEET_GAP
	small = font(FONT_REGULAR, LEGEND_SIZE)
	legend = [("walkable", COLOR_WALKABLE), ("wall", COLOR_BLOCKED), ("kept rock spot", COLOR_CANDIDATE),
	          ("exit (-> dest)", COLOR_EXIT), ("arrival (<- from)", COLOR_ARRIVAL)]
	if not args.clean:
		legend[2:2] = [("filtered-out candidate", COLOR_FILTERED)]
		legend.insert(4, ("corridor 2 wide or less", COLOR_NARROW))
	for label, color in legend:
		draw.rectangle((lx, SHEET_GAP + 90, lx + 36, SHEET_GAP + 126), fill=color, outline=COLOR_TEXT)
		draw.text((lx + 48, SHEET_GAP + 86), label, font=small, fill=COLOR_TEXT)
		lx += 48 + int(draw.textlength(label, font=small)) + 70
	y0 = SHEET_TITLE_HEIGHT + SHEET_GAP
	for r, row in enumerate(rows):
		for c, t in enumerate(row):
			stats, shapes, width, base_cand = results[t.name]
			scale = max(1, cell_w // max(t.w, t.h))
			image = render_filtered(t, shapes[shape_key], width, base_cand, args.clean).resize(
				(t.w * scale, t.h * scale), Image.NEAREST)
			exits, arrivals, _unres = markers[t.name]
			draw_markers(image, t, scale, exits, arrivals, teleports.get(t.name.lower(), []), args.entrance_clearance,
			             args.clean)
			x0 = SHEET_GAP + c * (cell_w + SHEET_GAP)
			draw.text((x0, y0), t.name, font=font(FONT_BOLD, LABEL_NAME_SIZE), fill=COLOR_TEXT)
			draw.text((x0, y0 + LABEL_NAME_SIZE + 6), "{} rocks   ({}x{})".format(stats["final_" + shape_key], t.w, t.h),
			          font=font(FONT_BOLD, LABEL_COUNT_SIZE), fill=COLOR_CANDIDATE)
			sheet.paste(image, (x0, y0 + label_h))
		y0 += row_heights[r] + SHEET_GAP
	return sheet


# =========================================================================================================
# main
# =========================================================================================================

def main():
	parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
	parser.add_argument("maps", nargs="+", help="internal map names (the header name)")
	parser.add_argument("--maps-dir", default=DEFAULT_MAPS_DIR)
	parser.add_argument("--out-dir", default=DEFAULT_OUT_DIR)
	parser.add_argument("--sheets", action="store_true", help="narrowed candidates, three 6K contact sheets")
	parser.add_argument("--clean", action=argparse.BooleanOptionalAction, default=True,
	                    help="sheets draw only walls, floor, kept rocks, exits, arrivals (default on; --no-clean adds "
	                         "filtered-out tiles, the 2-wide overlay and the clearance rings)")
	parser.add_argument("--veins", action="store_true", help="rock veins per map: <map>_veins.png (hard filters only)")
	parser.add_argument("--vein-sim", action="store_true", help="spawn-model simulation: <map>_veinsim.png + statistics")
	parser.add_argument("--influence", type=int, default=DEFAULT_INFLUENCE)
	parser.add_argument("--vein-sim-days", type=int, default=DEFAULT_SIM_DAYS,
	                    help="timed run length with --vein-sim (0 skips it); writes <map>_veinheat.png")
	parser.add_argument("--respawn-hours", type=float, default=DEFAULT_RESPAWN_HOURS)
	parser.add_argument("--tile-cooldown-hours", type=float, default=DEFAULT_TILE_COOLDOWN_HOURS)
	parser.add_argument("--mine-mean-hours", type=float, default=DEFAULT_MINE_MEAN_HOURS)
	parser.add_argument("--pool-sim", action="store_true", help="pool-and-cluster spawn model (no veins)")
	parser.add_argument("--density", type=int, default=DEFAULT_DENSITY, help="per-map rock density 0-100")
	parser.add_argument("--density-sweep", default=DEFAULT_DENSITY_SWEEP, help="densities reported with halving decay")
	parser.add_argument("--cluster-chance", type=float, default=DEFAULT_CLUSTER_CHANCE)
	parser.add_argument("--cluster-radius", type=int, default=DEFAULT_CLUSTER_RADIUS)
	parser.add_argument("--cluster-decay", choices=("halve", "step"), default="halve", help="decay used for the renders")
	parser.add_argument("--cluster-step", type=float, default=DEFAULT_CLUSTER_STEP)
	parser.add_argument("--pool-runs", type=int, default=DEFAULT_POOL_RUNS)
	parser.add_argument("--pool-snapshot-hours", type=int, default=0, help="hour of the timed run the snapshots show")
	parser.add_argument("--sim-runs", type=int, default=DEFAULT_SIM_RUNS)
	parser.add_argument("--vein-max", type=int, default=DEFAULT_VEIN_MAX)
	parser.add_argument("--vein-min", type=int, default=DEFAULT_VEIN_MIN)
	parser.add_argument("--sheet-prefix", default="dungeons_rocks")
	parser.add_argument("--connectivity", type=int, choices=(4, 8), default=4)
	parser.add_argument("--min-component", type=int, default=DEFAULT_MIN_COMPONENT)
	parser.add_argument("--largest-only", action="store_true")
	parser.add_argument("--no-choke", action="store_true")
	parser.add_argument("--min-width", type=int, default=DEFAULT_MIN_WIDTH)
	parser.add_argument("--entrance-clearance", type=int, default=DEFAULT_ENTRANCE_CLEARANCE)
	parser.add_argument("--spacing", type=int, default=DEFAULT_SPACING)
	parser.add_argument("--seed", type=int, default=DEFAULT_SEED)
	args = parser.parse_args()
	os.makedirs(args.out_dir, exist_ok=True)
	map_files = hbm_file.index_maps(args.maps_dir)
	unknown = [name for name in args.maps if name not in map_files]
	if unknown:
		raise SystemExit("no map with internal name {} under {}".format(", ".join(unknown), args.maps_dir))
	tiles = [tilemap(name, map_files[name]) for name in args.maps]

	if not args.sheets and not args.veins and not args.vein_sim and not args.pool_sim:
		for t in tiles:
			cand_any, cand_wall = classify(t)
			out_any = os.path.join(args.out_dir, t.name + ".png")
			out_wall = os.path.join(args.out_dir, t.name + "_walls.png")
			render(t, cand_any, "all wall-adjacent").save(out_any)
			render(t, cand_wall, "real-wall-adjacent only").save(out_wall)
			print("{}: {}x{} walkable={} water={} adjacent_any={} adjacent_real_wall={}".format(
				t.name, t.w, t.h, sum(t.walk), sum(t.water), sum(cand_any), sum(cand_wall)))
			print("  " + out_any)
			print("  " + out_wall)
		return

	rows = load_teleport_rows()
	teleports = load_teleports(rows)
	markers = {t.name: map_markers(t.name.lower(), rows) for t in tiles}
	for t in tiles:
		e, a, u = markers[t.name]
		print("{}: exit_clusters={} arrival_clusters={} arrivals_to_spawn_point_not_drawn={}".format(t.name, len(e), len(a), u))
	if args.pool_sim:
		for t in tiles:
			stats, shapes, _width = narrow_rocks(t, args, teleports)
			pool = sorted(shapes["_eligible"])
			near = pool_neighbours(t, pool, args.cluster_radius)
			print("{}: pool={} density={} cap={}".format(t.name, len(pool), args.density, pool_cap(len(pool), args.density)))
			import copy
			for dens in (int(x) for x in args.density_sweep.split(",")):
				sweep_args = copy.copy(args)
				sweep_args.density = dens
				sweep = [simulate_pool(t, pool, near, sweep_args, args.seed + k, "halve") for k in range(args.pool_runs)]
				means = [sum(r["series"]) / float(len(r["series"])) for r in sweep]
				sizes_s = [s for r in sweep for s in r["sizes"]]
				print("  sweep density {}: cap={} live mean={:.1f} (min {:.1f}, max {:.1f}) over {} seeds, live max={} "
				      "distinct tiles (seed {})={} ({:.0f}%), clusters formed={}".format(
					dens, sweep[0]["cap"], sum(means) / len(means), min(means), max(means), len(sweep),
					max(max(r["series"]) for r in sweep), args.seed, len(sweep[0]["spawns"]),
					100.0 * len(sweep[0]["spawns"]) / len(pool), len(sizes_s)))
			if pool_cap(len(pool), args.density) == 0:
				print("  cap is 0: no rocks on this map at density {}".format(args.density))
				continue
			for decay in ("halve", "step"):
				runs = [simulate_pool(t, pool, near, args, args.seed + k, decay) for k in range(args.pool_runs)]
				first = runs[0]
				series = first["series"]
				spawns = first["spawns"]
				top_tile = max(spawns, key=spawns.get)
				sizes = [s for r in runs for s in r["sizes"]]
				dist = size_distribution(sizes)
				means = [sum(r["series"]) / float(len(r["series"])) for r in runs]
				print("  [{}] seed {}: live rocks min={} mean={:.1f} max={}  [{}]".format(
					decay, args.seed, min(series), sum(series) / float(len(series)), max(series), sparkline(series)))
				print("    live mean over {} seeds: {:.1f} (min {:.1f}, max {:.1f})".format(
					len(runs), sum(means) / len(means), min(means), max(means)))
				print("    clusters formed over {} seeds: {}  sizes: {}  largest ever={}".format(
					len(runs), len(sizes), "  ".join("{}={} ({:.0f}%)".format(*row) for row in dist), max(sizes)))
				print("    distinct tiles used={} ({:.0f}% of pool)  most reused tile=({}, {}) x{}  total spawns={}".format(
					len(spawns), 100.0 * len(spawns) / len(pool), top_tile % t.w, top_tile // t.w, spawns[top_tile],
					sum(spawns.values())))
			decay = args.cluster_decay
			snaps = []
			for k in range(SNAPSHOTS):
				r = simulate_pool(t, pool, near, args, args.seed + k, decay, args.pool_snapshot_hours * MINUTES_PER_HOUR)
				snaps.append((args.seed + k, r["snapshot"]))
			path = os.path.join(args.out_dir, t.name + "_poolsim.png")
			render_pool_snapshots(t, pool, snaps, args, markers[t.name], decay, pool_cap(len(pool), args.density)).save(path)
			heat_run = simulate_pool(t, pool, near, args, args.seed, decay)
			heat = os.path.join(args.out_dir, t.name + "_poolheat.png")
			render_heat(t, [pool], pool, heat_run["spawns"], args, markers[t.name], "pool tile, never used").save(heat)
			print(path)
			print(heat)
		return
	if args.vein_sim:
		for t in tiles:
			stats, shapes, _width = narrow_rocks(t, args, teleports)
			veins, _dr, _dt = build_veins(t, shapes["_eligible"], args.vein_min, args.vein_max)
			near = vein_neighbours(t, veins, args.influence)
			colours = colour_veins(t, veins, len(SIM_PALETTE))
			image, lines = render_sim(t, veins, near, colours, args, markers[t.name])
			path = os.path.join(args.out_dir, t.name + "_veinsim.png")
			image.save(path)
			rocks, actives, freq = sim_statistics(veins, near, args)
			share_high = sum(1 for f in freq if f >= SIM_SHARE_HIGH) / float(len(veins))
			share_low = sum(1 for f in freq if f < SIM_SHARE_LOW) / float(len(veins))
			print("{}: veins={} neighbours_mean={:.1f} snapshots={}".format(
				t.name, len(veins), sum(len(x) for x in near) / float(len(veins)),
				["seed {}: {} active, {} rocks, {:.0f}%".format(*ln) for ln in lines]))
			print("  {} runs: rocks mean={:.1f} min={} max={}  active veins mean={:.1f} ({:.0f}%) min={} max={}".format(
				args.sim_runs, sum(rocks) / float(len(rocks)), min(rocks), max(rocks), sum(actives) / float(len(actives)),
				100.0 * sum(actives) / len(actives) / len(veins), min(actives), max(actives)))
			print("  per-vein activity: min={:.2f} median={:.2f} max={:.2f}  share active in >=20% of seeds={:.0f}%"
			      "  share active in <5% of seeds={:.0f}%".format(
				min(freq), sorted(freq)[len(freq) // 2], max(freq), 100 * share_high, 100 * share_low))
			print(path)
			if args.vein_sim_days > 0:
				series, spawns, ever, initial = simulate_timed(veins, near, args, args.seed)
				top_tile = max(spawns, key=spawns.get)
				print("  timed {} days (respawn {}h, tile cooldown {}h, mean mining {}h): initial fill {} rocks".format(
					args.vein_sim_days, args.respawn_hours, args.tile_cooldown_hours, args.mine_mean_hours, initial))
				print("  live rocks min={} mean={:.1f} max={}  [{}]".format(
					min(series), sum(series) / float(len(series)), max(series), sparkline(series)))
				eligible = shapes["_eligible"]
				print("  distinct tiles used={} ({:.0f}% of {} eligible)  veins ever active={}/{} ({:.0f}%)"
				      "  most reused tile=({}, {}) x{}  total spawns={}".format(
					len(spawns), 100.0 * len(spawns) / len(eligible), len(eligible), len(ever), len(veins),
					100.0 * len(ever) / len(veins), top_tile % t.w, top_tile // t.w, spawns[top_tile],
					sum(spawns.values())))
				heat = os.path.join(args.out_dir, t.name + "_veinheat.png")
				render_heat(t, veins, eligible, spawns, args, markers[t.name]).save(heat)
				print(heat)
		return
	if args.veins:
		for t in tiles:
			stats, shapes, _width = narrow_rocks(t, args, teleports)
			image, lengths, mean, median, dropped_runs, dropped_tiles = render_veins(
				t, shapes["_eligible"], args, markers[t.name])
			path = os.path.join(args.out_dir, t.name + "_veins.png")
			image.save(path)
			bins = {"4-6": 0, "7-10": 0, "11-15": 0, "16-20": 0}
			for n in lengths:
				bins["4-6" if n <= 6 else "7-10" if n <= 10 else "11-15" if n <= 15 else "16-20"] += 1
			print("{}: eligible={} veins={} min={} median={:.1f} mean={:.1f} max={} bins={} dropped_runs={} dropped_tiles={}"
			      .format(t.name, len(shapes["_eligible"]), len(lengths), lengths[0] if lengths else 0, median, mean,
			              lengths[-1] if lengths else 0, bins, dropped_runs, dropped_tiles))
			print(path)
		return
	results = {}
	for t in tiles:
		stats, shapes, width = narrow_rocks(t, args, teleports)
		base_cand = {i for i in range(t.w * t.h) if t.walk[i] and wall_dirs(t, i % t.w, i // t.w)}
		results[t.name] = (stats, shapes, width, base_cand)
		narrow = sum(1 for i in range(t.w * t.h) if t.walk[i] and width[i] <= NARROW_MAX)
		print("{}: {}".format(t.name, " ".join("{}={}".format(k, v) for k, v in stats.items())),
		      "narrow_tiles={}".format(narrow))
	for key, title in SHAPES:
		path = os.path.join(args.out_dir, "{}_{}_6k.png".format(args.sheet_prefix, key))
		contact_sheet(tiles, key, title, results, args, teleports, markers).save(path)
		print(path)


if __name__ == "__main__":
	main()
