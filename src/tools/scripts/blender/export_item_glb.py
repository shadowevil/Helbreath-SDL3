"""Export 3D item meshes fitted to the player bodies, one .glb per item per sex, plus data/item_models.json, and gate
them (Blender 5.2, headless).

Per sex: the zoned body (export_player_glb.py --zones-from) is imported; held items close the hand on their handle;
each item is fitted (item_fit.fit), written on the body's skeleton (item_fit.writer), re-imported, and checked with
the body and underwear (item_fit.gate): mesh integrity, soft stretch, standoff, cover zones, the clip check for each
item alone and all items together, cell extent, sleeves, then the ratchet against item_gate_baseline.json (the first
run writes it; a later rise fails). Exits 1 when the gate fails; the report names each failure.

usage: blender -b --factory-startup -P src/tools/scripts/blender/export_item_glb.py --
       [--items long_sword knights_hauberk] [--sex male female] [--body-dir working/player_renders/glb_zones]
       [--out-dir working/item_glb] [--preview] [--rebaseline]
"""

import argparse
import json
import os
import re
import sys
import time
import traceback

import bpy
import numpy

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from item_fit import fit, gate, glb, grip, scene, shape, writer, zones  # noqa: E402

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", "..", ".."))
SOURCES_PATH = os.path.join(os.path.dirname(os.path.abspath(__file__)), "item_sources.json")
INDEX_PATH = os.path.join(ROOT, "working", "item_renders", "reference_art", "index.json")
BODY_DIR = os.path.join(ROOT, "working", "player_renders", "glb_zones")
OUT_DIR = os.path.join(ROOT, "working", "item_glb")
SCRATCH_DIR = os.path.join(ROOT, ".claude", "scratch", "blender", "export_item_glb")
SEXES = ("male", "female")
MODELS_VERSION = 1
# data/player_models.json px_per_metre per sex (the game camera's scale; the cell check projects with it)
PX_PER_METRE = {"male": 36.95, "female": 35.4}
# Standoff bands, mm off the skin (decision 1; [A: tune]): rank -> [min, max]. RANK_ORDER is inner to outer (a
# JSON object keeps no order once parsed); held items are gripped, no standoff, and never hidden by a cover.
BANDS = {
	"underwear": [0, 3], "legwear": [6, 12], "boots": [6, 12], "helm": [6, 12], "under_armor": [8, 10],
	"body_armour": [14, 22], "robe": [14, 22], "cape": [24, 40], "shield": [0, 0], "held": [0, 0],
}
RANK_ORDER = ["underwear", "legwear", "boots", "helm", "under_armor", "body_armour", "robe", "cape", "shield", "held"]
FINGER_NAMES = [f.lower() for f in grip.FINGER_ORDER]
HAND_FIT = {"hand_right": "Right", "hand_left": "Left"}
# the client draws a held item on the clip's own hand (no hold-layer IK yet, plan wave 4): the gate and the preview
# check what it draws, and the idle blade angle is baked into the item instead (item_sources "idle_blade")
HOLD_LAYER_IN_CLIENT = False
UNDERWEAR_RANK = "underwear"
# the bind frame: the imported body's rest positions mapped to glTF must land on the glb's own within this (m)
BIND_FRAME_TOLERANCE_M = 1e-5
# the re-imported item's rest positions against the fitted ones (m): float32 storage only
REIMPORT_TOLERANCE_M = 1e-5
BASELINE_NAME = "item_gate_baseline.json"
QUICK_SAMPLES_PER_CLIP = 2
PREVIEW_NAME = "wave1_preview.jpg"


def log(text):
	print("[export_item_glb] " + text, flush=True)


def parse_args():
	argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
	parser = argparse.ArgumentParser(prog="export_item_glb")
	parser.add_argument("--items", nargs="+", default=None)
	parser.add_argument("--sex", nargs="+", default=list(SEXES), choices=SEXES)
	parser.add_argument("--body-dir", default=BODY_DIR)
	# default OUT_DIR; --quick and subset runs refuse to run without an explicit one (they never overwrite the deliverables)
	parser.add_argument("--out-dir", default=None)
	parser.add_argument("--preview", action="store_true")
	# replace the baseline with this run's counts (only when a fit change is meant to move them)
	parser.add_argument("--rebaseline", action="store_true")
	# a few frames per clip and no baseline: a smoke run while changing the tools
	parser.add_argument("--quick", action="store_true")
	parser.add_argument("--scratch", default=SCRATCH_DIR)
	return parser.parse_args(argv)


def snake_case(name):
	return re.sub(r"[^a-z0-9]+", "_", name.lower()).strip("_")


