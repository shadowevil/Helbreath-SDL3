"""Map footprint strip (HB-0321, contract sect. 6): clear the 1999 map's own blocking under object art.

The 1999 maps painted blocking around objects by hand, walk-behind tiles included. Authored footprints now re-block
exactly the object's own tiles at runtime (map_flags::object_blocked), so the map's bit under the art comes off:

  candidates(T) = the tiles T's art covers (any pixel alpha >= 128, the footprint editor's frames and pivots) that are
                  blocked at EVERY placement of T today
  S_M           = candidates at every placement on map M that are blocked and not water
  strip         = clear map_flags::blocked on S_M, recompute the header content_hash

Three conservative exclusions (PM, 2026-10-03), each on by default:
  - decals (category 4) are walk-over by ruling: their art strips nothing          (--include-decals turns it off)
  - a tile on the map's edge row or column stays blocked                            (--include-edges)
  - a tile whose opening would join two walkable regions that are separate today
    stays blocked (the server region map's rule: 8-way over is_passable, with the
    footprints blocked as object_blocked makes them)                                (--allow-joins)

--per-placement (HB-0750) is a separate mode: the footprint alone blocks an object, so for EVERY placement (all categories,
or --categories) each tile of its hb_world.gameobject_footprints rows loses the map's blocked bit when it has it and is not
water, whatever the other placements of its type do, under the same edge and join exclusions. Tiles outside a footprint
(canopy art, say) are never touched. The join check judges the object as absent (a felled tree). Needs MySQL, read-only.

Dry run by default (a report). --write rewrites the maps; nothing else in the file changes (see hbm_file.py).

usage: python src/tools/map_footprint_strip/map_footprint_strip.py [--write] [--maps-dir DIR] [--out-dir DIR]
           [--source auto|mysql|seed] [--footprints PATH] [--hbacli PATH] [--samples N] [--top N] [--all-maps]
           [--include-decals] [--include-edges] [--allow-joins] [--per-placement] [--categories 1,2,...] [--list-rows N]
       python src/tools/map_footprint_strip/map_footprint_strip.py --self-test [--maps-dir DIR]
"""

import argparse
import os
import random
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, "..", "footprint_editor"))

import footprint_data  # noqa: E402 - the footprint editor owns the world loader, the art cache and the authored JSON
import hbm_file  # noqa: E402

COVER_ALPHA_STRIP = 128            # contract sect. 6: a tile is covered when any pixel over it has alpha >= this
ALPHA_OPAQUE = 255
LOW_PLACEMENT_COUNT = 3            # the editor's PROPOSE_MIN_PLACEMENTS: fewer is a low-confidence type
CATEGORY_DECAL = 4                 # shared/game/gameobject.h gameobject_category::decal - walk-over by ruling
SAMPLE_SEED = 3212                 # HB-0321, second sample draw (after the exclusions): deterministic
SAMPLE_SPACING_TILES = 6           # two samples on one map sit at least this far apart, so each is its own walk
DEFAULT_SAMPLES = 12
DEFAULT_TOP = 15
DEFAULT_MAP_ROWS = 10              # per-map rows listed unless --all-maps
DEFAULT_JOIN_ROWS = 20             # kept-apart region pairs listed, largest first
NOOK_TILES = 20                    # a region under this is a nook; reported separately among the kept joins
SAMPLE_CATEGORIES = (1, 3, 2)      # tree, prop, building, interleaved
MAP_EXTENSION = ".map"
NEIGHBOURS_8 = footprint_data.NEIGHBOURS_8   # pathfinding.h path_neighbour_dx/dy: the region map floods 8-way
NO_LABEL = -1


def log(text):
	footprint_data.log(text)


# =========================================================================================================
# inputs
# =========================================================================================================

class loaded_map:
	def __init__(self, path, parsed):
		self.path = path
		self.file = parsed
		self.name = parsed.name
		self.width = parsed.width
		self.height = parsed.height
		self.attributes = parsed.attributes()

	def in_bounds(self, x, y):
		return 0 <= x < self.width and 0 <= y < self.height

	def on_edge(self, x, y):
		return x == 0 or y == 0 or x == self.width - 1 or y == self.height - 1

	def flags(self, x, y):
		return self.attributes[y * self.width + x]


def load_maps(maps_dir):
	"""{internal_name: loaded_map}, keyed on the header name as the C++ map repository does."""
	maps = {}
	for file_name in sorted(os.listdir(maps_dir)):
		if not file_name.endswith(MAP_EXTENSION):
			continue
		path = os.path.join(maps_dir, file_name)
		entry = loaded_map(path, hbm_file.hbm_file.read(path))
		if entry.name in maps:
			raise RuntimeError("duplicate internal map name '{}' ({} and {})".format(entry.name,
				os.path.basename(maps[entry.name].path), file_name))
		maps[entry.name] = entry
	return maps


