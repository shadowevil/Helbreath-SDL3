"""Bake the grass masks and the saved look into one JSON for the client (data/grass_tiles.json).

    python src/tools/grass_painter/export_grass.py [--out <path>]

Default output: build/grass_painter/grass_tiles.json (nothing is put into a .hba here).

HB-0815: also writes stage/server/data/herb_ground.json (the durable server source; --herb-out overrides): the same
tile selection, limited to tiles whose grass mask covers >= 500 of 1024 pixels. deploy_assets.py --side server ships it.

Which tiles are written (the painter's own rule, grass_data.grass_model.tile_info / app.js grows()):
- a painted mask (painted_grass.json) always wins, with its optional Dense layer;
- otherwise the classifier's mask, only when confidence >= 75 % (grass_classify.QUALIFY) and a mask exists, after
  grass_overrides.json is applied (not_grass drops the mask, not_auto holds it under the bar). An auto-mask has no Dense layer.
- a painted tile with no grass pixel is not written (it grows nothing).

Layout (authored-JSON rule: tab indent, no empty lines, LF): version, look (copied exactly as saved), view,
object_displacement ({"default": 0, "objects": [{"display_id": n, "weight": w}]}, weight 0..1 scaling push strength
only; OFF by default: only the weights the user authored in the painter are written, zeros omitted),
object_intrusion ({"default": 1, "objects": [{"display_id": n, "scale": 0}]}, HB-0808: the flower beds and, HB-0809, the
baked grass patches and, HB-0815, the herb plants (display ids 1589-1619) opt out of grass growing over object edges),
walls (HB-0816: one line per map, {"map": name, "tiles": [x, y, x, y, ...]}, the painter's footprint tiles, which wall
a connected bald pass's patches; see map_walls), then tiles, one tile per line sorted by id: {"id": n, "rows": [32 hex rows]} or {"id": n, "full": true}, plus optional
"dense": [32 hex rows]. A "full" tile means every pixel grows grass.

view = the painter's view-option defaults: colour ("stretch" or "root"), decals ("object" sorts and occludes like the
client, "ground" is flat), decals_block_roots (no roots under decals), roots_under_art (false = no roots under object
art, trees exempt).
"""

import argparse
import json
import os
import sys
import time

TOOL_DIR = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, TOOL_DIR)
import grass_data as gd  # noqa: E402 - the store loader, the classifier results loader, the mask format
import grass_classify as gc  # noqa: E402 - QUALIFY and the hand-check overrides

OUT_VERSION = 1
DEFAULT_OUT = os.path.join(gd.CACHE_DIR, "grass_tiles.json")
FULL_ROW = "ffffffff"
EMPTY_ROW = "00000000"
# the painter's page defaults (index.tpl: colour, decals, decal-roots, art-roots)
VIEW_DEFAULTS = {"colour": "stretch", "decals": "object", "decals_block_roots": True, "roots_under_art": False}
# HB-0808: grass grows over every object's near edge (scale 1) except the flower beds (user, 2026-10-31: "all objects
# except the flower bed objects"), display ids 1537-1588 (HB-0805)
INTRUSION_DEFAULT = 1
FLOWER_BED_DISPLAY_IDS = range(1537, 1589)
# HB-0809: the baked grass patches are grass art already (user, 2026-10-31: opt out like the beds)
GRASS_PATCH_DISPLAY_IDS = (63, 67, 68, 69, 420, 421, 422, 423, 424, 528, 529, 530, 531, 532, 533, 534, 535, 536, 537,
	538, 539, 540, 541, 542, 543, 544, 545, 575, 576, 577, 578, 579, 580, 956, 957, 959, 960, 961, 962)
# HB-0815: herb plants are upright object-layer plants; grass does not grow over their edges (PM ruling 2026-10-31)
HERB_DISPLAY_IDS = range(1589, 1620)
# footprint_data.load_world_seed names its source "seed <path>": the auto fallback's mark
SEED_SOURCE_PREFIX = "seed "
NO_INTRUSION_DISPLAY_IDS = sorted(set(FLOWER_BED_DISPLAY_IDS) | set(GRASS_PATCH_DISPLAY_IDS) | set(HERB_DISPLAY_IDS))
# HB-0815: the server's notion of grass (herbalism_contracts.md C.1): tiles whose grass mask covers >= 500 of 1024 pixels
HERB_GROUND_VERSION = 1
HERB_GROUND_MIN_SHARE_PERMILLE = 500
TILE_PIXELS = 1024
HERB_GROUND_MIN_PIXELS = TILE_PIXELS * HERB_GROUND_MIN_SHARE_PERMILLE // 1000
# the durable source (deploy_assets.py mirrors stage/server/data to <server assets>/data)
DEFAULT_HERB_OUT = os.path.abspath(os.path.join(TOOL_DIR, "..", "..", "..", "stage", "server", "data", "herb_ground.json"))


class result_loader(gd.grass_model):
	"""Only the classifier-results half of the painter's model (no map, art or hbacli needed)."""

	def __init__(self):
		self.results, self.review_items, self.results_stamp = {}, [], None