def load_sources(keys):
	with open(SOURCES_PATH, encoding="utf-8") as stream:
		sources = json.load(stream)["items"]
	with open(INDEX_PATH, encoding="utf-8") as stream:
		index = json.load(stream)
	chosen = {}
	unknown = [k for k in keys or () if k not in sources]
	if unknown:
		raise SystemExit("export_item_glb: unknown --items %s (known: %s)" % (", ".join(unknown), ", ".join(sorted(sources))))
	for key in keys or sources:
		entry = dict(sources[key])
		rows = [row for row in index if row["id"] == entry["item_id"]]
		if not rows:
			raise RuntimeError("%s: item %d is not in %s" % (key, entry["item_id"], INDEX_PATH))
		if snake_case(rows[0]["name"]) != key:
			raise RuntimeError("%s: the look name is %r (key %s)" % (key, rows[0]["name"], snake_case(rows[0]["name"])))
		stem = os.path.splitext(os.path.basename(entry["mesh"]))[0]
		entry["display_ids"] = sorted({row["display_id"] for row in index if os.path.splitext(row["file"])[0] == stem})
		entry["name"] = rows[0]["name"]
		chosen[key] = entry
	return chosen


def rank_number(rank):
	"""Layer order: the body 0, then RANK_ORDER from 1 (underwear)."""
	return RANK_ORDER.index(rank) + 1


def body_face_zones(body_path):
	"""The zoned body's faces in glTF space: (centroids, zone ids), every skin mesh (body and body_under_*)."""
	document, binary = glb.read_glb(body_path)
	centroids, ids = [], []
	for mesh in document["meshes"]:
		for primitive in mesh["primitives"]:
			material = document["materials"][primitive["material"]].get("name") if "material" in primitive else None
			if material != "skin":
				continue
			P = glb.accessor_array(document, binary, primitive["attributes"]["POSITION"]).astype(numpy.float64)
			Z = glb.accessor_array(document, binary, primitive["attributes"][zones.ATTRIBUTE])[:, 0]
			T = glb.accessor_array(document, binary, primitive["indices"]).reshape(-1, 3)
			centroids.append(P[T].mean(1))
			ids.append(Z[T[:, 0]])
	return numpy.concatenate(centroids), numpy.concatenate(ids)


def bind_frame_error(arm, body, body_path):
	"""The imported body at rest, mapped to glTF, against the glb's own positions (the item writer's frame)."""
	document, binary = glb.read_glb(body_path)
	mesh = next(m for m in document["meshes"] if m["name"] == scene.BODY_NAME)
	stored = glb.accessor_array(document, binary, mesh["primitives"][0]["attributes"]["POSITION"]).astype(numpy.float64)
	scene.set_rest(arm)
	mapped = scene.to_gltf(arm, scene.evaluated(body)[0])
	if len(mapped) != len(stored):
		return float("inf")
	return float(numpy.abs(mapped - stored).max())


def reimport_item(path, arm, key):
	"""The written item glb back into the scene, skinned to the body's armature (its own armature removed); named
	key + '_glb' while the fitted object still holds key."""
	objects = scene.import_glb(path)
	mesh = next(o for o in objects if o.type == "MESH" and any(m.type == "ARMATURE" for m in o.modifiers))
	for o in objects:
		if o is not mesh:
			bpy.data.objects.remove(o, do_unlink=True)
	mesh.parent = arm
	mesh.matrix_parent_inverse.identity()
	mesh.matrix_world = arm.matrix_world
	for modifier in mesh.modifiers:
		if modifier.type == "ARMATURE":
			modifier.object = arm
	mesh.name = key + "_glb"
	return mesh