def strip_coverage(frame_record):
	"""Offsets (dx, dy) any pixel of alpha >= COVER_ALPHA_STRIP lands on, from the cached frame PNG and its pivot."""
	from PIL import Image
	path = os.path.join(footprint_data.FRAMES_DIR, footprint_data.frame_key(frame_record["sheet"],
		frame_record["frame"]) + ".png")
	with Image.open(path) as image:
		mask = image.convert("RGBA").getchannel("A").point(lambda a: ALPHA_OPAQUE if a >= COVER_ALPHA_STRIP else 0)
		return [tuple(t) for t in footprint_data.covered_tiles(mask, frame_record["pivot_x"], frame_record["pivot_y"])]


# =========================================================================================================
# regions: the server's region_map rule (pathfinding.cpp region_map::build)
# =========================================================================================================

def runtime_passable(entry, footprint):
	"""map_data::is_passable once footprints are live: in bounds, not blocked, not water, not object_blocked."""
	impassable = hbm_file.FLAG_BLOCKED | hbm_file.FLAG_WATER
	passable = [not flags & impassable for flags in entry.attributes]
	for x, y in footprint:
		passable[y * entry.width + x] = False
	return passable


def walkable_regions(width, height, passable):
	"""8-connected regions of passable tiles: (label per tile, NO_LABEL when impassable; sizes)."""
	labels = [NO_LABEL] * (width * height)
	sizes = []
	for start in range(width * height):
		if not passable[start] or labels[start] != NO_LABEL:
			continue
		label = len(sizes)
		labels[start] = label
		stack = [start]
		size = 0
		while stack:
			index = stack.pop()
			size += 1
			x, y = index % width, index // width
			for ox, oy in NEIGHBOURS_8:
				nx, ny = x + ox, y + oy
				if 0 <= nx < width and 0 <= ny < height:
					neighbour = ny * width + nx
					if passable[neighbour] and labels[neighbour] == NO_LABEL:
						labels[neighbour] = label
						stack.append(neighbour)
		sizes.append(size)
	return labels, sizes


class region_union:
	"""Union-find over today's regions plus the tiles opened so far; each set carries the one today-region it holds
	(or NO_LABEL for a pocket made only of opened tiles). Sets holding two today-regions are never formed."""

	def __init__(self, region_count):
		self.parent = list(range(region_count))
		self.label = list(range(region_count))

	def add(self):
		self.parent.append(len(self.parent))
		self.label.append(NO_LABEL)
		return len(self.parent) - 1

	def find(self, node):
		while self.parent[node] != node:
			self.parent[node] = self.parent[self.parent[node]]
			node = self.parent[node]
		return node

	def union(self, a, b):
		a, b = self.find(a), self.find(b)
		if a != b:
			self.parent[b] = a
			if self.label[a] == NO_LABEL:
				self.label[a] = self.label[b]


def keep_regions_apart(entry, footprint, opening):
	"""Open the tiles of `opening` one at a time in (y, x) order; a tile whose walkable neighbours already belong to
	two different today-regions stays blocked. Regions only grow and never merge, so every kept tile would still join
	two regions on a re-run: the result is stable. Returns {tile: frozenset(today labels it would join)}, sizes."""
	width = entry.width
	passable = runtime_passable(entry, footprint)
	labels, sizes = walkable_regions(entry.width, entry.height, passable)
	union = region_union(len(sizes))
	node_of = {}                # opened tile index -> union node
	kept = {}
	for x, y in sorted(opening, key=lambda t: (t[1], t[0])):
		roots = set()
		for ox, oy in NEIGHBOURS_8:
			nx, ny = x + ox, y + oy
			if not entry.in_bounds(nx, ny):
				continue
			neighbour = ny * width + nx
			if labels[neighbour] != NO_LABEL:
				roots.add(union.find(labels[neighbour]))
			elif neighbour in node_of:
				roots.add(union.find(node_of[neighbour]))
		joined = {union.label[r] for r in roots} - {NO_LABEL}
		if len(joined) > 1:
			kept[(x, y)] = frozenset(joined)
			continue
		node = union.add()
		node_of[y * width + x] = node
		for root in roots:
			union.union(root, node)
	return kept, sizes


# =========================================================================================================
# the rule
# =========================================================================================================

class strip_options:
	def __init__(self, include_decals=False, include_edges=False, allow_joins=False):
		self.include_decals = include_decals
		self.include_edges = include_edges
		self.allow_joins = allow_joins


class strip_plan:
	def __init__(self):
		self.candidates = {}        # gameobject_id -> [(dx, dy)]
		self.coverage = {}          # gameobject_id -> number of covered offsets
		self.observed = {}          # gameobject_id -> placements on a loaded map
		self.unobserved = 0         # placements on a map with no .map file
		self.decal_types = 0        # decal types with placements, skipped
		self.decal_tiles = 0        # tiles only a decal would have stripped
		self.strip = {}             # map name -> {(x, y): set(gameobject_id)}
		self.footprints = {}        # map name -> set((x, y)) authored footprint tiles placed there
		self.placements = {}        # map name -> placement count
		self.kept_edge = {}         # map name -> {(x, y): owners}
		self.kept_join = {}         # map name -> {(x, y): (owners, frozenset(today labels))}
		self.region_sizes = {}      # map name -> today's region sizes, by label