def is_full(rows):
	return all(r == FULL_ROW for r in rows)


def has_pixels(rows):
	return any(r != EMPTY_ROW for r in rows)


def mask_pixels(rows):
	return sum(bin(int(r, 16)).count("1") for r in rows)


def intersect_rows(dense, rows):
	# Dense only counts where grass is set (app.js layeredMask)
	return ["{:08x}".format(int(d, 16) & int(r, 16)) for d, r in zip(dense, rows)]


def list_block(opening, items, closing):
	"""A JSON list's lines: opening + "[", one item per line, then "\\t]" + closing; "[]" on the opening line when empty
	(authored-JSON rule: never an empty line, never a bare bracket pair over two lines)."""
	if not items:
		return [opening + "[]" + closing]
	return [opening + "[", ",\n".join(items), "\t]" + closing]


def map_walls(world_source, hbacli):
	"""HB-0816: {map name: sorted [(x, y)]}, the painter's footprint tiles (sim.js setArea blockedTile, grass_data.area
	objects): every placement in gameobject_spawns whose object has art, on its authored footprint (no entry or [] =
	a walk-over, blocks nothing), clipped to the map. Runtime-spawned resources are not placements, so not walls."""
	world = gd.fd.load_world(world_source)
	if world_source == "auto" and world.source.startswith(SEED_SOURCE_PREFIX):
		print("WARNING: MySQL hb_world is unreachable - the walls come from the seed placements ({}), not the live "
			"hb_world placements, and may differ from what the painter shows against the live world".format(world.source))
	sizes = {}
	for name, path in gd.pd.hbm_file.index_maps(gd.pd.MAPS_DIR).items():
		tiles, _attrs = gd.pd.load_map(path)
		sizes[name] = (tiles.shape[1], tiles.shape[0])
	frames = gd.fd.load_art({row["display_id"] for row in world.catalog.values()}, hbacli)
	footprints = gd.fd.authored_store(gd.fd.AUTHORED_PATH)   # read only
	walls = {}
	for gid, spawns in world.spawns.items():
		row = world.catalog.get(gid)
		if row is None or gd.fd.frame_key(*gd.fd.sheet_cell(row["display_id"])) not in frames:
			continue   # the painter places no object it has no art for
		entry = footprints.entries.get(gid)
		offsets = [] if entry is None else [(int(dx), int(dy)) for dx, dy in entry["tiles"]]   # no entry = walk-over (HB-0830)
		for map_id, x, y in spawns:
			name = world.maps.get(map_id)
			if name not in sizes:
				continue
			width, height = sizes[name]
			for dx, dy in offsets:
				tx, ty = x + dx, y + dy
				if 0 <= tx < width and 0 <= ty < height:
					walls.setdefault(name, set()).add((tx, ty))
	return world.source, {name: sorted(cells, key=lambda c: (c[1], c[0])) for name, cells in sorted(walls.items())}