def export_sex(sex, items, args, report):
	"""Fit, write and gate every item on one sex. Fills report[sex]; returns the failures."""
	t0 = time.time()
	bpy.ops.wm.read_factory_settings(use_empty=True)
	scene.use_scratch_temp(os.path.join(SCRATCH_DIR, "tmp"))
	bpy.context.scene.render.fps = 30
	body_path = os.path.join(args.body_dir, "player_%s.glb" % sex)
	arm, meshes = scene.load_body(body_path)
	body = meshes[scene.BODY_NAME]
	out = report.setdefault(sex, {"items": {}})
	failures = []
	out["bind_frame_error_m"] = bind_frame_error(arm, body, body_path)
	if out["bind_frame_error_m"] > BIND_FRAME_TOLERANCE_M:
		failures.append("%s: the imported body does not map onto the glb (%.2e m)" % (sex, out["bind_frame_error_m"]))
	clips = [a["name"] for a in glb.read_glb(body_path)[0]["animations"]]
	fist = scene.doll_fingers(arm)
	sides = {HAND_FIT[e["fit"]] for e in items.values() if e["fit"] in HAND_FIT}
	out["finger_channels_removed"] = scene.strip_fingers(sides)
	contexts = fit.body_context(arm, body, meshes, fist, sides)
	contexts.pose()
	grip_points, curls, reaches = {}, {}, {}
	for key, entry in items.items():
		if entry["fit"] not in HAND_FIT:
			continue
		side = HAND_FIT[entry["fit"]]
		probe = fit.import_obj(fit.source_path(ROOT, entry["mesh"]), key + "_probe")
		gate.repair(probe)
		V_probe, radius, _info = grip.prep_handle(shape.get_V(probe), centre_short_grip=side == "Right")
		# the blade's reach past the grip centre (the longer end of the item axis)
		reaches[key] = float(max(V_probe[:, 2].max(), -V_probe[:, 2].min()))
		bpy.data.objects.remove(probe, do_unlink=True)
		quaternions, curl, grip_report, point = grip.adapt_grip(arm, body, fist, side, radius)
		fist.update(quaternions)
		grip_points[side] = point
		curls[key] = {side: curl}
		out.setdefault("grip", {})[key] = grip_report
		log("%s %s grip %s" % (sex, key, grip_report))
	blades = {}
	for key, entry in items.items():
		hang = entry.get("idle_blade")
		if entry["fit"] in HAND_FIT and hang:
			side = HAND_FIT[entry["fit"]]
			blades[key], search = fit.blade_direction_local(arm, side, hang, grip_points[side], reaches[key],
				PX_PER_METRE[sex], clips)
			out.setdefault("blade_bake", {})[key] = dict(search, direction_hand=numpy.round(blades[key], 4).tolist())
			log("%s %s idle blade bake: %s" % (sex, key, search))
	contexts.cache.clear()
	ctx = contexts.pose()
	face_centroids, face_ids = body_face_zones(body_path)
	fitted = {}
	for key, entry in items.items():
		t_item = time.time()
		info = {"source": entry["mesh"]}
		obj = fit.import_obj(fit.source_path(ROOT, entry["mesh"]), key)
		info["repair"] = gate.repair(obj)
		fit.store_source(obj)
		if entry["fit"] in HAND_FIT:
			used = ctx
			V, W, fit_info = fit.fit_hand(obj, arm, used, HAND_FIT[entry["fit"]], grip_points, blades.get(key),
				entry.get("width_scale", 1.0))
		else:
			degrees, scores = fit.sleeve_angle(obj, arm, body, contexts, entry["sleeves"]) if entry.get("sleeves") else (scene.FIT_ARM_DOWN_DEG, None)
			used = contexts.pose(degrees)
			V, W, fit_info = fit.fit_wrap(obj, arm, used)
			webbing = fit_info.get("webbing", {})
			if webbing.get("webs") or webbing.get("slivers"):
				log("%s %s webbing cut: %d web faces, loose pieces removed %s" % (sex, key, webbing["webs"], webbing["slivers"]))
			# each filled loop as [edges, perimeter mm]: a cuff, neck or hem ring would show here at once
			log("%s %s pinholes filled: %s; front split at %d heights, panel faces %d" % (sex, key,
				fit_info["pinholes_filled"], fit_info["front_split_levels"], fit_info["split_panel_faces"]))
			# beside the source in the report, so a split found in a closed robe stands out
			info["front_split_levels"] = fit_info["front_split_levels"]
			fit_info["fit_arm_deg"] = degrees
			fit_info["sleeve_fit_scores"] = scores
			if entry.get("sleeves"):
				info["sleeves"] = fit.sleeve_report(used, body, arm, V, scene.polygons(obj), entry["sleeves"])
		# the fitted shape (conformed, or thinned and widened in the hand) against each face's source shape
		info["stretch"] = gate.stretch(fit.source_positions(obj), V, scene.polygons(obj))
		info["fit"] = fit_info
		fit.finish(obj, arm, V, W, used)
		contexts.pose()
		held = entry["fit"] in HAND_FIT
		if not held:
			# faces the conform crushed flat draw nothing: removed before the write
			info["repair_after_fit"] = gate.repair(obj, orient=False)
		zone_of = (lambda c: numpy.zeros(len(c), dtype=numpy.uint8)) if held else \
			(lambda c: zones.nearest_face_zones(c, face_centroids, face_ids))
		image = writer.find_image(obj)
		tile = entry.get("tile_texture")
		if tile and image:
			# a repeating texture on fresh UVs (the conform stretched the source UVs; see fit.project_box_uvs)
			info["uv"] = fit.project_box_uvs(obj, tile["tile_m"])
			jpeg, texture = writer.tile_texture_jpeg(image, os.path.join(SCRATCH_DIR, "tmp"), "%s_%s" % (key, sex), tile["patch_px"])
		else:
			jpeg, texture = writer.texture_jpeg(image, os.path.join(SCRATCH_DIR, "tmp"), "%s_%s" % (key, sex)) if image else (None, None)
		arrays = writer.mesh_arrays(obj, arm, glb.skin_joint_names(glb.read_glb(body_path)[0]), zone_of)
		out_path = os.path.join(args.out_dir, "models", "items", "%s_%s.glb" % (key, sex))
		info["glb"] = writer.write_item(body_path, out_path, key, arrays, jpeg, entry["roughness"])
		info["texture"] = texture
		info["skeleton"] = writer.check_skeleton(out_path, body_path)
		info["zones"] = zones.zone_names(arrays["zones"])
		info["worst_dropped_weight"] = round(arrays["worst_dropped_weight"], 4)
		info["integrity"] = gate.integrity(obj, arrays["weights"])
		info["integrity"]["seam_weight_difference"] = round(gate.seam_weight_difference(arrays["positions"], arrays["joints"],
			arrays["weights"]), 6)
		scene.set_rest(arm)
		skin_parts = [(scene.evaluated(o)[0], scene.evaluated(o)[2]) for n, o in meshes.items()
			if n == scene.BODY_NAME or n.startswith(scene.UNDERWEAR_PREFIX)]
		if not held:
			info["standoff"] = gate.standoff(shape.get_V(obj), skin_parts)
		again = reimport_item(out_path, arm, key)
		rest_fit = scene.to_gltf(arm, scene.evaluated(obj)[0])
		rest_glb = scene.to_gltf(arm, scene.evaluated(again)[0])
		info["reimport_vertices"] = len(again.data.vertices)
		info["reimport_max_error_m"] = float(numpy.abs(rest_glb - arrays["positions"]).max()) if len(rest_glb) == len(arrays["positions"]) else None
		bpy.data.objects.remove(obj, do_unlink=True)
		again.name = key
		fitted[key] = again
		info["seconds"] = round(time.time() - t_item, 1)
		out["items"][key] = info
		log("%s %s fitted: %s tris, zones %s, %.1f s" % (sex, key, info["glb"]["tris"], info["zones"], info["seconds"]))
		failures += item_failures(sex, key, entry, info)
	contexts.pose()
	local = {side: grip.hand_local(arm, side, grip_points) for side in grip_points}
	rigs = {}
	for key, entry in items.items():
		if HOLD_LAYER_IN_CLIENT and entry.get("hold") and entry["fit"] in HAND_FIT:
			rigs[key] = grip.build_hold_rig(arm, entry["hold"], local)
	failures += gate_sex(sex, items, arm, meshes, fist, sides, rigs, clips, fitted, out)
	failures += underwear_names_check(sex, items, body_path, out)
	out["curl"] = curls
	if args.preview:
		from item_fit import preview
		# the preview's tiles are stand and walk: the locomotion covers
		covers = {k: {"game": [zones.ZONE_ID[z] for z in out["items"][k].get("covers", {}).get(gate.COVER_GROUP_LOCOMOTION, [])]}
			for k in items}
		rig = next(iter(rigs.values()), {})
		hidden_pieces = {underwear_piece(n) for k in items for n in out["items"][k].get("hides_underwear", ())}
		out["_preview_tiles"] = preview.render_tiles(arm, meshes, fitted, covers, rig, fist, sides, PX_PER_METRE[sex],
			os.path.join(SCRATCH_DIR, "tmp", "preview_%s" % sex), hidden_pieces)
	out["seconds"] = round(time.time() - t0, 1)
	return failures