def placements_of(world, maps, plan, gameobject_id):
	placements = []
	for map_id, ax, ay in world.spawns.get(gameobject_id, []):
		entry = maps.get(world.maps.get(map_id, ""))
		if entry is None:
			plan.unobserved += 1
			continue
		placements.append((entry, ax, ay))
		plan.placements[entry.name] = plan.placements.get(entry.name, 0) + 1
	return placements


def candidates_of(covered, placements):
	"""Covered offsets blocked at EVERY placement; an off-map tile neither qualifies nor disqualifies."""
	candidates = []
	for dx, dy in covered:
		seen = 0
		blocked_everywhere = True
		for entry, ax, ay in placements:
			x, y = ax + dx, ay + dy
			if not entry.in_bounds(x, y):
				continue
			seen += 1
			if not entry.flags(x, y) & hbm_file.FLAG_BLOCKED:
				blocked_everywhere = False
				break
		if blocked_everywhere and seen > 0:
			candidates.append((dx, dy))
	return candidates


def build_plan(world, frames, maps, authored, options):
	plan = strip_plan()
	coverage_cache = {}
	decal_only = {}             # map name -> tiles a skipped decal would have stripped
	for gameobject_id, row in sorted(world.catalog.items()):
		placements = placements_of(world, maps, plan, gameobject_id)
		plan.observed[gameobject_id] = len(placements)

		tiles = authored.entries.get(gameobject_id, {}).get("tiles", [])
		for entry, ax, ay in placements:
			placed = plan.footprints.setdefault(entry.name, set())
			for dx, dy in tiles:
				if entry.in_bounds(ax + dx, ay + dy):
					placed.add((ax + dx, ay + dy))

		key = footprint_data.frame_key(*footprint_data.sheet_cell(row["display_id"]))
		record = frames.get(key)
		if record is None or not placements:
			continue
		if key not in coverage_cache:
			coverage_cache[key] = strip_coverage(record)
		covered = coverage_cache[key]
		plan.coverage[gameobject_id] = len(covered)
		candidates = candidates_of(covered, placements)
		skipped = row["category"] == CATEGORY_DECAL and not options.include_decals
		if skipped:
			plan.decal_types += 1
		else:
			plan.candidates[gameobject_id] = candidates

		for entry, ax, ay in placements:
			target = decal_only.setdefault(entry.name, set()) if skipped else plan.strip.setdefault(entry.name, {})
			for dx, dy in candidates:
				x, y = ax + dx, ay + dy
				if not entry.in_bounds(x, y):
					continue
				flags = entry.flags(x, y)
				if flags & hbm_file.FLAG_BLOCKED and not flags & hbm_file.FLAG_WATER:
					if skipped:
						target.add((x, y))
					else:
						target.setdefault((x, y), set()).add(gameobject_id)
	plan.decal_tiles = sum(len(tiles - set(plan.strip.get(name, {}))) for name, tiles in decal_only.items())
	apply_exclusions(maps, plan, options)
	return plan


def apply_exclusions(maps, plan, options):
	for name in sorted(plan.strip):
		entry = maps[name]
		s_tiles = plan.strip[name]
		if not options.include_edges:
			edge = {t: s_tiles.pop(t) for t in sorted(s_tiles) if entry.on_edge(*t)}
			if edge:
				plan.kept_edge[name] = edge
		if options.allow_joins or not s_tiles:
			continue
		footprint = plan.footprints.get(name, set())
		opening = [t for t in s_tiles if t not in footprint]
		kept, sizes = keep_regions_apart(entry, footprint, opening)
		plan.region_sizes[name] = sizes
		if kept:
			plan.kept_join[name] = {t: (s_tiles.pop(t), labels) for t, labels in kept.items()}


# =========================================================================================================
# per-placement footprints (HB-0750): the footprint alone blocks an object, so the map's own bit comes off
# =========================================================================================================

CATEGORY_TREE = 1                  # shared/game/gameobject.h gameobject_category::tree: felled in play, so its tiles open
NEIGHBOUR_COUNT = len(NEIGHBOURS_8)   # neighbours examined around a footprint tile
WALL_NEIGHBOURS = 6                # of 8: a footprint tile with this many impassable neighbours reads as a wall
CATEGORY_LABELS = dict(footprint_data.CATEGORY_NAMES)
CATEGORY_LABELS.update({5: "resource", 6: "station"})   # gameobject_category values the editor's table does not name
FOOTPRINT_QUERY = "SELECT gameobject_id, dx, dy FROM gameobject_footprints ORDER BY gameobject_id, dx, dy"
OUTCOMES = ("clear", "water", "edge", "join", "open")   # what a footprint tile ends up as, per category


def load_db_footprints():
	"""{gameobject_id: [(dx, dy)]} from hb_world.gameobject_footprints (read-only): the data the server blocks with."""
	connection, _schema = footprint_data.connect_world()
	try:
		with connection.cursor() as cursor:
			cursor.execute(FOOTPRINT_QUERY)
			rows = cursor.fetchall()
	finally:
		connection.close()
	tiles = {}
	for gameobject_id, dx, dy in rows:
		tiles.setdefault(int(gameobject_id), []).append((int(dx), int(dy)))
	return tiles