def main():
	parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
	parser.add_argument("--out", default=DEFAULT_OUT)
	parser.add_argument("--herb-out", default=DEFAULT_HERB_OUT, help="herb_ground.json (default: stage/server/data)")
	parser.add_argument("--world", default="auto", choices=("auto", "mysql", "seed"),
		help="where the placements come from, as the painter's --world (default auto: MySQL, else the seed)")
	parser.add_argument("--hbacli", default=os.environ.get(gd.pd.HBACLI_ENV, gd.pd.HBACLI_DEFAULT),
		help="only needed when the object art cache is stale")
	args = parser.parse_args()
	started = time.perf_counter()
	build_root = os.path.dirname(os.path.abspath(gd.CACHE_DIR))
	if not os.path.abspath(args.out).startswith(build_root + os.sep):
		sys.exit("--out must be under {}".format(build_root))

	with open(gd.STORE_PATH, encoding="utf-8") as handle:
		saved = json.load(handle)
	look = saved.get("look")
	if not isinstance(look, dict) or "globals" not in look:
		sys.exit("painted_grass.json has no saved look (globals + passes); save one in the painter first")
	painted, dense = {}, {}
	for entry in saved.get("tiles", []):
		gd.pd.rows_to_mask(entry["rows"])      # refuse to export a corrupt painting
		painted[int(entry["id"])] = [r.lower() for r in entry["rows"]]
		if entry.get("dense") is not None:
			gd.pd.rows_to_mask(entry["dense"])
			dense[int(entry["id"])] = [r.lower() for r in entry["dense"]]

	loader = result_loader()
	loader.load_results()          # sheets + hand-check overrides applied, as the painter does
	auto = {tid: r["rows"] for tid, r in loader.results.items() if r["conf"] >= gc.QUALIFY and r.get("rows")}

	chosen = {}
	for tid in set(painted) | set(auto):
		rows = painted[tid] if tid in painted else auto[tid]
		if not has_pixels(rows):
			continue
		chosen[tid] = rows

	lines = ["{", '\t"version": {},'.format(OUT_VERSION), '\t"look": {']
	passes = look.get("passes")
	globals_ = look.get("globals", {})
	high = look.get("high")      # HB-0745: the High blade shape, copied as saved (absent = the client's defaults)
	variation = look.get("variation")   # HB-0812: the variation swings, copied as saved (absent = 0, meadow_size 256)
	lines.append('\t\t"globals": {}{}'.format(json.dumps(globals_, sort_keys=True), "," if passes is not None or high is not None or variation is not None else ""))
	if passes is not None:
		lines.append('\t\t"passes": [')
		lines.append(",\n".join("\t\t\t" + json.dumps(p, sort_keys=True) for p in passes))
		lines.append("\t\t]" + ("," if high is not None or variation is not None else ""))
	if high is not None:
		lines.append('\t\t"high": {}{}'.format(json.dumps(high, sort_keys=True), "," if variation is not None else ""))
	if variation is not None:
		lines.append('\t\t"variation": {}'.format(json.dumps(variation, sort_keys=True)))
	lines.append("\t},")
	lines.append('\t"view": {},'.format(json.dumps(VIEW_DEFAULTS)))
	# HB-0745: per-object displacement, off by default: only the weights the user authored are written
	user_weights = gd.clean_displacement(saved.get("object_displacement", {}))
	weights = gd.effective_displacement(user_weights)
	lines.append('\t"object_displacement": {"default": 0, "objects": [')
	lines.append(",\n".join('\t\t{{"display_id": {}, "weight": {}}}'.format(d, json.dumps(w)) for d, w in weights.items()))
	lines.append("\t]},")
	lines += list_block('\t"object_intrusion": {{"default": {}, "objects": '.format(INTRUSION_DEFAULT),
		['\t\t{{"display_id": {}, "scale": 0}}'.format(d) for d in NO_INTRUSION_DISPLAY_IDS], "},")
	# HB-0816: per map, the footprint tiles that wall the connected bald patches, flat [x, y, x, y, ...]
	world_source, walls = map_walls(args.world, args.hbacli)
	lines += list_block('\t"walls": ', ['\t\t{{"map": {}, "tiles": {}}}'.format(json.dumps(name),
		json.dumps([v for c in cells for v in c])) for name, cells in walls.items()], ",")
	lines.append('\t"tiles": [')
	counts = {"full": 0, "masked": 0, "dense": 0, "painted": 0, "auto": 0}
	tile_lines = []
	for tid in sorted(chosen):
		rows = chosen[tid]
		counts["painted" if tid in painted else "auto"] += 1
		if is_full(rows):
			body = '"id": {}, "full": true'.format(tid)
			counts["full"] += 1
		else:
			body = '"id": {}, "rows": {}'.format(tid, json.dumps(rows))
			counts["masked"] += 1
		layer = intersect_rows(dense[tid], rows) if tid in painted and tid in dense else None
		if layer is not None and has_pixels(layer):
			body += ', "dense": {}'.format(json.dumps(layer))
			counts["dense"] += 1
		tile_lines.append("\t\t{" + body + "}")
	lines.append(",\n".join(tile_lines))
	lines += ["\t]", "}"]
	text = "\n".join(line for line in lines if line != "") + "\n"
	json.loads(text)      # the result must parse

	os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
	with open(args.out, "w", encoding="utf-8", newline="\n") as handle:
		handle.write(text)
	size = len(text.encode("utf-8"))

	herb_tiles = sorted(tid for tid, rows in chosen.items() if mask_pixels(rows) >= HERB_GROUND_MIN_PIXELS)
	herb_lines = ["{", '\t"version": {},'.format(HERB_GROUND_VERSION),
		'\t"min_share_permille": {},'.format(HERB_GROUND_MIN_SHARE_PERMILLE), '\t"tiles": {}'.format(json.dumps(herb_tiles)), "}"]
	herb_text = "\n".join(herb_lines) + "\n"
	json.loads(herb_text)
	os.makedirs(os.path.dirname(os.path.abspath(args.herb_out)), exist_ok=True)
	with open(args.herb_out, "w", encoding="utf-8", newline="\n") as handle:
		handle.write(herb_text)
	print("herb ground: {} tiles (>= {} of {} px) -> {}".format(
		len(herb_tiles), HERB_GROUND_MIN_PIXELS, TILE_PIXELS, args.herb_out))
	print("grass export: {} tiles (full {}, masked {}, with dense {}; painted {}, auto {})".format(
		len(chosen), counts["full"], counts["masked"], counts["dense"], counts["painted"], counts["auto"]))
	print("object displacement: {} user edits, {} weighted objects written".format(len(user_weights), len(weights)))
	print("walls: {} footprint tiles over {} maps (placements: {})".format(
		sum(len(c) for c in walls.values()), len(walls), world_source))
	print("output: {} bytes -> {}".format(size, args.out))
	print("run time: {:.2f} s".format(time.perf_counter() - started))


if __name__ == "__main__":
	main()