def item_failures(sex, key, entry, info):
	failures = []
	where = "%s %s" % (sex, key)
	skeleton = info["skeleton"]
	if not (skeleton["joint_names_equal"] and skeleton["inverse_binds_byte_equal"] and skeleton["joint_rest_equal"]):
		failures.append("%s: the skeleton differs from the body's %s" % (where, skeleton))
	if skeleton["animations"]:
		failures.append("%s: carries clips" % where)
	check = info["integrity"]
	if check["max_influences"] > writer.MAX_INFLUENCES:
		failures.append("%s: %d influences" % (where, check["max_influences"]))
	if check["max_weight_sum_error"] > gate.WEIGHT_SUM_TOLERANCE:
		failures.append("%s: weights off normal by %.2e" % (where, check["max_weight_sum_error"]))
	if check["degenerate_faces"] or check["non_manifold_edges"]:
		failures.append("%s: %d degenerate faces, %d non-manifold edges after repair" % (where, check["degenerate_faces"], check["non_manifold_edges"]))
	if check.get("seam_weight_difference", 0.0) > gate.SEAM_WEIGHT_TOLERANCE:
		failures.append("%s: copies of one vertex at a seam differ in weight by %.2e" % (where, check["seam_weight_difference"]))
	if check["flipped_edges"]:
		# inconsistent winding averages the normals across the edge wrong (the review's hard rule)
		failures.append("%s: %d edges with inconsistent winding" % (where, check["flipped_edges"]))
	if info["reimport_max_error_m"] is None or info["reimport_max_error_m"] > REIMPORT_TOLERANCE_M:
		failures.append("%s: the re-imported glb differs from the fit (%s)" % (where, info["reimport_max_error_m"]))
	if "sleeves" in info and not info["sleeves"]["pass"]:
		failures.append("%s: sleeves cover %s (need >= %.0f%%)" % (where, info["sleeves"], fit.SLEEVE_MIN_COVER * 100))
	return failures