def build_footprint_plan(world, maps, db_footprints, options, categories):
	"""Per placement (not per type): every tile of the placement's footprint that the map blocks and is not water is
	cleared. Tiles outside a footprint are never touched. The footprint handed to the join check leaves the opening out,
	since the object is judged as absent (a felled tree, a removed prop)."""
	plan = strip_plan()
	plan.seen = {}                  # map name -> {(x, y): set(gameobject_id)}, every in-bounds footprint tile
	plan.water = {}                 # map name -> {(x, y): owners}
	plan.open = {}                  # map name -> {(x, y): owners} footprint tiles the map does not block
	for gameobject_id, row in sorted(world.catalog.items()):
		if row["category"] not in categories:
			continue
		placements = placements_of(world, maps, plan, gameobject_id)
		plan.observed[gameobject_id] = len(placements)
		for entry, ax, ay in placements:
			for dx, dy in db_footprints.get(gameobject_id, []):
				x, y = ax + dx, ay + dy
				if not entry.in_bounds(x, y):
					continue
				plan.seen.setdefault(entry.name, {}).setdefault((x, y), set()).add(gameobject_id)
				flags = entry.flags(x, y)
				if not flags & hbm_file.FLAG_BLOCKED:
					plan.open.setdefault(entry.name, {}).setdefault((x, y), set()).add(gameobject_id)
				elif flags & hbm_file.FLAG_WATER:
					plan.water.setdefault(entry.name, {}).setdefault((x, y), set()).add(gameobject_id)
				else:
					plan.strip.setdefault(entry.name, {}).setdefault((x, y), set()).add(gameobject_id)
	# Join baseline: the felled-tree case. Every tree footprint tile is open; every other footprint tile stays blocked
	# (it is the object standing), except the tiles being judged, which the join check opens one at a time.
	for name, seen in plan.seen.items():
		standing = {tile for tile, owners in seen.items()
			if any(world.catalog[g]["category"] != CATEGORY_TREE for g in owners)}
		plan.footprints[name] = standing - set(plan.strip.get(name, {}))
	apply_exclusions(maps, plan, options)
	return plan


def wall_review(maps, plan):
	"""Cleared tiles with >= WALL_NEIGHBOURS impassable neighbours (blocked, water or off-map) once the other cleared
	tiles are discounted: [(map, x, y, owners, count)]."""
	rows = []
	impassable = hbm_file.FLAG_BLOCKED | hbm_file.FLAG_WATER
	for name in sorted(plan.strip):
		entry = maps[name]
		opening = set(plan.strip[name])
		for (x, y), owners in sorted(plan.strip[name].items(), key=lambda item: (item[0][1], item[0][0])):
			count = 0
			for ox, oy in NEIGHBOURS_8:
				nx, ny = x + ox, y + oy
				if (nx, ny) in opening:
					continue
				if not entry.in_bounds(nx, ny) or entry.flags(nx, ny) & impassable:
					count += 1
			if count >= WALL_NEIGHBOURS:
				rows.append((name, x, y, owners, count))
	return rows


def tile_outcomes(plan, name):
	"""{(x, y): (outcome, owners)} for every footprint tile of one map."""
	result = {}
	for outcome, source in (("clear", plan.strip.get(name, {})), ("water", plan.water.get(name, {})),
			("open", plan.open.get(name, {})), ("edge", plan.kept_edge.get(name, {}))):
		for tile, owners in source.items():
			result[tile] = (outcome, owners)
	for tile, (owners, _labels) in plan.kept_join.get(name, {}).items():
		result[tile] = ("join", owners)
	return result