def layers_for(keys, items, fitted, base, covers):
	"""base (the body and its underwear as worn with keys, see gate_sex) plus each item of keys as a layer."""
	out = list(base)
	for key in keys:
		entry = items[key]
		held = entry["fit"] in HAND_FIT
		c = covers.get(key, {})
		out.append(gate.layer(fitted[key], rank_number(entry["rank"]), entry["kind"], held, c.get("game", ()), c.get("doll", ())))
	return out


def underwear_names_check(sex, items, body_path, out):
	"""Every hides_underwear name is an underwear mesh the body glb itself carries (live test 2026-11-11: the client
	matched the bare piece names against its meshes and found none). Returns the failures."""
	document = glb.read_glb(body_path)[0]
	real = {m.get("name", "") for m in document.get("meshes", [])}
	real = {n for n in real if n.startswith(scene.UNDERWEAR_PREFIX + "_")}
	failures = []
	for key in items:
		for name in out["items"].get(key, {}).get("hides_underwear", ()):
			if name not in real:
				failures.append("%s %s hides_underwear %r is not an underwear mesh in %s (it has %s)" % (sex, key, name,
					os.path.basename(body_path), sorted(real)))
	out["underwear_meshes"] = sorted(real)
	return failures


def underwear_piece(mesh_name):
	"""underwear_bottom -> bottom (export_player_glb UNDERWEAR_PIECES; body_under_bottom is the skin under it)."""
	return mesh_name[len(scene.UNDERWEAR_PREFIX) + 1:]


def combinations(items):
	"""Each item alone (with the underwear), then every item together."""
	keys = list(items)
	out = [(k,) for k in keys]
	if len(keys) > 1:
		out.append(tuple(keys))
	return out


def hidden_pieces_for(arm, body_meshes, fist, sides, clips, item_layer, body_layer, under_layers, skin_under):
	"""The underwear pieces item_layer hides (gate.underwear_hidden), each judged with only the pieces still shown as
	occluders and the skin under the hidden ones in their place (the review: a piece hidden can hide nothing), redone in
	sorted order until the set stops changing. Returns (sorted pieces, detail per piece)."""
	pieces = sorted(under_layers)
	hidden, judged, detail = set(), {}, {}
	converged = False
	for _round in range(len(pieces) + 1):
		changed = False
		for piece in pieces:
			others_hidden = frozenset(hidden - {piece})
			if (piece, others_hidden) not in judged:
				occluders = [body_layer] + [under_layers[p] for p in pieces if p != piece and p not in others_hidden]
				occluders += [skin_under[p] for p in sorted(others_hidden) if p in skin_under]
				judged[(piece, others_hidden)] = gate.underwear_hidden(arm, body_meshes, fist, sides, {}, clips,
					under_layers[piece], item_layer, occluders)
			is_hidden, detail[piece] = judged[(piece, others_hidden)]
			if is_hidden != (piece in hidden):
				hidden ^= {piece}
				changed = True
		if not changed:
			converged = True
			break
	detail["converged"] = converged
	return sorted(hidden), detail


def gate_sex(sex, items, arm, meshes, fist, sides, rigs, clips, fitted, out):
	failures = []
	body_layer = gate.layer(meshes[scene.BODY_NAME], 0, gate.BODY_KIND)
	# underwear pieces by the body glb's own piece name (underwear_<piece>; the skin under it is body_under_<piece>)
	under_layers = {underwear_piece(n): gate.layer(o, rank_number(UNDERWEAR_RANK), gate.UNDERWEAR_KIND)
		for n, o in meshes.items() if n.startswith(scene.UNDERWEAR_PREFIX)}
	skin_under = {p: gate.layer(meshes[scene.BODY_UNDER_PREFIX + p], 0, gate.BODY_KIND) for p in under_layers
		if scene.BODY_UNDER_PREFIX + p in meshes}
	body_meshes = list(meshes.values())
	for o in meshes.values():
		if o.name.startswith(scene.BODY_UNDER_PREFIX):
			o.hide_viewport = False
	combos = combinations(items)
	covers = {}
	# hides_underwear (PM 2026-11-11): a worn item may hide whole underwear pieces; the skin under a hidden piece then
	# draws (body_under_<piece>) and is judged like the rest of the body
	hides = {}
	loco = [c for c in clips if gate.cover_group(c) == gate.COVER_GROUP_LOCOMOTION]
	for key, entry in items.items():
		if entry["fit"] in HAND_FIT:
			continue
		item_layer = gate.layer(fitted[key], rank_number(entry["rank"]), entry["kind"])
		hides[key], detail = hidden_pieces_for(arm, body_meshes, fist, sides, loco, item_layer, body_layer, under_layers,
			skin_under)
		# written by the body's own mesh names (underwear_<piece>): the client hides those meshes
		out["items"][key]["hides_underwear"] = [scene.UNDERWEAR_PREFIX + "_" + p for p in hides[key]]
		out["items"][key]["hides_underwear_detail"] = detail
		log("%s %s hides underwear %s: %s" % (sex, key, hides[key], detail))
		if not detail["converged"]:
			failures.append("%s %s: the hides_underwear judgement did not settle (pieces flip between rounds)" % (sex, key))

	def base_for(combo):
		hidden = {p for k in combo for p in hides.get(k, ())}
		shown = [l for p, l in sorted(under_layers.items()) if p not in hidden]
		return [body_layer] + shown + [skin_under[p] for p in sorted(hidden) if p in skin_under]

	for key, entry in items.items():
		if entry["fit"] in HAND_FIT:
			continue
		game = {g: None for g in gate.COVER_GROUP_NAMES}
		doll, failed = None, {}
		for combo in combos:
			if key not in combo:
				continue
			rig = next((rigs[k] for k in combo if k in rigs), {})
			for r in rigs.values():
				grip.set_rig(r, "off")
			item_layer = gate.layer(fitted[key], rank_number(entry["rank"]), entry["kind"])
			t = time.time()
			why = {}
			for group in gate.COVER_GROUP_NAMES:
				group_clips = [c for c in clips if c != scene.DOLL_CLIP and gate.cover_group(c) == group]
				g, why[group] = gate.covers_pass(arm, body_meshes, fist, sides, rig, group_clips,
					base_for(combo), item_layer, False)
				game[group] = set(g) if game[group] is None else game[group] & set(g)
			d, why_doll = gate.covers_pass(arm, body_meshes, fist, sides, rig, [scene.DOLL_CLIP],
				base_for(combo), item_layer, True)
			doll = set(d) if doll is None else doll & set(d)
			failed["+".join(combo)] = {"game": why, "doll": why_doll}
			log("%s %s covers with %s: game %s doll %s (%.0f s)" % (sex, key, "+".join(combo),
				{g: zones.zone_names(z) for g, z in game.items()}, zones.zone_names(d), time.time() - t))
		# the doll plays one clip (the doll pose): its covers hold for every group
		covers[key] = {"game": {g: sorted(z) for g, z in game.items()}, "doll": {g: sorted(doll) for g in gate.COVER_GROUP_NAMES}}
		out["items"][key]["covers"] = {g: zones.zone_names(z) for g, z in covers[key]["game"].items()}
		out["items"][key]["covers_doll"] = {g: zones.zone_names(z) for g, z in covers[key]["doll"].items()}
		out["items"][key]["covers_failed"] = failed
	out["clip_check"] = {}
	for combo in combos:
		rig = next((rigs[k] for k in combo if k in rigs), {})
		for r in rigs.values():
			grip.set_rig(r, "off")
		layers = layers_for(combo, items, fitted, base_for(combo), covers)
		name = "+".join(combo)
		t = time.time()
		result = gate.clip_check(arm, body_meshes, fist, sides, rig, clips, layers, body_layer)
		result["seconds"] = round(time.time() - t, 1)
		out["clip_check"][name] = result
		log("%s clip check %s: %s, hard-zero pokes %d, soft inside %s (%.0f s)" % (
			sex, name, result["totals"], result["hard_zero_pokes"], result["soft_inside_body"], result["seconds"]))
		if result["hard_zero_pokes"]:
			failures.append("%s %s: %d visible pokes in stand / walk / run at the game camera" % (sex, name, result["hard_zero_pokes"]))
		# not gating (PM 2026-11-11): during a crossfade between groups the client hides only what both groups hide
		# (the AND of the masks); the locomotion clips judged under that mask
		crossfade = {k: {"game": {g: sorted(set(c["game"][gate.COVER_GROUP_LOCOMOTION]) & set(c["game"][gate.COVER_GROUP_OTHER]))
			for g in gate.COVER_GROUP_NAMES}, "doll": c["doll"]} for k, c in covers.items()}
		layers = layers_for(combo, items, fitted, base_for(combo), crossfade)
		check = gate.clip_check(arm, body_meshes, fist, sides, rig, list(gate.HARD_ZERO_CLIPS), layers, body_layer)
		out.setdefault("clip_check_crossfade", {})[name] = {"hard_zero_pokes": check["hard_zero_pokes"],
			"hard_zero_poke_depths": check["hard_zero_poke_depths"],
			"poke_zones": {c: v["poke_zones"] for c, v in check["clips"].items() if v["poke"]}}
		log("%s clip check %s under the crossfade AND of the cover groups (not gating): hard-zero pokes %d" % (
			sex, name, check["hard_zero_pokes"]))
	for key, entry in items.items():
		if entry["fit"] not in HAND_FIT:
			continue
		rig = rigs.get(key, {})
		for r in rigs.values():
			grip.set_rig(r, "off")
		check = gate.blade_check(arm, body_meshes, fist, sides, rig, clips, fitted[key], scene.BONE + HAND_FIT[entry["fit"]] + "Hand")
		out["items"][key]["blade"] = check
		log("%s %s blade: %s" % (sex, key, {c: v for c, v in check["clips"].items() if c in gate.HARD_ZERO_CLIPS}))
		if check["failures"]:
			failures.append("%s %s: the idle blade is level or end-on to a camera in %d frames (clip, frame, deg below "
				"horizontal, share toward, share away): %s" % (sex, key, check["failed_frames"], check["failures"]))
	everything = combos[-1]
	rig = next((rigs[k] for k in everything if k in rigs), {})
	for r in rigs.values():
		grip.set_rig(r, "off")
	layers = layers_for(everything, items, fitted, base_for(everything), covers)
	out["cell_extent"] = gate.cell_extent(arm, body_meshes, fist, sides, rig, clips, layers, body_layer, PX_PER_METRE[sex])
	if out["cell_extent"]["item_views_outside"]:
		failures.append("%s: worn items leave the %dx%d cell in %d (layer, frame, direction) views (worst %.1f px: %s)" % (
			sex, gate.CELL_WIDTH, gate.CELL_HEIGHT, out["cell_extent"]["item_views_outside"], out["cell_extent"]["worst_overhang_px"],
			out["cell_extent"]["where"][:3]))
	for r in rigs.values():
		grip.set_rig(r, "off")
	return failures