def report_footprints(world, maps, plan, categories, list_rows):
	by_category = {}                # category -> {outcome: unique tiles}; a shared tile counts for each owning category
	log("")
	log("== per map (unique footprint tiles; clear = map bit to remove, water/edge/join = kept by an exclusion, "
		"open = the map does not block it)")
	log("{:<20} {:>10} {:>7} {:>7} {:>6} {:>6} {:>7} {:>7}".format("map", "placements", "tiles", "clear", "water",
		"edge", "join", "open"))
	totals = dict.fromkeys(OUTCOMES, 0)
	for name in sorted(maps):
		outcomes = tile_outcomes(plan, name)
		counts = dict.fromkeys(OUTCOMES, 0)
		for outcome, owners in outcomes.values():
			counts[outcome] += 1
			for category in {world.catalog[g]["category"] for g in owners}:
				by_category.setdefault(category, dict.fromkeys(OUTCOMES, 0))[outcome] += 1
		for outcome in OUTCOMES:
			totals[outcome] += counts[outcome]
		if outcomes:
			log("{:<20} {:>10} {:>7} {:>7} {:>6} {:>6} {:>7} {:>7}".format(name, plan.placements.get(name, 0),
				len(outcomes), *(counts[o] for o in OUTCOMES)))
	log("")
	log("== totals by category (a tile shared by two categories counts in both)")
	log("{:<10} {:>10} {:>7} {:>7} {:>6} {:>6} {:>7} {:>7}".format("category", "placements", "tiles", "clear", "water",
		"edge", "join", "open"))
	placements_by_category = {}
	for gameobject_id, count in plan.observed.items():
		category = world.catalog[gameobject_id]["category"]
		placements_by_category[category] = placements_by_category.get(category, 0) + count
	for category in sorted(categories):
		counts = by_category.get(category, dict.fromkeys(OUTCOMES, 0))
		log("{:<10} {:>10} {:>7} {:>7} {:>6} {:>6} {:>7} {:>7}".format(CATEGORY_LABELS.get(category, "?"),
			placements_by_category.get(category, 0), sum(counts.values()), *(counts[o] for o in OUTCOMES)))
	log("")
	log("== totals (unique map tiles)")
	log("placements on loaded maps: {} ({} on maps with no .map file)".format(sum(plan.placements.values()),
		plan.unobserved))
	log("footprint tiles: {}   to clear: {}   kept water: {}   kept edge: {}   kept join: {}   not map-blocked: {}".format(
		sum(totals.values()), totals["clear"], totals["water"], totals["edge"], totals["join"], totals["open"]))
	by_type = {}
	for s_tiles in plan.strip.values():
		for owners in s_tiles.values():
			for gameobject_id in owners:
				by_type[gameobject_id] = by_type.get(gameobject_id, 0) + 1
	log("cleared by type: {}".format(", ".join("{}:{}".format(k, by_type[k]) for k in sorted(by_type))))
	for name in sorted(plan.kept_edge):
		for (x, y), owners in sorted(plan.kept_edge[name].items()):
			log("  edge kept: {} ({}, {}) type {}".format(name, x, y, ",".join(str(g) for g in sorted(owners))))
	for name in sorted(plan.kept_join):
		for (x, y), (owners, labels) in sorted(plan.kept_join[name].items()):
			sizes = sorted((plan.region_sizes[name][label] for label in labels), reverse=True)
			log("  join kept: {} ({}, {}) type {} regions {}".format(name, x, y,
				",".join(str(g) for g in sorted(owners)), "/".join(str(s) for s in sizes)))
	review = wall_review(maps, plan)
	sealed = sum(1 for row in review if row[4] == NEIGHBOUR_COUNT)
	listed = [row for row in review if row[4] < NEIGHBOUR_COUNT]
	log("")
	log("== wall/cliff review: cleared tiles with {}-{} of 8 neighbours impassable (other cleared tiles discounted), "
		"so one or two open sides: {}".format(WALL_NEIGHBOURS, NEIGHBOUR_COUNT - 1, len(listed)))
	log("   (not listed: {} tiles with all 8 neighbours impassable - sealed in blocked ground, clearing one only "
		"makes an unreachable pocket)".format(sealed))
	by_review = {}
	for name, x, y, owners, count in listed:
		for category in {world.catalog[g]["category"] for g in owners}:
			by_review[category] = by_review.get(category, 0) + 1
	log("   listed by category: {}".format(", ".join("{} {}".format(CATEGORY_LABELS.get(k, "?"), by_review[k])
		for k in sorted(by_review)) or "none"))
	for name, x, y, owners, count in listed[:list_rows] if list_rows else listed:
		log("  {} ({}, {}) type {} neighbours {}".format(name, x, y, ",".join(str(g) for g in sorted(owners)), count))


def stripped_attributes(entry, tiles):
	plane = bytearray(entry.attributes)
	for x, y in tiles:
		plane[y * entry.width + x] &= ~hbm_file.FLAG_BLOCKED & 0xff
	return bytes(plane)


# =========================================================================================================
# report
# =========================================================================================================

def category_name(world, gameobject_id):
	return footprint_data.CATEGORY_NAMES.get(world.catalog[gameobject_id]["category"], "?")