def ratchet_counts(report):
	"""The counts the ratchet holds, per sex: integrity (bar the hard rules), stretch, standoff, clip offences."""
	counts = {}
	for sex in SEXES:
		if sex not in report:
			continue
		entry = {}
		for key, info in report[sex]["items"].items():
			integrity = info["integrity"]
			entry[key] = {k: integrity[k] for k in ("self_intersections", "spikes", "fragments")}
			if "stretch" in info:
				entry[key]["stretch_out_of_range"] = info["stretch"]["out_of_range"]
			if "standoff" in info:
				entry[key]["standoff_inside"] = info["standoff"]["inside"]
			# folds the untangle could not open (the review: they may only fall)
			untangled = info.get("fit", {}).get("folds_untangled")
			if untangled:
				entry[key]["folds_left"] = untangled["after"]
		for name, result in report[sex].get("clip_check", {}).items():
			entry["clip:" + name] = dict(result["totals"], soft_inside=result["soft_inside_body"]["vertex_frames"])
		counts[sex] = entry
	return counts


def apply_ratchet(report, baseline_path, args, subset, failures):
	"""The ratchet: a count above its baseline fails. The baseline is (re)written only by a full run, and only with
	--rebaseline or when nothing failed and none exists; a full passing run that lowers counts tightens it.
	Returns (report entry, failures)."""
	flat = gate.flatten(ratchet_counts(report))
	relative = os.path.relpath(baseline_path, ROOT)
	note = "export_item_glb.py ratchet: a later run fails when any count rises"
	if args.quick or subset:
		return {"skipped": "--quick" if args.quick else "subset run (--items / --sex)"}, []
	if args.rebaseline:
		write_json(baseline_path, {"note": note, "counts": flat})
		return {"baseline_written": relative, "keys": len(flat), "why": "--rebaseline"}, []
	if not os.path.exists(baseline_path):
		if failures:
			return {"not_written": "the gate failed; a baseline is written by a passing run or --rebaseline"}, []
		write_json(baseline_path, {"note": note, "counts": flat})
		return {"baseline_written": relative, "keys": len(flat)}, []
	with open(baseline_path, encoding="utf-8") as stream:
		baseline = json.load(stream)["counts"]
	rises, new = gate.ratchet(flat, baseline)
	improved = {k: [baseline[k], v] for k, v in flat.items() if k in baseline and v < baseline[k]}
	entry = {"baseline": relative, "rises": rises, "new_keys": new, "improved": improved}
	if improved and not rises and not failures:
		write_json(baseline_path, {"note": note, "counts": {k: min(v, baseline.get(k, v)) for k, v in flat.items()}})
		entry["tightened"] = True
	elif improved:
		entry["improved_note"] = "counts improved; a passing run (or --rebaseline) locks them in"
	return entry, ["ratchet: " + r for r in rises]


def ordered_zones(names):
	"""Zone names in table order, so the JSON reads head to foot."""
	wanted = set(names)
	return [z for z in zones.ZONES if z in wanted]


def write_models_json(items, report, out_dir, failures):
	"""data/item_models.json in the plan's shape (decision 1); covers are written per sex and cover group
	({sex: {group: [zones]}}, the groups' clips in "cover_groups"); "gate" marks whether this export passed (the client
	ignores it)."""
	rows = {}
	clips = report.get("_clips", [])

	def grouped(found):
		groups = gate.by_group(found or ())
		return {g: ordered_zones(groups[g]) for g in gate.COVER_GROUP_NAMES}

	for key, entry in items.items():
		per_sex = [report[s]["items"][key] for s in SEXES if s in report]
		covers = {s: grouped(report[s]["items"][key].get("covers")) for s in SEXES if s in report}
		covers_doll = {s: grouped(report[s]["items"][key].get("covers_doll")) for s in SEXES if s in report}
		row = {
			"display_ids": entry["display_ids"],
			"slot": entry["slot"],
			"rank": entry["rank"],
			"kind": entry["kind"],
			"glb": {s: "models/items/%s_%s.glb" % (key, s) for s in SEXES},
			"covers": covers,
			"covers_doll": covers_doll,
			# whole underwear pieces (the body glb's underwear_<piece>) not drawn while this item is worn
			"hides_underwear": {s: list(report[s]["items"][key].get("hides_underwear", [])) for s in SEXES if s in report},
			"hold": entry.get("hold"),
			"tint_materials": [writer.TINT_MATERIAL],
			"tris": max(i["glb"]["tris"] for i in per_sex),
		}
		side = HAND_FIT.get(entry["fit"])
		if side:
			# the male fit's curl: both sexes' fists differ by a few hundredths (the report lists both)
			curl = report[SEXES[0] if SEXES[0] in report else SEXES[1]]["curl"][key][side]
			row["curl"] = {side.lower(): [round(curl[f], 3) for f in grip.FINGER_ORDER]}
		rows[key] = row
	document = {
		"version": MODELS_VERSION,
		"zones": list(zones.ZONES),
		"bands": BANDS,
		"rank_order": RANK_ORDER,
		"fingers": FINGER_NAMES,
		"hold_classes": grip.hold_class_rows(clips),
		# group -> clip names; "*" takes every clip no other group lists (the doll pose, the bind pose, future clips)
		"cover_groups": {
			gate.COVER_GROUP_LOCOMOTION: list(gate.COVER_GROUPS[gate.COVER_GROUP_LOCOMOTION]),
			gate.COVER_GROUP_OTHER: gate.COVER_GROUP_REST,
		},
		"items": rows,
		"gate": {"passed": not failures, "failures": failures},
	}
	path = os.path.join(out_dir, "data", "item_models.json")
	os.makedirs(os.path.dirname(path), exist_ok=True)
	write_json(path, document)
	return path


def write_json(path, document):
	"""Authored JSON: tab indentation, no empty lines, LF endings (project rule)."""
	text = json.dumps(document, indent="\t")
	with open(path, "w", encoding="utf-8", newline="\n") as stream:
		stream.write(text + "\n")


def main():
	global SCRATCH_DIR
	args = parse_args()
	subset = args.items is not None or set(args.sex) != set(SEXES)
	if (args.quick or subset) and args.out_dir is None:
		# a smoke or subset run would leave the deliverables half-replaced (one item or one sex newer than the json)
		raise SystemExit("export_item_glb: --quick / --items / --sex need an explicit --out-dir (they must not overwrite %s)" % OUT_DIR)
	if args.rebaseline and (subset or args.quick):
		raise SystemExit("export_item_glb: --rebaseline needs a full run (every item, both sexes, no --quick)")
	SCRATCH_DIR = os.path.abspath(args.scratch)
	args.body_dir = os.path.abspath(args.body_dir)
	args.out_dir = os.path.abspath(args.out_dir or OUT_DIR)
	os.makedirs(os.path.join(args.out_dir, "models", "items"), exist_ok=True)
	os.makedirs(os.path.join(SCRATCH_DIR, "tmp"), exist_ok=True)
	items = load_sources(args.items)
	if args.quick:
		gate.SAMPLES_PER_CLIP = QUICK_SAMPLES_PER_CLIP
	report = {"items": {k: dict(e) for k, e in items.items()}}
	report["_clips"] = [a["name"] for a in glb.read_glb(os.path.join(args.body_dir, "player_%s.glb" % args.sex[0]))[0]["animations"]]
	failures = []
	for sex in args.sex:
		failures += export_sex(sex, items, args, report)
	baseline_path = os.path.join(args.out_dir, BASELINE_NAME)
	report["ratchet"], ratchet_failures = apply_ratchet(report, baseline_path, args, subset, failures)
	failures += ratchet_failures
	models_path = write_models_json(items, report, args.out_dir, failures)
	if args.preview:
		from item_fit import preview
		rows = [report[s].pop("_preview_tiles") for s in args.sex]
		preview.compose(rows, os.path.join(args.out_dir, PREVIEW_NAME))
		report["preview"] = {"file": PREVIEW_NAME, "rows": list(args.sex), "columns": ["%s %s %s" % v for v in preview.VIEWS]}
	report["failures"] = failures
	report["item_models"] = os.path.relpath(models_path, ROOT)
	write_json(os.path.join(args.out_dir, "gate_report.json"), report)
	log("failures: %s" % ("; ".join(failures) if failures else "none"))
	if failures:
		# a failing full run still writes its outputs (the PM integrates or rejects them), so say so loudly
		banner = "=" * 78
		log(banner)
		log("GATE FAILED (%d failures): the outputs in %s were written anyway, item_models.json gate.passed = false"
			% (len(failures), args.out_dir))
		log(banner)
		sys.exit(1)


if __name__ == "__main__":
	try:
		main()
	except SystemExit:
		raise
	except Exception:
		# Blender exits 0 after an uncaught script error; a crashed export must fail its caller
		traceback.print_exc()
		sys.exit(1)