def report(world, maps, plan, top_count, all_maps):
	rows = []
	totals = {"s": 0, "walkable": 0, "footprint_open": 0}
	for name in sorted(maps):
		entry = maps[name]
		s_tiles = plan.strip.get(name, {})
		footprint = plan.footprints.get(name, set())
		walkable = [t for t in s_tiles if t not in footprint]
		footprint_open = sum(1 for x, y in footprint if not entry.flags(x, y) & hbm_file.FLAG_BLOCKED)
		totals["s"] += len(s_tiles)
		totals["walkable"] += len(walkable)
		totals["footprint_open"] += footprint_open
		rows.append((name, plan.placements.get(name, 0), len(s_tiles), len(walkable), footprint_open,
			len(plan.kept_edge.get(name, {})), len(plan.kept_join.get(name, {}))))

	touched = [r for r in rows if r[2] > 0]
	shown = sorted(rows if all_maps else touched, key=lambda r: (-r[2], r[0]))
	if not all_maps:
		shown = shown[:DEFAULT_MAP_ROWS]
	log("")
	log("== per map, by |S| (walkable = |S minus footprints| = newly walkable; kept = left blocked by an exclusion)")
	log("{:<20} {:>10} {:>8} {:>9} {:>11} {:>10} {:>10}".format("map", "placements", "|S|", "walkable", "fp_on_open",
		"kept_edge", "kept_join"))
	for row in shown:
		log("{:<20} {:>10} {:>8} {:>9} {:>11} {:>10} {:>10}".format(*row))
	if not all_maps:
		log("({} of {} map(s) with something to strip listed; --all-maps lists every map)".format(len(shown),
			len(touched)))

	log("")
	log("== totals")
	log("maps: {} loaded, {} to rewrite".format(len(maps), len(touched)))
	log("placements: {} on loaded maps, {} on maps with no .map file (ignored)".format(
		sum(plan.placements.values()), plan.unobserved))
	log("types with candidates: {} of {} placed types with art (decal types skipped: {})".format(
		sum(1 for c in plan.candidates.values() if c), len(plan.candidates), plan.decal_types))
	log("|S| (tiles losing map_flags::blocked): {}".format(totals["s"]))
	log("|S minus footprints| (newly walkable in game): {}".format(totals["walkable"]))
	log("footprint tiles on today-walkable ground (become object_blocked at runtime, not the strip): {}".format(
		totals["footprint_open"]))

	by_category = {}
	low_confidence = 0
	for name, s_tiles in plan.strip.items():
		footprint = plan.footprints.get(name, set())
		for tile, owners in s_tiles.items():
			if tile in footprint:
				continue
			for category in {category_name(world, g) for g in owners}:
				by_category[category] = by_category.get(category, 0) + 1
			if all(plan.observed[g] < LOW_PLACEMENT_COUNT for g in owners):
				low_confidence += 1
	log("newly walkable by owning category (a tile under two categories counts in both): {}".format(
		", ".join("{} {}".format(k, by_category[k]) for k in sorted(by_category)) or "none"))
	log("newly walkable owned ONLY by types placed < {} times (one look decided it): {}".format(
		LOW_PLACEMENT_COUNT, low_confidence))
	report_exclusions(world, plan)
	report_types(world, plan, top_count)


def report_exclusions(world, plan):
	log("")
	log("== exclusions (tiles left blocked that the rule alone would strip)")
	log("decal-only tiles (decals skipped): {}".format(plan.decal_tiles))
	edge_count = sum(len(v) for v in plan.kept_edge.values())
	log("edge row/column tiles kept: {}".format(edge_count))
	for name in sorted(plan.kept_edge):
		for (x, y), owners in sorted(plan.kept_edge[name].items()):
			log("  edge kept: {} ({}, {}) type {}".format(name, x, y, ",".join(str(g) for g in sorted(owners))))
	pairs = {}                  # (map, labels) -> [tiles, owners]
	for name, kept in plan.kept_join.items():
		for tile, (owners, labels) in kept.items():
			entry = pairs.setdefault((name, labels), [[], set()])
			entry[0].append(tile)
			entry[1].update(owners)
	join_count = sum(len(v) for v in plan.kept_join.values())
	nooks = sum(len(tiles) for (name, labels), (tiles, _) in pairs.items()
		if min(plan.region_sizes[name][label] for label in labels) < NOOK_TILES)
	log("join tiles kept (opening one would connect regions separate today): {} over {} region group(s); {} of them "
		"only keep a nook (< {} tiles) apart".format(join_count, len(pairs), nooks, NOOK_TILES))
	ranked = sorted(pairs.items(), key=lambda item: (-sorted(plan.region_sizes[item[0][0]][label]
		for label in item[0][1])[-2], item[0][0]))
	for (name, labels), (tiles, owners) in ranked[:DEFAULT_JOIN_ROWS]:
		sizes = sorted((plan.region_sizes[name][label] for label in labels), reverse=True)
		log("  join kept: {} regions of {} tiles kept apart by {} tile(s) e.g. {} (type(s) {})".format(name,
			" / ".join(str(s) for s in sizes), len(tiles), sorted(tiles)[0], ",".join(str(g) for g in sorted(owners))))
	if len(ranked) > DEFAULT_JOIN_ROWS:
		log("  ... {} more group(s), each keeping a smaller region apart".format(len(ranked) - DEFAULT_JOIN_ROWS))


def report_types(world, plan, top_count):
	contribution = {}
	for name, s_tiles in plan.strip.items():
		footprint = plan.footprints.get(name, set())
		for tile, owners in s_tiles.items():
			for gameobject_id in owners:
				counts = contribution.setdefault(gameobject_id, [0, 0])
				counts[0] += 1
				if tile not in footprint:
					counts[1] += 1
	log("")
	log("== top {} contributing types (a shared tile counts for every owner)".format(top_count))
	log("{:>6} {:>7} {:<9} {:>10} {:>7} {:>10} {:>6} {:>9}".format("id", "display", "category", "placements",
		"covered", "candidates", "S", "walkable"))
	ranked = sorted(contribution.items(), key=lambda item: (-item[1][0], item[0]))[:top_count]
	for gameobject_id, (s_count, walkable) in ranked:
		log("{:>6} {:>7} {:<9} {:>10} {:>7} {:>10} {:>6} {:>9}".format(gameobject_id,
			world.catalog[gameobject_id]["display_id"], category_name(world, gameobject_id),
			plan.observed[gameobject_id], plan.coverage.get(gameobject_id, 0),
			len(plan.candidates.get(gameobject_id, [])), s_count, walkable))


def safety_check(maps, plan):
	"""The in-game result (strip, footprints blocked) against today (footprints blocked too, as the server's region
	map will see it): reachable vs pocket tiles, edge tiles, and today-regions the result joins."""
	totals = {"reachable": 0, "pockets": 0, "edge": 0, "joins": 0}
	reachable = {}              # map name -> newly walkable tiles a player can reach, off the edge
	findings = []
	for name in sorted(plan.strip):
		s_tiles = plan.strip[name]
		if not s_tiles:
			continue
		entry = maps[name]
		width = entry.width
		footprint = plan.footprints.get(name, set())
		before = runtime_passable(entry, footprint)
		after = list(before)
		newly = [t for t in s_tiles if t not in footprint]
		for x, y in newly:
			after[y * width + x] = True
		before_labels, before_sizes = walkable_regions(entry.width, entry.height, before)
		after_labels, _ = walkable_regions(entry.width, entry.height, after)
		joined = {}
		for index, label in enumerate(before_labels):
			if label != NO_LABEL:
				joined.setdefault(after_labels[index], set()).add(label)
		for x, y in newly:
			if after_labels[y * width + x] in joined:
				totals["reachable"] += 1
				if not entry.on_edge(x, y):
					reachable.setdefault(name, set()).add((x, y))
			else:
				totals["pockets"] += 1
			if entry.on_edge(x, y):
				totals["edge"] += 1
				findings.append("edge tile: {} ({}, {})".format(name, x, y))
		for after_label, before_set in sorted(joined.items()):
			if len(before_set) > 1:
				totals["joins"] += 1
				findings.append("JOIN: {} today-regions of {} tiles become one".format(name,
					" / ".join(str(s) for s in sorted((before_sizes[b] for b in before_set), reverse=True))))
	log("")
	log("== safety (in game = strip + footprints blocked, against today + footprints blocked; 8-way over is_passable)")
	log("newly walkable and reachable from today's walkable ground: {}".format(totals["reachable"]))
	log("newly walkable but in a pocket nothing can reach (harmless): {}".format(totals["pockets"]))
	log("newly walkable on the map edge row/column: {}".format(totals["edge"]))
	log("today-regions joined (any size): {}".format(totals["joins"]))
	for finding in findings:
		log("  " + finding)
	return reachable


def pick_samples(world, plan, reachable, count):
	"""Reachable newly walkable tiles owned by one type, interleaving tree / prop / building, spread over maps."""
	pools = {category: [] for category in SAMPLE_CATEGORIES}
	for name in sorted(plan.strip):
		open_tiles = reachable.get(name, set())
		for (x, y), owners in sorted(plan.strip[name].items()):
			if (x, y) not in open_tiles or len(owners) != 1:
				continue
			gameobject_id = next(iter(owners))
			category = world.catalog[gameobject_id]["category"]
			if category in pools:
				pools[category].append((name, x, y, gameobject_id, category_name(world, gameobject_id)))
	chooser = random.Random(SAMPLE_SEED)
	for pool in pools.values():
		chooser.shuffle(pool)
	picked = []
	used_maps = set()
	while len(picked) < count and any(pools.values()):
		for category in SAMPLE_CATEGORIES:
			pool = pools[category]
			if not pool or len(picked) >= count:
				continue
			# prefer a map no sample has shown yet, then a map this category has not shown
			pool[:] = [s for s in pool if not any(p[0] == s[0] and max(abs(p[1] - s[1]), abs(p[2] - s[2])) <
				SAMPLE_SPACING_TILES for p in picked)]
			if not pool:
				continue
			shown = {s[0] for s in picked if s[4] == pool[0][4]}
			index = next((i for i, s in enumerate(pool) if s[0] not in used_maps),
				next((i for i, s in enumerate(pool) if s[0] not in shown), 0))
			sample = pool.pop(index)
			used_maps.add(sample[0])
			picked.append(sample)
	return picked


# =========================================================================================================
# write
# =========================================================================================================

def write_maps(maps, plan, out_dir):
	written = 0
	for name in sorted(plan.strip):
		tiles = plan.strip[name]
		if not tiles:
			continue
		entry = maps[name]
		data = entry.file.with_attributes(stripped_attributes(entry, tiles))
		target = os.path.join(out_dir, os.path.basename(entry.path))
		hbm_file.write_atomic(target, data)
		check = hbm_file.hbm_file.read(target)
		if check.computed_hash() != check.content_hash:
			raise RuntimeError("{}: written file's hash does not verify".format(target))
		written += 1
		log("wrote {} ({} tile(s) unblocked, hash {:016x})".format(os.path.relpath(target, footprint_data.REPO),
			len(tiles), check.content_hash))
	log("--write: {} map(s) rewritten into {}".format(written, os.path.relpath(out_dir, footprint_data.REPO)))


# =========================================================================================================
# entry
# =========================================================================================================

def parse_arguments():
	parser = argparse.ArgumentParser(description="HB-0321 map footprint strip (dry run unless --write)")
	parser.add_argument("--write", action="store_true", help="rewrite the maps (default: report only)")
	parser.add_argument("--maps-dir", default=footprint_data.MAPS_DIR, help="maps to read (default stage/shared/maps)")
	parser.add_argument("--out-dir", default=None, help="where --write puts the maps (default: --maps-dir, in place)")
	parser.add_argument("--source", choices=("auto", "mysql", "seed"), default="auto",
		help="world catalog + placements: MySQL hb_world (read-only), the seed baseline, or auto")
	parser.add_argument("--footprints", default=footprint_data.AUTHORED_PATH, help="authored footprint JSON")
	parser.add_argument("--hbacli", default=os.environ.get(footprint_data.HBACLI_ENV, footprint_data.HBACLI_DEFAULT),
		help="hbacli.exe, only needed when the art cache is stale")
	parser.add_argument("--samples", type=int, default=DEFAULT_SAMPLES, help="tester sample coordinates")
	parser.add_argument("--top", type=int, default=DEFAULT_TOP, help="top contributing types listed")
	parser.add_argument("--all-maps", action="store_true", help="list every map, not the top {}".format(
		DEFAULT_MAP_ROWS))
	parser.add_argument("--include-decals", action="store_true", help="let decal art strip too (default: skipped)")
	parser.add_argument("--include-edges", action="store_true", help="strip edge row/column tiles too (default: kept)")
	parser.add_argument("--allow-joins", action="store_true",
		help="strip tiles that join regions separate today (default: kept blocked)")
	parser.add_argument("--per-placement", action="store_true",
		help="HB-0750: clear the blocked bit on each placement's own hb_world footprint tiles, nothing else. Reads "
			"MySQL only (--source seed is refused). Decals are INCLUDED by default here (--categories drops them); "
			"--include-decals does not apply in this mode")
	parser.add_argument("--categories", default=",".join(str(c) for c in sorted(CATEGORY_LABELS)),
		help="--per-placement: gameobject categories included (default: all)")
	parser.add_argument("--list-rows", type=int, default=0, help="--per-placement: wall review rows listed (0 = all)")
	parser.add_argument("--self-test", action="store_true", help="run the writer self-test and exit")
	return parser.parse_args()


def main():
	arguments = parse_arguments()
	if arguments.self_test:
		import self_test
		return 0 if self_test.run(arguments.maps_dir) else 1

	options = strip_options(arguments.include_decals, arguments.include_edges, arguments.allow_joins)
	maps = load_maps(arguments.maps_dir)
	log("maps: {} from {}".format(len(maps), os.path.relpath(arguments.maps_dir, footprint_data.REPO)))
	if arguments.per_placement and arguments.source == "seed":
		raise SystemExit("--per-placement reads placements and footprints from the live hb_world: --source seed is refused")
	world = footprint_data.load_world("mysql" if arguments.per_placement else arguments.source)
	log("world: {} ({} catalog types, {} placements)".format(world.source, len(world.catalog),
		sum(len(v) for v in world.spawns.values())))
	if arguments.per_placement:
		categories = {int(c) for c in arguments.categories.split(",") if c.strip()}
		db_footprints = load_db_footprints()
		log("footprints: hb_world.gameobject_footprints ({} types, {} tiles); categories {}".format(len(db_footprints),
			sum(len(v) for v in db_footprints.values()), sorted(categories)))
		plan = build_footprint_plan(world, maps, db_footprints, options, categories)
		report_footprints(world, maps, plan, categories, arguments.list_rows)
		reachable = safety_check(maps, plan)
		log("")
		log("== tester samples: reachable newly walkable tiles (walkable after the strip + runtime footprints)")
		for sample in pick_samples(world, plan, reachable, arguments.samples):
			log("{:<20} x={:<4} y={:<4} type {:<5} {}".format(*sample))
		if arguments.write:
			out_dir = arguments.out_dir or arguments.maps_dir
			os.makedirs(out_dir, exist_ok=True)
			write_maps(maps, plan, out_dir)
		else:
			log("")
			log("dry run: nothing written (--write rewrites the maps)")
		return 0
	authored = footprint_data.authored_store(arguments.footprints)
	frames = footprint_data.load_art({row["display_id"] for row in world.catalog.values()}, arguments.hbacli)
	log("footprints: {} ({} entries, every entry applied, reviewed or not)".format(
		os.path.relpath(arguments.footprints, footprint_data.REPO), len(authored.entries)))
	log("exclusions: decals {}, edge tiles {}, region joins {}".format(
		"stripped" if options.include_decals else "skipped", "stripped" if options.include_edges else "kept",
		"allowed" if options.allow_joins else "kept blocked"))

	plan = build_plan(world, frames, maps, authored, options)
	report(world, maps, plan, arguments.top, arguments.all_maps)
	reachable = safety_check(maps, plan)
	log("")
	log("== tester samples: reachable newly walkable tiles (walkable after the strip + runtime footprints)")
	for sample in pick_samples(world, plan, reachable, arguments.samples):
		log("{:<20} x={:<4} y={:<4} type {:<5} {}".format(*sample))

	if arguments.write:
		out_dir = arguments.out_dir or arguments.maps_dir
		os.makedirs(out_dir, exist_ok=True)
		write_maps(maps, plan, out_dir)
	else:
		log("")
		log("dry run: nothing written (--write rewrites the maps)")
	return 0


if __name__ == "__main__":
	sys.exit(main())
