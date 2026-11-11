"""Export one player .glb per sex from the Mixamo FBX rig and clips plus the Tripo underwear (Blender 5.2, headless).

Body decimated to ~8k tris with a neutral 'skin' material; underwear pieces fitted onto the bind-pose body,
skinned from it, textured with a desaturated off-white basecolor. Body faces under a garment become their own
mesh, body_under_<slot>, for the renderer to hide while that slot is worn. Every mesh has <= 4 normalised influences on
the one 65-bone skin; every clip is a named animation (the FBX file stem) with horizontal root travel removed.
Re-imports the result, checks it, and writes player_<sex>.json plus small preview PNGs next to the .glb.

usage: blender -b --factory-startup -P src/tools/scripts/blender/export_player_glb.py -- --sex male
       [--compare-body <previous player_<sex>.glb>] [--out-dir <dir>] [--no-doll-key]
The doll pose's corrective shape key (working/player_renders/doll_pose/<sex>_doll_groin.npz) rides along as the
morph target doll_groin, weight 0, on every mesh it moves.
"""

import argparse
import json
import os
import struct
import sys
import tempfile

import bmesh
import bpy
import numpy
from mathutils import Vector, geometry, kdtree
from mathutils.bvhtree import BVHTree

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", "..", ".."))
SOURCE_DIR = os.path.join(ROOT, "working", "player_renders", "maximo_models")
UNDERWEAR_DIR = os.path.join(ROOT, "working", "player_renders", "underwear_meshes")
OUT_DIR = os.path.join(ROOT, "working", "player_renders", "glb")
FITTED_DIR = os.path.join(OUT_DIR, "fitted")
SCRATCH_DIR = os.path.join(ROOT, ".claude", "scratch", "blender", "export_glb")

# The rig file; a sex without one takes its mesh from the first clip (Mixamo clips carry the skin too).
BASE_STEM = "base"
CLIP_STEMS = [
	"stand_peace", "stand_combat", "walking_peace", "walking_combat", "running",
	"attack_melee", "attack_bow", "attack_bowing_peace", "spell_cast_windup", "being_hit", "dying",
	"doll_pose",
]
# One keyed pose for the character-menu doll (user 2026-11-10: "a static pose, no animation"): it has no travel to
# strip and fewer than two keys, so it skips strip_root_travel.
STATIC_STEMS = {"doll_pose"}
# Corrective shape key for the doll pose's groin (user 2026-11-10): exported as a glTF morph target of this name, weight 0;
# the client sets it to 1 in the character menu only. Source: rest-space deltas on the full-resolution body, authored
# with the doll pose and resampled here onto the decimated body; each garment's key is solved in the doll pose
# (solve_cloth_doll_key).
DOLL_KEY_NAME = "doll_groin"
DOLL_KEY_DIR = os.path.join(ROOT, "working", "player_renders", "doll_pose")
# Deltas shorter than this (m) count as zero: a sampled key that is all zero on a mesh is not exported there.
DOLL_KEY_ZERO_M = 1e-6
# A decimated vertex further than this (m) from the full-resolution surface means the npz belongs to another mesh.
DOLL_KEY_MAX_SURFACE_GAP_M = 0.03
# The rest delta is A^-1 * offset with A = the vertex's weighted doll-pose bone rotations. A vertex whose bone-listed
# weight total is below this, or whose A is near-singular (condition number above the cap), gets no delta (counted).
DOLL_KEY_MIN_WEIGHT_TOTAL = 0.01
DOLL_KEY_MAX_CONDITION = 1e6
# Clip -> replacement FBX stem, used for a sex only when that file exists; the clip keeps its own name in the .glb.
# Empty: the running2 jog was tried and reverted (user 2026-11-10: "it feels... stiff"); distance-based timing now
# plays the original run at its stride speed.
CLIP_FILE_OVERRIDES = {}
# Locomotion: the game moves the entity, so these always lose horizontal travel.
LOCOMOTION_STEMS = {"walking_peace", "walking_combat", "running"}
# Coordinator ruling 2026-11-10: the corpse stays on its tile, so these hold the hips' horizontal start
# position on every frame (vertical drop and rotation kept).
PINNED_STEMS = {"dying"}
# Any other clip whose hips END this far (m) from where they started counts as translating.
TRAVEL_THRESHOLD_M = 0.05
ROOT_BONE = "mixamorig:Hips"
FOOT_BONE = "mixamorig:LeftFoot"
TOE_BONE = "mixamorig:LeftToeBase"

# Measured: the Mixamo FBX stores metres but declares centimetres, so Blender imports a 1.76 cm figure.
FBX_UNIT_FIX = 100.0
TARGET_TRIS = 8000
# Accept the decimate when within this fraction of the target; otherwise retry once with a corrected ratio.
TRIS_TOLERANCE = 0.05
MAX_INFLUENCES = 4
# Weights below this are noise left by decimate interpolation; dropping them keeps the 4 slots meaningful.
WEIGHT_EPSILON = 0.0001
# A neutral light grey: runtime tints multiply it, so it must sit near white without clipping.
SKIN_COLOR = (0.8, 0.8, 0.8, 1.0)
SKIN_ROUGHNESS = 0.8
SKIN_MATERIAL = "skin"
BODY_NAME = "body"

# Underwear. Pieces per sex, top to bottom; a female mesh splits into these by loose part, highest first.
UNDERWEAR_PIECES = {"male": ["underwear_bottom"], "female": ["underwear_top", "underwear_bottom"]}
CLOTH_ROUGHNESS = 0.9
# Bones whose skin the garments sit on; arms and hands are excluded so an A-pose hand never steals a fit.
TORSO_BONES = {"Hips", "Spine", "Spine1", "Spine2", "LeftUpLeg", "RightUpLeg"}
# The 1999 doll's briefs: waistband a little above the hips joint, gusset just under the crotch.
WAISTBAND_ABOVE_HIPS_M = 0.02
GUSSET_BELOW_CROTCH_M = 0.005
# Crotch = lowest body vertex this close to the centre line, between these heights.
CROTCH_HALF_WIDTH_M = 0.01
CROTCH_SEARCH_Z = (0.6, 1.0)
# The bust apex is the front-most torso point between these heights; the bandeau centres on it.
BUST_SEARCH_Z = (1.1, 1.45)
# The bandeau covers the bust only: this far above and below the apex.
BANDEAU_ABOVE_APEX_M = 0.06
BANDEAU_BELOW_APEX_M = 0.07
# The box fit lands a touch outside the body so the wrap mostly pulls inward.
FIT_MARGIN = 1.04
# Wrap: every garment vertex ends WRAP_OFFSET_M off the skin plus a share of its fitted gap (soft folds). The user wants
# the underwear to "almost cling to the body only slightly adding thickness" (2026-11-10): a thin offset, and only a
# small share of the Tripo folds (waistband roll, inner/outer shell) kept so the edges still read. Was 0.004 / 0.35;
# 0.0015 let cloth chords sag 1.3 mm into the coarse body at convex spots (bind-pose pokes).
WRAP_OFFSET_M = 0.002
FOLD_KEEP = 0.12
FOLD_MAX_M = 0.02
# Poke-through is removed in the data, not left to the renderer's cloth depth bias (coordinator 2026-11-10):
# the hem rim stands HEM_LIFT_M further off the skin, fading to nothing HEM_LIFT_FADE_M in from the hem (an elastic
# edge), and skin under the cloth sinks SKIN_RECESS_M along its normal, fading to nothing at the hem.
HEM_LIFT_M = 0.003
HEM_LIFT_FADE_M = 0.01
SKIN_RECESS_M = 0.006
SKIN_RECESS_FADE_M = 0.006
# Hem distance: garment boundary edges sampled this densely.
HEM_SAMPLE_M = 0.002
# Face-sampling poke check: barycentric points per skin triangle (corners, edge midpoints, centre, inner points),
# so a poke between vertices counts.
POKE_FACE_SAMPLES = (
	(1.0, 0.0, 0.0), (0.0, 1.0, 0.0), (0.0, 0.0, 1.0), (0.5, 0.5, 0.0), (0.0, 0.5, 0.5), (0.5, 0.0, 0.5),
	(1.0 / 3.0, 1.0 / 3.0, 1.0 / 3.0), (0.6, 0.2, 0.2), (0.2, 0.6, 0.2), (0.2, 0.2, 0.6),
)
# Doll pose: each garment's doll_groin key re-wraps it on the posed, keyed body: the posed cloth is smoothed against
# its rest shape (corrective smooth), then every vertex sits at its bind-pose gap off the nearest skin.
DOLL_CLOTH_SMOOTH_FACTOR = 0.5
DOLL_CLOTH_SMOOTH_REPEAT = 20
# The push off the skin is itself smoothed over the cloth this many times before a final clearance pass, so pushed
# areas do not facet against the coarse body.
DOLL_CLOTH_PUSH_SMOOTH_REPEAT = 8
# A garment whose solved key moves nothing further than this (m) does not keep it.
DOLL_CLOTH_MIN_KEY_M = 0.001
# Skin wholly under a garment goes into body_under_<slot>, which the client never draws while the garment is worn
# (user 2026-11-10: "we should be hiding the vertices/faces that are covered and not possible to be seen"); a band
# of skin this wide stays drawn under every hem so no gap opens when the cloth moves.
HEM_BAND_M = 0.008
SMOOTH_FACTOR = 0.5
SMOOTH_REPEAT = 2
# Coverage and poke checks: a skin vertex is covered when the garment lies within COVER_RAY_M outward; it pokes
# through when the garment lies within POKE_RAY_M inward of it (the skin is outside the cloth).
COVER_RAY_M = 0.025
# Long enough to report a poke's true depth (the old 0.015 capped every deep poke at 15 mm).
POKE_RAY_M = 0.04
# Pokes shallower than this are depth-buffer noise, not visible skin.
POKE_VISIBLE_M = 0.001
# Crease test: look for the body's own surface from this far inside the skin (past its own faces) to just
# beyond the cloth hit.
CREASE_SKIP_M = 0.002
CREASE_SLACK_M = 0.006
RAY_START_M = 0.0001
# Body faces fully under a garment become their own mesh, body_under_<slot>, which the renderer hides while
# that slot is worn (user decision 2026-11-10; armour uses the same mechanism). Margin rule: hidden_polygons.
BODY_UNDER_PREFIX = "body_under_"
UNDER_GROUP_ATTRIBUTE = "under_group"
# The client caps a model at this many meshes.
MAX_SUBMESHES = 8
# Custom normals are stored compressed (measured worst 0.0022 per component, about 0.1 degree), so the seam and
# body comparisons allow this much per component; well under anything lighting can show.
NORMAL_TOLERANCE = 0.005
DEFORM_CHECK_CLIPS = ["stand_peace", "walking_peace", "running", "attack_melee", "dying", "doll_pose"]
DEFORM_CHECK_PHASES = (0.0, 0.25, 0.5, 0.75, 1.0)
# Texture: greyscale with its median at this level, so a runtime tint multiplies a near-white cloth.
TEXTURE_MEDIAN = 0.88
LUMA = (0.2126, 0.7152, 0.0722)
# Try the larger texture first; fall back when the glb would pass the size budget.
TEXTURE_SIZES = (1024, 512)
TEXTURE_JPEG_QUALITY = 90
LANCZOS_LOBES = 3
SIZE_BUDGET_BYTES = 3 * 1024 * 1024

PREVIEW_PX = 256
PREVIEW_SKIN_COLOR = (0.75, 0.75, 0.75, 1.0)
PREVIEW_CLOTH_COLOR = (0.9, 0.45, 0.1, 1.0)
# Ortho preview from the front-right at roughly the game's camera pitch.
PREVIEW_CAMERA_POS = Vector((2.5, -4.5, 3.0))
PREVIEW_TARGET = Vector((0.0, 0.0, 0.9))
PREVIEW_ORTHO_SCALE = 2.4
# Fit previews: front, side, back of the torso, close up.
FIT_VIEW_TARGET = Vector((0.0, 0.0, 1.05))
FIT_VIEW_DISTANCE = 5.0
FIT_VIEW_ORTHO_SCALE = 0.9
FIT_VIEWS = (("front", Vector((0.0, -1.0, 0.0))), ("side", Vector((1.0, 0.0, 0.0))), ("back", Vector((0.0, 1.0, 0.0))))
# Clips previewed after re-import, sampled at this fraction of their length.
PREVIEW_CLIPS = ["walking_peace", "attack_melee"]
PREVIEW_PHASE = 0.5
# The pinned death clip is previewed at its start, middle and end.
DYING_STEM = "dying"
DYING_PHASES = (0.0, 0.5, 1.0)
SLIDE_BONES = ["mixamorig:Hips", "mixamorig:LeftFoot", "mixamorig:RightFoot"]

GLB_MAGIC = 0x46546C67
GLB_CHUNK_JSON = 0x4E4F534A
GLB_HEADER_BYTES = 12
GLB_CHUNK_HEADER_BYTES = 8
GLTF_COMPONENT_FORMATS = {5121: ("B", 255.0), 5123: ("H", 65535.0), 5125: ("I", 4294967295.0), 5126: ("f", 1.0)}
GLTF_TYPE_WIDTH = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}
BODY_ATTRIBUTES = ("POSITION", "NORMAL", "JOINTS_0", "WEIGHTS_0")


def log(text):
	print("[export_player_glb] " + text, flush=True)


def parse_args():
	argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
	parser = argparse.ArgumentParser(prog="export_player_glb")
	parser.add_argument("--sex", required=True, choices=["male", "female"])
	parser.add_argument("--compare-body", default=None)
	# Wave 9 measurement exports (e.g. 4000 / 2000 into working/player_renders/glb_4k); defaults keep the shipped build.
	parser.add_argument("--target-tris", type=int, default=TARGET_TRIS)
	parser.add_argument("--out-dir", default=OUT_DIR)
	# Baseline export without the doll_groin morph target (comparison runs).
	parser.add_argument("--no-doll-key", action="store_true")
	return parser.parse_args(argv)


def use_scratch_temp():
	"""Keep every temp write inside the project scratch, never the system temp folder."""
	temp_dir = os.path.join(SCRATCH_DIR, "tmp")
	os.makedirs(temp_dir, exist_ok=True)
	os.environ["TEMP"] = temp_dir
	os.environ["TMP"] = temp_dir
	tempfile.tempdir = temp_dir
	bpy.context.preferences.filepaths.temporary_directory = temp_dir
	return temp_dir


def triangle_count(mesh):
	return sum(len(poly.vertices) - 2 for poly in mesh.polygons)


def max_influences(mesh):
	return max(len([g for g in vertex.groups if g.weight > 0.0]) for vertex in mesh.vertices)


def new_ids(before, collection):
	return [item for item in collection if item not in before]


def make_active(objects):
	bpy.ops.object.select_all(action="DESELECT")
	for obj in objects:
		obj.select_set(True)
	bpy.context.view_layer.objects.active = objects[0]


def delete_objects(objects):
	meshes = [obj.data for obj in objects if obj.type == "MESH"]
	armatures = [obj.data for obj in objects if obj.type == "ARMATURE"]
	for obj in objects:
		bpy.data.objects.remove(obj, do_unlink=True)
	for mesh in meshes:
		if mesh.users == 0:
			bpy.data.meshes.remove(mesh)
	for armature in armatures:
		if armature.users == 0:
			bpy.data.armatures.remove(armature)


def import_fbx(path, with_anim):
	before_objects = set(bpy.data.objects)
	before_actions = set(bpy.data.actions)
	before_materials = set(bpy.data.materials)
	bpy.ops.import_scene.fbx(filepath=path, global_scale=FBX_UNIT_FIX, use_anim=with_anim)
	for material in new_ids(before_materials, bpy.data.materials):
		bpy.data.materials.remove(material)
	return new_ids(before_objects, bpy.data.objects), new_ids(before_actions, bpy.data.actions)


def channelbag(action):
	return action.layers[0].strips[0].channelbag(action.slots[0])


def bone_world_heads(armature):
	return {bone.name: armature.matrix_world @ bone.head_local for bone in armature.data.bones}


def aim_camera(camera, position, target):
	camera.location = position
	camera.rotation_euler = (target - position).to_track_quat("-Z", "Y").to_euler()


def setup_preview_scene(color_type="SINGLE"):
	"""SINGLE for shape checks; OBJECT uses colour_for_preview so garment coverage reads."""
	scene = bpy.context.scene
	scene.render.engine = "BLENDER_WORKBENCH"
	scene.render.resolution_x = PREVIEW_PX
	scene.render.resolution_y = PREVIEW_PX
	scene.render.resolution_percentage = 100
	scene.render.film_transparent = False
	scene.display.shading.light = "STUDIO"
	scene.display.shading.color_type = color_type
	camera_data = bpy.data.cameras.new("preview_camera")
	camera_data.type = "ORTHO"
	camera_data.ortho_scale = PREVIEW_ORTHO_SCALE
	camera = bpy.data.objects.new("preview_camera", camera_data)
	scene.collection.objects.link(camera)
	aim_camera(camera, PREVIEW_CAMERA_POS, PREVIEW_TARGET)
	scene.camera = camera
	return camera


def colour_for_preview(meshes):
	"""Viewport-only object colours (never exported): grey skin, contrasting cloth, so coverage reads."""
	for obj in meshes:
		obj.color = PREVIEW_SKIN_COLOR if obj.data.name.startswith(BODY_NAME) else PREVIEW_CLOTH_COLOR


def render_png(path):
	bpy.context.scene.render.filepath = path
	bpy.ops.render.render(write_still=True)


def compose_side_by_side(paths, out_path):
	"""Join equal-size PNGs left to right into out_path, then delete the parts."""
	parts = []
	for path in paths:
		image = bpy.data.images.load(path)
		pixels = numpy.empty(len(image.pixels), dtype=numpy.float32)
		image.pixels.foreach_get(pixels)
		parts.append(pixels.reshape(image.size[1], image.size[0], 4))
		bpy.data.images.remove(image)
	joined = numpy.concatenate(parts, axis=1)
	out = bpy.data.images.new("composite", width=joined.shape[1], height=joined.shape[0], alpha=True)
	out.pixels.foreach_set(joined.ravel())
	out.filepath_raw = out_path
	out.file_format = "PNG"
	out.save()
	bpy.data.images.remove(out)
	for path in paths:
		os.remove(path)


def decimate_body(body):
	source_tris = triangle_count(body.data)
	ratio = TARGET_TRIS / source_tris
	original = body.data.copy()
	for attempt in range(2):
		if attempt > 0:
			body.data = original.copy()
		modifier = body.modifiers.new("decimate", "DECIMATE")
		modifier.decimate_type = "COLLAPSE"
		modifier.ratio = ratio
		modifier.use_symmetry = True
		modifier.symmetry_axis = "X"
		bpy.context.view_layer.objects.active = body
		bpy.ops.object.modifier_move_to_index(modifier=modifier.name, index=0)
		bpy.ops.object.modifier_apply(modifier=modifier.name)
		tris = triangle_count(body.data)
		if abs(tris - TARGET_TRIS) <= TARGET_TRIS * TRIS_TOLERANCE:
			break
		ratio *= TARGET_TRIS / tris
	return original, source_tris


def silhouette_error(original, body):
	"""(max, mean) distance in metres from the original rest-pose vertices to the decimated surface."""
	verts = [vertex.co.copy() for vertex in body.data.vertices]
	polys = [tuple(poly.vertices) for poly in body.data.polygons]
	tree = BVHTree.FromPolygons(verts, polys)
	distances = []
	for vertex in original.vertices:
		hit = tree.find_nearest(vertex.co)
		distances.append(hit[3] if hit[0] is not None else 0.0)
	return max(distances), sum(distances) / len(distances)


def bbox_dims(mesh):
	coords = numpy.array([vertex.co[:] for vertex in mesh.vertices])
	return [round(float(value), 4) for value in coords.max(axis=0) - coords.min(axis=0)]


def clean_weights(obj):
	make_active([obj])
	bpy.ops.object.vertex_group_clean(group_select_mode="ALL", limit=WEIGHT_EPSILON)
	bpy.ops.object.vertex_group_limit_total(group_select_mode="ALL", limit=MAX_INFLUENCES)
	bpy.ops.object.vertex_group_normalize_all(group_select_mode="ALL", lock_active=False)
	return max_influences(obj.data)


def load_doll_key(sex):
	"""(tree over the full-resolution rest body, its vertices, triangles, doll-pose offsets, per-bone doll-pose
	rotations), or None when the sex has no key file. Space: this script's body space after the import rotation is
	applied (Z-up, metres)."""
	path = os.path.join(DOLL_KEY_DIR, "%s_%s.npz" % (sex, DOLL_KEY_NAME))
	if not os.path.exists(path):
		return None
	with numpy.load(path) as data:
		verts = [Vector(row) for row in data["rest_verts"]]
		faces = [tuple(int(i) for i in row) for row in data["faces"]]
		offsets = [Vector(row) for row in data["posed_offsets"]]
		deform = {str(name): numpy.array(matrix)[:3, :3] for name, matrix in zip(data["bone_names"], data["bone_deform"])}
	return {"path": path, "tree": BVHTree.FromPolygons(verts, faces), "verts": verts, "faces": faces, "offsets": offsets, "deform": deform}


def add_doll_key(obj, source):
	"""Add DOLL_KEY_NAME to obj. Each vertex takes the doll-pose displacement interpolated at its nearest point on the
	source surface and turns it into a rest-space delta through its OWN skin weights (k = A^-1 * offset, A = the
	weighted doll-pose bone rotations), so the decimated body and the garments land where the authored full-resolution
	key puts the skin whatever their weights. Call after the object's last modifier_apply (a mesh with shape keys
	cannot apply modifiers). Weights in groups that are not doll-pose bones are ignored and the rest renormalised, as
	the armature modifier does; a vertex with too little bone weight or a near-singular blend gets no delta and is
	counted. Returns a stats dict (nonzero_vertices, max_delta_m, max_surface_gap_m, degenerate_vertices,
	min_bone_weight_total)."""
	world = obj.matrix_world
	to_local = world.to_3x3().inverted()
	groups = {group.index: group.name for group in obj.vertex_groups}
	if obj.data.shape_keys is None:
		obj.shape_key_add(name="Basis", from_mix=False)
	key = obj.shape_key_add(name=DOLL_KEY_NAME, from_mix=False)
	key.value = 0.0
	nonzero = 0
	largest = 0.0
	gap = 0.0
	degenerate = 0
	min_total = None
	for vertex, point in zip(obj.data.vertices, key.data):
		location, _, face, distance = source["tree"].find_nearest(world @ vertex.co)
		gap = max(gap, distance)
		a, b, c = (source["verts"][i] for i in source["faces"][face])
		oa, ob, oc = (source["offsets"][i] for i in source["faces"][face])
		if oa.length < DOLL_KEY_ZERO_M and ob.length < DOLL_KEY_ZERO_M and oc.length < DOLL_KEY_ZERO_M:
			continue
		offset = geometry.barycentric_transform(location, a, b, c, a + oa, b + ob, c + oc) - location
		blend = numpy.zeros((3, 3))
		total = 0.0
		for group in vertex.groups:
			name = groups.get(group.group)
			if name in source["deform"] and group.weight > 0.0:
				blend += group.weight * source["deform"][name]
				total += group.weight
		min_total = total if min_total is None else min(min_total, total)
		if total < DOLL_KEY_MIN_WEIGHT_TOTAL or numpy.linalg.cond(blend / total) > DOLL_KEY_MAX_CONDITION:
			degenerate += 1
			continue
		delta = Vector(numpy.linalg.solve(blend / total, numpy.array(offset)))
		if delta.length < DOLL_KEY_ZERO_M:
			continue
		point.co = vertex.co + to_local @ delta
		nonzero += 1
		largest = max(largest, delta.length)
	obj.active_shape_key_index = 0
	if degenerate:
		log("%s: %d vertices with a degenerate bone blend got no %s delta" % (obj.data.name, degenerate, DOLL_KEY_NAME))
	return {"nonzero_vertices": nonzero, "max_delta_m": round(largest, 4), "max_surface_gap_m": round(gap, 4),
		"degenerate_vertices": degenerate, "min_bone_weight_total": None if min_total is None else round(min_total, 4)}


def drop_empty_doll_key(obj):
	"""Remove the shape keys from a mesh whose doll key moves nothing (after the split, most pieces)."""
	keys = obj.data.shape_keys
	if keys is None or DOLL_KEY_NAME not in keys.key_blocks:
		return False
	basis = keys.key_blocks[0]
	block = keys.key_blocks[DOLL_KEY_NAME]
	if any((point.co - base.co).length >= DOLL_KEY_ZERO_M for point, base in zip(block.data, basis.data)):
		return False
	obj.shape_key_clear()
	return True


def apply_skin_material(body):
	material = bpy.data.materials.new(SKIN_MATERIAL)
	bsdf = material.node_tree.nodes.get("Principled BSDF")
	bsdf.inputs["Base Color"].default_value = SKIN_COLOR
	bsdf.inputs["Roughness"].default_value = SKIN_ROUGHNESS
	material.diffuse_color = SKIN_COLOR
	body.data.materials.clear()
	body.data.materials.append(material)
	for poly in body.data.polygons:
		poly.material_index = 0


def strip_root_travel(action, stem, rest_rotation):
	"""Remove the hips' net horizontal travel: pinned clips hold the start XY, others lose it as a linear ramp
	(keeps bob, sway and lunges). Returns the net metres removed."""
	bag = channelbag(action)
	for fcurve in list(bag.fcurves):
		if not fcurve.data_path.startswith("pose.bones"):
			bag.fcurves.remove(fcurve)
	if stem in STATIC_STEMS:
		return 0.0
	path = 'pose.bones["%s"].location' % ROOT_BONE
	curves = [bag.fcurves.find(path, index=axis) for axis in range(3)]
	if any(curve is None for curve in curves):
		return 0.0
	key_count = len(curves[0].keyframe_points)
	if any(len(curve.keyframe_points) != key_count for curve in curves) or key_count < 2:
		raise RuntimeError("%s: hips location keys are not aligned" % stem)
	inverse = rest_rotation.inverted()
	offsets = [rest_rotation @ Vector([curve.keyframe_points[i].co[1] for curve in curves]) for i in range(key_count)]
	travel = offsets[-1] - offsets[0]
	travel.z = 0.0
	pinned = stem in PINNED_STEMS
	if not pinned and stem not in LOCOMOTION_STEMS and travel.length < TRAVEL_THRESHOLD_M:
		return 0.0
	first_frame = curves[0].keyframe_points[0].co[0]
	span = curves[0].keyframe_points[-1].co[0] - first_frame
	for i in range(key_count):
		if pinned:
			target = Vector((offsets[0].x, offsets[0].y, offsets[i].z))
		else:
			phase = (curves[0].keyframe_points[i].co[0] - first_frame) / span
			target = offsets[i] - travel * phase
		local = inverse @ target
		for axis, curve in enumerate(curves):
			point = curve.keyframe_points[i]
			delta = local[axis] - point.co[1]
			point.co[1] = local[axis]
			point.handle_left[1] += delta
			point.handle_right[1] += delta
	for curve in curves:
		curve.update()
	return travel.length


# ---- underwear ----

def torso_vertex_mask(body):
	names = {group.index: group.name.split(":")[-1] for group in body.vertex_groups}
	mask = []
	for vertex in body.data.vertices:
		dominant = max(vertex.groups, key=lambda g: g.weight) if vertex.groups else None
		mask.append(dominant is not None and names[dominant.group] in TORSO_BONES)
	return mask


def band_extents(body, mask, z_low, z_high):
	"""(min_x, max_x, min_y, max_y) of the torso skin between two heights."""
	coords = [v.co for v, keep in zip(body.data.vertices, mask) if keep and z_low <= v.co.z <= z_high]
	return (min(c.x for c in coords), max(c.x for c in coords), min(c.y for c in coords), max(c.y for c in coords))


def piece_band(piece, body, armature, mask):
	"""(z_low, z_high) the piece must cover on this body, from the 1999 doll's coverage."""
	coords = [v.co for v, keep in zip(body.data.vertices, mask) if keep]
	if piece == "underwear_top":
		chest = [c for c in coords if BUST_SEARCH_Z[0] <= c.z <= BUST_SEARCH_Z[1]]
		apex = min(chest, key=lambda c: c.y).z
		return apex - BANDEAU_BELOW_APEX_M, apex + BANDEAU_ABOVE_APEX_M
	crotch = min(c.z for c in coords if abs(c.x) < CROTCH_HALF_WIDTH_M and CROTCH_SEARCH_Z[0] < c.z < CROTCH_SEARCH_Z[1])
	hips = (armature.matrix_world @ armature.data.bones[ROOT_BONE].head_local).z
	return crotch - GUSSET_BELOW_CROTCH_M, hips + WAISTBAND_ABOVE_HIPS_M


def import_underwear(sex):
	"""Import the Tripo OBJ, bake its rotation, split loose parts; returns objects named per piece."""
	folder = os.path.join(UNDERWEAR_DIR, sex)
	obj_name = next(name for name in sorted(os.listdir(folder)) if name.lower().endswith(".obj"))
	before_objects = set(bpy.data.objects)
	before_materials = set(bpy.data.materials)
	before_images = set(bpy.data.images)
	bpy.ops.wm.obj_import(filepath=os.path.join(folder, obj_name))
	for material in new_ids(before_materials, bpy.data.materials):
		bpy.data.materials.remove(material)
	for image in new_ids(before_images, bpy.data.images):
		bpy.data.images.remove(image)
	garment = new_ids(before_objects, bpy.data.objects)[0]
	make_active([garment])
	bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
	garment.data.materials.clear()
	before_split = set(bpy.data.objects)
	bpy.ops.object.mode_set(mode="EDIT")
	bpy.ops.mesh.select_all(action="SELECT")
	bpy.ops.mesh.separate(type="LOOSE")
	bpy.ops.object.mode_set(mode="OBJECT")
	parts = [garment] + new_ids(before_split, bpy.data.objects)
	pieces = UNDERWEAR_PIECES[sex]
	if len(parts) != len(pieces):
		raise RuntimeError("%s underwear: %d loose parts, expected %d" % (sex, len(parts), len(pieces)))
	parts.sort(key=lambda obj: -sum(v.co.z for v in obj.data.vertices) / len(obj.data.vertices))
	for obj, piece in zip(parts, pieces):
		obj.name = piece
		obj.data.name = piece
	return obj_name, parts


def box_fit(obj, band, extents):
	"""Map the piece's bounding box onto the body band: x and y to the skin extents, z to the band."""
	coords = [v.co for v in obj.data.vertices]
	low = Vector([min(c[axis] for c in coords) for axis in range(3)])
	high = Vector([max(c[axis] for c in coords) for axis in range(3)])
	centre_x = (extents[0] + extents[1]) * 0.5
	centre_y = (extents[2] + extents[3]) * 0.5
	scale_x = (extents[1] - extents[0]) * FIT_MARGIN / (high.x - low.x)
	scale_y = (extents[3] - extents[2]) * FIT_MARGIN / (high.y - low.y)
	scale_z = (band[1] - band[0]) / (high.z - low.z)
	mid = (low + high) * 0.5
	for vertex in obj.data.vertices:
		c = vertex.co
		vertex.co = Vector((
			centre_x + (c.x - mid.x) * scale_x,
			centre_y + (c.y - mid.y) * scale_y,
			band[0] + (c.z - low.z) * scale_z,
		))
	return [round(scale_x, 4), round(scale_y, 4), round(scale_z, 4)]


def torso_tree(body, mask):
	verts = [v.co.copy() for v in body.data.vertices]
	polys = [tuple(p.vertices) for p in body.data.polygons if any(mask[i] for i in p.vertices)]
	return BVHTree.FromPolygons(verts, polys)


def wrap_to_skin(obj, tree, keep_folds):
	"""Each vertex goes to its nearest skin point, then WRAP_OFFSET_M plus a share of its old gap outward."""
	for vertex in obj.data.vertices:
		location, normal, _, distance = tree.find_nearest(vertex.co)
		if location is None:
			continue
		away = vertex.co - location
		outside = away.dot(normal) >= 0.0
		direction = away.normalized() if outside and distance > RAY_START_M else normal
		gap = min(distance, FOLD_MAX_M) if outside and keep_folds else 0.0
		vertex.co = location + direction * (WRAP_OFFSET_M + FOLD_KEEP * gap)


def push_out(obj, tree):
	"""Final guarantee after smoothing: no vertex closer to the skin than the wrap offset, none inside it."""
	moved = 0
	for vertex in obj.data.vertices:
		location, normal, _, distance = tree.find_nearest(vertex.co)
		if location is None:
			continue
		away = vertex.co - location
		if away.dot(normal) < 0.0 or distance < WRAP_OFFSET_M:
			vertex.co = location + normal * WRAP_OFFSET_M
			moved += 1
	return moved


def smooth01(value):
	"""0 below 0, 1 above 1, smoothstep between."""
	value = min(max(value, 0.0), 1.0)
	return value * value * (3.0 - 2.0 * value)


def hem_tree(garments):
	"""(KDTree over points sampled along the garments' boundary edges, point count); the hem is where the cloth ends."""
	points = []
	for obj in garments:
		edit = bmesh.new()
		edit.from_mesh(obj.data)
		for edge in edit.edges:
			if not edge.is_boundary:
				continue
			start = obj.matrix_world @ edge.verts[0].co
			end = obj.matrix_world @ edge.verts[1].co
			steps = max(1, int((end - start).length / HEM_SAMPLE_M))
			points.extend(start.lerp(end, step / steps) for step in range(steps + 1))
		edit.free()
	if not points:
		raise RuntimeError("garments have no boundary edges: no hem to measure from")
	tree = kdtree.KDTree(len(points))
	for index, point in enumerate(points):
		tree.insert(point, index)
	tree.balance()
	return tree, len(points)


def lift_hems(obj, tree):
	"""Stand the hem rim HEM_LIFT_M further off the skin, fading to nothing HEM_LIFT_FADE_M in from the hem."""
	hems, count = hem_tree([obj])
	lifted = 0
	for vertex in obj.data.vertices:
		_, _, distance = hems.find(vertex.co)
		lift = HEM_LIFT_M * (1.0 - smooth01(distance / HEM_LIFT_FADE_M))
		location, normal, _, _ = tree.find_nearest(vertex.co)
		if location is None or lift <= 0.0:
			continue
		away = vertex.co - location
		vertex.co += (away.normalized() if away.length > RAY_START_M and away.dot(normal) > 0.0 else normal) * lift
		lifted += 1
	return {"hem_points": count, "lifted_vertices": lifted}


def fit_piece(obj, piece, body, armature, mask, tree):
	band = piece_band(piece, body, armature, mask)
	extents = band_extents(body, mask, band[0], band[1])
	scales = box_fit(obj, band, extents)
	wrap_to_skin(obj, tree, True)
	modifier = obj.modifiers.new("soften", "SMOOTH")
	modifier.factor = SMOOTH_FACTOR
	modifier.iterations = SMOOTH_REPEAT
	make_active([obj])
	bpy.ops.object.modifier_apply(modifier=modifier.name)
	pushed = push_out(obj, tree)
	hem = lift_hems(obj, tree)
	make_active([obj])
	bpy.ops.mesh.customdata_custom_splitnormals_clear()
	bpy.ops.object.shade_smooth()
	return {"band_z_m": [round(band[0], 4), round(band[1], 4)], "box_scale": scales, "pushed_out_after_smooth": pushed, "hem": hem}


def skin_piece(obj, body, armature):
	"""Copy the body's weights onto the piece (nearest face, interpolated), then limit and normalise."""
	modifier = obj.modifiers.new("weights", "DATA_TRANSFER")
	modifier.object = body
	modifier.use_vert_data = True
	modifier.data_types_verts = {"VGROUP_WEIGHTS"}
	modifier.vert_mapping = "POLYINTERP_NEAREST"
	modifier.layers_vgroup_select_src = "ALL"
	modifier.layers_vgroup_select_dst = "NAME"
	make_active([obj])
	bpy.ops.object.datalayout_transfer(modifier=modifier.name)
	bpy.ops.object.modifier_apply(modifier=modifier.name)
	influences = clean_weights(obj)
	obj.parent = armature
	deform = obj.modifiers.new("armature", "ARMATURE")
	deform.object = armature
	return influences


def lanczos_matrix(size_in, size_out):
	"""Rows of Lanczos weights mapping size_in samples to size_out (a high-sharpness reduction, never linear)."""
	factor = size_in / size_out
	matrix = numpy.zeros((size_out, size_in), dtype=numpy.float32)
	radius = LANCZOS_LOBES * factor
	for i in range(size_out):
		centre = (i + 0.5) * factor - 0.5
		taps = numpy.arange(int(numpy.floor(centre - radius)) + 1, int(numpy.floor(centre + radius)) + 1)
		x = (taps - centre) / factor
		weights = numpy.sinc(x) * numpy.sinc(x / LANCZOS_LOBES)
		weights /= weights.sum()
		numpy.add.at(matrix[i], numpy.clip(taps, 0, size_in - 1), weights)
	return matrix


def build_texture(sex, size):
	"""Tripo basecolor -> greyscale, median at TEXTURE_MEDIAN, Lanczos-reduced to size; saved as JPEG."""
	folder = os.path.join(UNDERWEAR_DIR, sex)
	source_name = next(name for name in sorted(os.listdir(folder)) if name.lower().endswith((".jpeg", ".jpg", ".png")))
	source = bpy.data.images.load(os.path.join(folder, source_name))
	width, height = source.size
	pixels = numpy.empty(width * height * 4, dtype=numpy.float32)
	source.pixels.foreach_get(pixels)
	bpy.data.images.remove(source)
	rgb = pixels.reshape(height, width, 4)[..., :3]
	grey = rgb @ numpy.array(LUMA, dtype=numpy.float32)
	grey = numpy.clip(grey * (TEXTURE_MEDIAN / float(numpy.median(grey))), 0.0, 1.0)
	if size < width:
		grey = lanczos_matrix(height, size) @ grey @ lanczos_matrix(width, size).T
		grey = numpy.clip(grey, 0.0, 1.0)
	out = numpy.ones((grey.shape[0], grey.shape[1], 4), dtype=numpy.float32)
	out[..., 0] = grey
	out[..., 1] = grey
	out[..., 2] = grey
	image = bpy.data.images.new("underwear_%s_basecolor" % sex, width=grey.shape[1], height=grey.shape[0], alpha=False)
	image.pixels.foreach_set(out.ravel())
	path = os.path.join(FITTED_DIR, "underwear_%s_basecolor.jpg" % sex)
	image.filepath_raw = path
	image.file_format = "JPEG"
	bpy.context.scene.render.image_settings.quality = TEXTURE_JPEG_QUALITY
	image.save(filepath=path, quality=TEXTURE_JPEG_QUALITY)
	bpy.data.images.remove(image)
	loaded = bpy.data.images.load(path)
	return source_name, loaded


def apply_cloth_material(obj, image):
	material = bpy.data.materials.new(obj.name)
	nodes = material.node_tree.nodes
	bsdf = nodes.get("Principled BSDF")
	texture = nodes.new("ShaderNodeTexImage")
	texture.image = image
	material.node_tree.links.new(texture.outputs["Color"], bsdf.inputs["Base Color"])
	bsdf.inputs["Roughness"].default_value = CLOTH_ROUGHNESS
	obj.data.materials.clear()
	obj.data.materials.append(material)
	return material


def mesh_world_state(obj, depsgraph):
	evaluated = obj.evaluated_get(depsgraph)
	mesh = evaluated.to_mesh()
	coords = [obj.matrix_world @ v.co for v in mesh.vertices]
	normals = [(obj.matrix_world.to_3x3() @ v.normal).normalized() for v in mesh.vertices]
	evaluated.to_mesh_clear()
	return coords, normals


def garment_tree(garments, depsgraph):
	verts = []
	polys = []
	for obj in garments:
		evaluated = obj.evaluated_get(depsgraph)
		mesh = evaluated.to_mesh()
		base = len(verts)
		verts.extend(obj.matrix_world @ v.co for v in mesh.vertices)
		polys.extend(tuple(base + i for i in p.vertices) for p in mesh.polygons)
		evaluated.to_mesh_clear()
	return BVHTree.FromPolygons(verts, polys)


def poke_scan(body, garments, faces):
	"""({skin face: depth} for skin poking through the cloth, {skin face: depth} for crease contact), over the given
	skin faces at the current frame, sampled at POKE_FACE_SAMPLES (a poke between vertices counts). Crease contact:
	the body's own surface lies just past the cloth along the same ray, so this skin is inside another part of the
	body (a skinning fold such as the thigh pressing into the belly) and the cloth there is pinched between two skin
	layers, not pierced."""
	depsgraph = bpy.context.evaluated_depsgraph_get()
	coords, _ = mesh_world_state(body, depsgraph)
	tree = garment_tree(garments, depsgraph)
	body_tree = BVHTree.FromObject(body, depsgraph)
	polygons = body.data.polygons
	poked = {}
	creased = {}
	for index in faces:
		for a, b, c, normal in face_triangles(coords, polygons[index]):
			for wa, wb, wc in POKE_FACE_SAMPLES:
				point = a * wa + b * wb + c * wc
				hit = tree.ray_cast(point + normal * RAY_START_M, -normal, POKE_RAY_M)
				if hit[0] is None or hit[3] <= POKE_VISIBLE_M:
					continue
				# The cloth stands off the skin it covers by the wrap, the hem lift and the recess together.
				reach = hit[3] + WRAP_OFFSET_M + HEM_LIFT_M + SKIN_RECESS_M + CREASE_SLACK_M
				skin = body_tree.ray_cast(point - normal * CREASE_SKIP_M, -normal, reach)
				found = creased if skin[0] is not None else poked
				found[index] = max(found.get(index, 0.0), hit[3])
	return poked, creased


def dominant_bones(body, faces):
	"""How many of the given skin faces each bone dominates (by the face's first vertex): says WHERE pokes happen."""
	names = {group.index: group.name.split(":")[-1] for group in body.vertex_groups}
	counts = {}
	for index in faces:
		groups = body.data.vertices[body.data.polygons[index].vertices[0]].groups
		name = names[max(groups, key=lambda g: g.weight).group] if groups else "none"
		counts[name] = counts.get(name, 0) + 1
	return counts


def covered_skin(body, mask):
	"""The skin faces the poke checks scan: every face touching the torso skin."""
	return [poly.index for poly in body.data.polygons if any(mask[v] for v in poly.vertices)]


def render_fit_views(camera, sex):
	parts = []
	for name, direction in FIT_VIEWS:
		aim_camera(camera, FIT_VIEW_TARGET + direction * FIT_VIEW_DISTANCE, FIT_VIEW_TARGET)
		part = os.path.join(SCRATCH_DIR, "%s_fit_%s.png" % (sex, name))
		render_png(part)
		parts.append(part)
	camera.data.ortho_scale = PREVIEW_ORTHO_SCALE
	compose_side_by_side(parts, os.path.join(OUT_DIR, "player_%s_underwear_fit.png" % sex))


def recess_skin(body, garments, mask):
	"""Bind pose: sink torso skin that has cloth straight out along its normal by SKIN_RECESS_M, fading to nothing as
	the cloth point nears its hem, so the cloth keeps clear of the skin when skinning differences move them apart."""
	depsgraph = bpy.context.evaluated_depsgraph_get()
	tree = garment_tree(garments, depsgraph)
	hems, _ = hem_tree(garments)
	world = body.matrix_world
	to_local = world.to_3x3().inverted()
	moves = []
	for vertex, keep in zip(body.data.vertices, mask):
		if not keep:
			continue
		position = world @ vertex.co
		normal = (world.to_3x3() @ vertex.normal).normalized()
		hit = tree.ray_cast(position + normal * RAY_START_M, normal, COVER_RAY_M)
		if hit[0] is None:
			continue
		_, _, distance = hems.find(hit[0])
		depth = SKIN_RECESS_M * smooth01(distance / SKIN_RECESS_FADE_M)
		if depth > 0.0:
			moves.append((vertex, to_local @ (-normal * depth), depth))
	for vertex, offset, _ in moves:
		vertex.co += offset
	body.data.update()
	return {"recessed_vertices": len(moves), "max_recess_m": round(max((m[2] for m in moves), default=0.0), 4)}


def add_underwear(sex, body, armature, report):
	"""Fit, skin and texture the underwear pieces in the bind pose; returns the piece objects."""
	obj_name, pieces = import_underwear(sex)
	mask = torso_vertex_mask(body)
	tree = torso_tree(body, mask)
	report["underwear_source"] = obj_name
	report["underwear"] = {}
	for obj in pieces:
		report["underwear"][obj.name] = fit_piece(obj, obj.name, body, armature, mask, tree)
	report["skin_recess"] = recess_skin(body, pieces, mask)
	# Weights come from the final drawn skin (decimated and recessed): what the client skins.
	for obj in pieces:
		fit = report["underwear"][obj.name]
		fit["max_influences"] = skin_piece(obj, body, armature)
		fit["triangle_count"] = triangle_count(obj.data)
		fit["vertex_count"] = len(obj.data.vertices)
		fit["uv_layers"] = [layer.name for layer in obj.data.uv_layers]
	covered = covered_skin(body, mask)
	poked, _ = poke_scan(body, pieces, covered)
	report["rest_coverage"] = {
		"checked_skin_faces": len(covered), "pokes": len(poked), "deepest_m": round(max(poked.values(), default=0.0), 4),
	}
	return pieces, covered


def finish_underwear(body, pieces, sex):
	"""After the last cloth change: write the fitted OBJs and the front / side / back fit preview (rest pose)."""
	for obj in pieces:
		make_active([obj])
		bpy.ops.wm.obj_export(
			filepath=os.path.join(FITTED_DIR, "%s_%s.obj" % (obj.name, sex)),
			export_selected_objects=True, export_materials=False, export_uv=True, export_normals=True,
			apply_modifiers=False, forward_axis="NEGATIVE_Z", up_axis="Y",
		)
	colour_for_preview([body] + pieces)
	camera = setup_preview_scene("OBJECT")
	camera.data.ortho_scale = FIT_VIEW_ORTHO_SCALE
	render_fit_views(camera, sex)
	bpy.data.objects.remove(camera, do_unlink=True)


def deform_check(armature, body, pieces, covered, visible, report):
	"""Pose each check clip on its own and scan the torso skin faces for pokes at several phases: all of them, and only
	faces that still draw once the body_under_* pieces are hidden (visible: face indices). The doll pose is checked
	the way the character menu shows it, with the doll_groin key on."""
	animation = armature.animation_data
	for track in animation.nla_tracks:
		track.mute = True
	result = {}
	for stem in DEFORM_CHECK_CLIPS:
		action = bpy.data.actions.get(stem)
		if action is None:
			continue
		play_action(armature, action)
		set_doll_key([body] + pieces, 1.0 if stem in STATIC_STEMS else 0.0)
		start, end = action.frame_range
		entry = {"max_contacts_whole_body": 0, "max_pokes_with_hidden_removed": 0, "deepest_poke_m": 0.0,
			"max_crease_contacts_with_hidden_removed": 0, "deepest_crease_m": 0.0, "poke_regions": {}, "crease_regions": {}}
		for phase in DEFORM_CHECK_PHASES:
			bpy.context.scene.frame_set(int(round(start + (end - start) * phase)))
			poked, creased = poke_scan(body, pieces, covered)
			entry["max_contacts_whole_body"] = max(entry["max_contacts_whole_body"], len(poked) + len(creased))
			shown = [i for i in poked if i in visible]
			folded = [i for i in creased if i in visible]
			entry["deepest_poke_m"] = round(max([entry["deepest_poke_m"]] + [poked[i] for i in shown]), 4)
			entry["deepest_crease_m"] = round(max([entry["deepest_crease_m"]] + [creased[i] for i in folded]), 4)
			if len(shown) > entry["max_pokes_with_hidden_removed"]:
				entry["max_pokes_with_hidden_removed"] = len(shown)
				entry["poke_regions"] = dominant_bones(body, shown)
			if len(folded) > entry["max_crease_contacts_with_hidden_removed"]:
				entry["max_crease_contacts_with_hidden_removed"] = len(folded)
				entry["crease_regions"] = dominant_bones(body, folded)
		result[stem] = entry
	set_doll_key([body] + pieces, 0.0)
	animation.action = None
	for track in animation.nla_tracks:
		track.mute = False
	report["deform_check"] = result


def play_action(armature, action):
	armature.animation_data_create().action = action
	if hasattr(armature.animation_data, "action_slot") and action.slots:
		armature.animation_data.action_slot = action.slots[0]


def set_doll_key(objects, value):
	"""Set the doll_groin key's value on every object that has it (0 is the exported default)."""
	for obj in objects:
		keys = obj.data.shape_keys
		if keys is not None and DOLL_KEY_NAME in keys.key_blocks:
			keys.key_blocks[DOLL_KEY_NAME].value = value


def doll_pose_matrices(armature):
	"""{bone: world 3x3 deform rotation} of the current pose (the armature modifier's per-bone linear part)."""
	world = armature.matrix_world
	inverse = world.inverted()
	return {
		bone.name: numpy.array((world @ bone.matrix @ armature.data.bones[bone.name].matrix_local.inverted() @ inverse).to_3x3())
		for bone in armature.pose.bones if armature.data.bones[bone.name].use_deform
	}


def clear_of_skin(skin_tree, points, gaps):
	"""Each point, moved straight out from the nearest skin to its bind-pose gap when it is closer than that or inside."""
	result = []
	for point, gap in zip(points, gaps):
		location, normal, _, distance = skin_tree.find_nearest(point)
		away = point - location
		outside = away.dot(normal) > 0.0
		if outside and distance >= gap:
			result.append(point)
			continue
		direction = away.normalized() if outside and distance > RAY_START_M else normal
		result.append(location + direction * gap)
	return result


def solve_cloth_doll_key(armature, body, pieces):
	"""Give each garment a doll_groin key that keeps its own shape in the doll pose (user 2026-11-10: the doll-pose
	underwear must read as clean as the bind pose). In the doll pose with the body's key on: smooth the posed cloth
	against its rest shape (corrective smooth: even leg openings and waistband), then keep every vertex at least its
	bind-pose gap off the nearest skin (the push smoothed over the cloth); the key is that target taken back to rest
	space through the piece's own weights."""
	action = bpy.data.actions.get(next(iter(STATIC_STEMS)))
	keys = body.data.shape_keys
	if action is None or keys is None or DOLL_KEY_NAME not in keys.key_blocks:
		return {}
	depsgraph = bpy.context.evaluated_depsgraph_get()
	basis = [Vector(point.co) for point in keys.key_blocks[0].data]
	rest_tree = BVHTree.FromPolygons([body.matrix_world @ co for co in basis], [tuple(p.vertices) for p in body.data.polygons])
	rest_gap = {obj.name: [rest_tree.find_nearest(obj.matrix_world @ v.co)[3] for v in obj.data.vertices] for obj in pieces}
	animation = armature.animation_data
	for track in animation.nla_tracks:
		track.mute = True
	play_action(armature, action)
	bpy.context.scene.frame_set(int(action.frame_range[0]))
	set_doll_key([body], 1.0)
	depsgraph.update()
	skin_tree = BVHTree.FromObject(body, depsgraph)
	deform = doll_pose_matrices(armature)
	result = {}
	for obj in pieces:
		keys = obj.data.shape_keys
		if keys is not None and DOLL_KEY_NAME in keys.key_blocks:
			obj.shape_key_remove(keys.key_blocks[DOLL_KEY_NAME])
		posed, _ = mesh_world_state(obj, depsgraph)
		smooth = obj.modifiers.new("doll_smooth", "CORRECTIVE_SMOOTH")
		smooth.factor = DOLL_CLOTH_SMOOTH_FACTOR
		smooth.iterations = DOLL_CLOTH_SMOOTH_REPEAT
		smooth.rest_source = "ORCO"
		depsgraph.update()
		smoothed, _ = mesh_world_state(obj, depsgraph)
		obj.modifiers.remove(smooth)
		groups = {group.index: group.name for group in obj.vertex_groups}
		to_local = obj.matrix_world.to_3x3().inverted()
		if obj.data.shape_keys is None:
			obj.shape_key_add(name="Basis", from_mix=False)
		key = obj.shape_key_add(name=DOLL_KEY_NAME, from_mix=False)
		key.value = 0.0
		largest = 0.0
		degenerate = 0
		gaps = rest_gap[obj.name]
		targets = clear_of_skin(skin_tree, smoothed, gaps)
		push = [t - s for t, s in zip(targets, smoothed)]
		neighbours = [[] for _ in obj.data.vertices]
		for edge in obj.data.edges:
			a, b = edge.vertices
			neighbours[a].append(b)
			neighbours[b].append(a)
		for _ in range(DOLL_CLOTH_PUSH_SMOOTH_REPEAT):
			push = [sum((push[j] for j in near), push[i]) / (len(near) + 1) for i, near in enumerate(neighbours)]
		targets = clear_of_skin(skin_tree, [s + p for s, p in zip(smoothed, push)], gaps)
		for index, (vertex, point) in enumerate(zip(obj.data.vertices, key.data)):
			target = targets[index]
			blend = numpy.zeros((3, 3))
			total = 0.0
			for group in vertex.groups:
				name = groups.get(group.group)
				if name in deform and group.weight > 0.0:
					blend += group.weight * deform[name]
					total += group.weight
			if total < DOLL_KEY_MIN_WEIGHT_TOTAL or numpy.linalg.cond(blend / total) > DOLL_KEY_MAX_CONDITION:
				degenerate += 1
				continue
			delta = Vector(numpy.linalg.solve(blend / total, numpy.array(target - posed[index])))
			point.co = vertex.co + to_local @ delta
			largest = max(largest, delta.length)
		key.value = 1.0
		depsgraph.update()
		keyed, _ = mesh_world_state(obj, depsgraph)
		residual = max((a - b).length for a, b in zip(keyed, targets))
		key.value = 0.0
		obj.active_shape_key_index = 0
		if largest < DOLL_CLOTH_MIN_KEY_M:
			obj.shape_key_clear()
		result[obj.data.name] = {"kept": largest >= DOLL_CLOTH_MIN_KEY_M, "max_delta_m": round(largest, 4),
			"residual_m": round(residual, 5), "degenerate_vertices": degenerate}
	set_doll_key([body], 0.0)
	animation.action = None
	for track in animation.nla_tracks:
		track.mute = False
	return result


# ---- body pieces hidden under garments ----

def under_name(piece):
	"""underwear_bottom -> body_under_bottom: the slot name, generic so armour reuses it."""
	return BODY_UNDER_PREFIX + piece.split("_", 1)[1]


def hidden_polygons(body, pieces, mask):
	"""Per garment: body polygons wholly under that cloth (bind pose). Every face sample (POKE_FACE_SAMPLES) must find
	the cloth within COVER_RAY_M straight out along the face normal, at a cloth point at least HEM_BAND_M from that
	garment's hem; the band of skin under each hem stays drawn so no gap opens when the cloth moves."""
	depsgraph = bpy.context.evaluated_depsgraph_get()
	coords, _ = mesh_world_state(body, depsgraph)
	polygons = body.data.polygons
	result = {}
	for obj in pieces:
		tree = garment_tree([obj], depsgraph)
		hems, _ = hem_tree([obj])
		inside = set()
		for poly in polygons:
			if not all(mask[v] for v in poly.vertices):
				continue
			if all(hit is not None and hems.find(hit)[2] >= HEM_BAND_M for hit in face_hits(tree, coords, poly, 1.0, COVER_RAY_M)):
				inside.add(poly.index)
		result[under_name(obj.name)] = inside
	return result


def face_triangles(coords, poly):
	"""(a, b, c, unit normal) per fan triangle of a polygon, from world coordinates."""
	corners = [coords[v] for v in poly.vertices]
	for k in range(1, len(corners) - 1):
		a, b, c = corners[0], corners[k], corners[k + 1]
		normal = (b - a).cross(c - a)
		if normal.length > 0.0:
			yield a, b, c, normal.normalized()


def face_hits(tree, coords, poly, direction, reach):
	"""The cloth hit location (or None) for each face sample, casting along +/- the face normal (direction 1 / -1)."""
	for a, b, c, normal in face_triangles(coords, poly):
		for wa, wb, wc in POKE_FACE_SAMPLES:
			point = a * wa + b * wb + c * wc
			yield tree.ray_cast(point + normal * RAY_START_M, normal * direction, reach)[0]


def split_body(body, hidden):
	"""Separate the hidden polygons into their own objects. Corner normals are frozen as custom normals first,
	so the seam vertices keep the whole body's normals and no lighting crease shows."""
	mesh = body.data
	mesh.normals_split_custom_set([tuple(corner.vector) for corner in mesh.corner_normals])
	group_of = numpy.zeros(len(mesh.polygons), dtype=numpy.int32)
	names = list(hidden)
	for number, name in enumerate(names, start=1):
		for index in hidden[name]:
			group_of[index] = number
	attribute = mesh.attributes.new(UNDER_GROUP_ATTRIBUTE, "INT", "FACE")
	attribute.data.foreach_set("value", group_of)
	parts = {}
	for number, name in enumerate(names, start=1):
		if not hidden[name]:
			continue
		before = set(bpy.data.objects)
		make_active([body])
		# Edit mode loads the active shape key as the mesh; the basis must be active or it is overwritten on exit.
		body.active_shape_key_index = 0
		bpy.ops.object.mode_set(mode="EDIT")
		bpy.ops.mesh.select_mode(type="FACE")
		bpy.ops.mesh.select_all(action="DESELECT")
		edit = bmesh.from_edit_mesh(body.data)
		layer = edit.faces.layers.int[UNDER_GROUP_ATTRIBUTE]
		for face in edit.faces:
			face.select_set(face[layer] == number)
		edit.select_flush_mode()
		bmesh.update_edit_mesh(body.data)
		bpy.ops.mesh.separate(type="SELECTED")
		bpy.ops.object.mode_set(mode="OBJECT")
		part = new_ids(before, bpy.data.objects)[0]
		part.name = name
		part.data.name = name
		parts[name] = part
	for obj in [body] + list(parts.values()):
		obj.data.attributes.remove(obj.data.attributes[UNDER_GROUP_ATTRIBUTE])
	return parts


def render_hidden_preview(body_parts, pieces, sex):
	"""Bind pose with the body_under_* pieces removed: three views with the cloth on (a hem gap would show),
	then the front with the cloth off (shows what is hidden)."""
	armature = body_parts[0].parent
	armature.data.pose_position = "REST"
	camera = setup_preview_scene("OBJECT")
	camera.data.ortho_scale = FIT_VIEW_ORTHO_SCALE
	for part in body_parts:
		part.hide_render = True
	paths = []
	for name, direction in FIT_VIEWS:
		aim_camera(camera, FIT_VIEW_TARGET + direction * FIT_VIEW_DISTANCE, FIT_VIEW_TARGET)
		paths.append(os.path.join(SCRATCH_DIR, "%s_hidden_%s.png" % (sex, name)))
		render_png(paths[-1])
	for obj in pieces:
		obj.hide_render = True
	aim_camera(camera, FIT_VIEW_TARGET + FIT_VIEWS[0][1] * FIT_VIEW_DISTANCE, FIT_VIEW_TARGET)
	paths.append(os.path.join(SCRATCH_DIR, "%s_hidden_bare.png" % sex))
	render_png(paths[-1])
	for obj in list(body_parts) + list(pieces):
		obj.hide_render = False
	compose_side_by_side(paths, os.path.join(OUT_DIR, "player_%s_body_hidden.png" % sex))
	bpy.data.objects.remove(camera, do_unlink=True)
	armature.data.pose_position = "POSE"


def build_scene(sex, report, texture_size, doll_key=True):
	source_dir = os.path.join(SOURCE_DIR, sex)
	present = {os.path.splitext(name)[0] for name in os.listdir(source_dir) if name.lower().endswith(".fbx")}
	report["clips_missing"] = [stem for stem in CLIP_STEMS if stem not in present]
	clip_files = {stem: CLIP_FILE_OVERRIDES[stem] if CLIP_FILE_OVERRIDES.get(stem) in present else stem for stem in CLIP_STEMS}
	report["clip_files"] = {stem: clip_files[stem] + ".fbx" for stem in CLIP_STEMS if clip_files[stem] in present}
	report["files_unused"] = sorted(present - set(clip_files.values()) - {BASE_STEM})
	clips = [stem for stem in CLIP_STEMS if clip_files[stem] in present]
	base_stem = BASE_STEM if BASE_STEM in present else clips[0]
	report["mesh_source"] = base_stem + ".fbx"

	bpy.ops.wm.read_factory_settings(use_empty=True)
	use_scratch_temp()
	objects, actions = import_fbx(os.path.join(source_dir, base_stem + ".fbx"), False)
	armature = next(obj for obj in objects if obj.type == "ARMATURE")
	body = next(obj for obj in objects if obj.type == "MESH" and obj.name.endswith("_Body"))
	dropped = [obj for obj in objects if obj not in (armature, body)]
	report["meshes_dropped"] = sorted(obj.name for obj in dropped)
	delete_objects(dropped)
	for action in actions:
		bpy.data.actions.remove(action)
	base_heads = bone_world_heads(armature)

	# Bake the importer's Y-up-to-Z-up rotation into the data so the glTF root nodes are identity.
	make_active([armature, body])
	bpy.ops.object.transform_apply(location=False, rotation=True, scale=True)
	armature.name = "player_" + sex
	armature.data.name = "player_" + sex
	body.name = BODY_NAME
	body.data.name = BODY_NAME
	report["bone_count"] = len(armature.data.bones)
	report["height_m"] = round(max((body.matrix_world @ v.co).z for v in body.data.vertices), 4)
	report["hips_height_m"] = round((armature.matrix_world @ armature.data.bones[ROOT_BONE].head_local).z, 4)
	toe = armature.data.bones[TOE_BONE].head_local - armature.data.bones[FOOT_BONE].head_local
	report["bind_facing_blender"] = "-Y" if toe.y < 0.0 else "+Y"
	report["bind_facing_gltf"] = "+Z" if toe.y < 0.0 else "-Z"

	if body.data.uv_layers:
		body.data.uv_layers.remove(body.data.uv_layers[0])
	camera = setup_preview_scene()
	stem_png = os.path.join(SCRATCH_DIR, sex + "_decimate_%s.png")
	armature.data.pose_position = "REST"
	render_png(stem_png % "before")
	original, source_tris = decimate_body(body)
	make_active([body])
	bpy.ops.object.shade_smooth()
	render_png(stem_png % "after")
	compose_side_by_side([stem_png % "before", stem_png % "after"], os.path.join(OUT_DIR, "player_%s_decimate.png" % sex))
	bpy.data.objects.remove(camera, do_unlink=True)
	max_error, mean_error = silhouette_error(original, body)
	report["source_triangle_count"] = source_tris
	report["triangle_count"] = triangle_count(body.data)
	report["vertex_count"] = len(body.data.vertices)
	report["bbox_before_m"] = bbox_dims(original)
	report["bbox_after_m"] = bbox_dims(body.data)
	report["decimate_error_max_m"] = round(max_error, 4)
	report["decimate_error_mean_m"] = round(mean_error, 5)
	bpy.data.meshes.remove(original)
	report["max_influences"] = clean_weights(body)
	apply_skin_material(body)

	pieces, covered = add_underwear(sex, body, armature, report)
	source = load_doll_key(sex) if doll_key else None
	if not doll_key:
		report["doll_key"] = {"skipped": "--no-doll-key"}
	elif source is None:
		# A sex without a key file is allowed: it exports without the morph target.
		report["doll_key"] = {"skipped": "no key file %s_%s.npz in %s" % (sex, DOLL_KEY_NAME, os.path.relpath(DOLL_KEY_DIR, ROOT).replace("\\", "/"))}
		log("%s: %s, exporting without the %s morph target" % (sex, report["doll_key"]["skipped"], DOLL_KEY_NAME))
	else:
		# The body samples the authored key; each garment gets its own key solved in the doll pose (solve_cloth_doll_key).
		report["doll_key"] = {"source": os.path.relpath(source["path"], ROOT).replace("\\", "/"), "name": DOLL_KEY_NAME}
		stats = add_doll_key(body, source)
		stats["surface_gap_bound_m"] = DOLL_KEY_MAX_SURFACE_GAP_M
		if stats["max_surface_gap_m"] > DOLL_KEY_MAX_SURFACE_GAP_M:
			raise RuntimeError("%s: body is %.3f m from the doll key's surface (bound %.3f m); the npz belongs to another mesh"
				% (sex, stats["max_surface_gap_m"], DOLL_KEY_MAX_SURFACE_GAP_M))
		report["doll_key"]["body_sampled"] = stats
	texture_source, image = build_texture(sex, texture_size)
	for obj in pieces:
		apply_cloth_material(obj, image)
	report["texture"] = {"source": texture_source, "px": list(image.size), "bytes": os.path.getsize(image.filepath_raw)}
	armature.data.pose_position = "POSE"

	rest_rotation = armature.data.bones[ROOT_BONE].matrix_local.to_3x3()
	animation = armature.animation_data_create()
	report["clips"] = []
	rest_mismatch = 0.0
	for stem in clips:
		objects, actions = import_fbx(os.path.join(source_dir, clip_files[stem] + ".fbx"), True)
		clip_armature = next(obj for obj in objects if obj.type == "ARMATURE")
		clip_heads = bone_world_heads(clip_armature)
		if set(clip_heads) != set(base_heads):
			raise RuntimeError("%s/%s: bone names differ from the mesh source" % (sex, stem))
		rest_mismatch = max(rest_mismatch, max((clip_heads[n] - base_heads[n]).length for n in base_heads))
		delete_objects(objects)
		action = actions[0]
		for extra in actions[1:]:
			bpy.data.actions.remove(extra)
		action.name = stem
		action.use_fake_user = True
		removed = strip_root_travel(action, stem, rest_rotation)
		start, end = action.frame_range
		track = animation.nla_tracks.new()
		track.name = stem
		strip = track.strips.new(stem, int(start), action)
		if hasattr(strip, "action_slot") and strip.action_slot is None:
			strip.action_slot = action.slots[0]
		report["clips"].append({
			"name": stem,
			"source_frames": int(round(end - start)) + 1,
			"root_travel_removed_m": round(removed, 4),
		})
		log("%s: clip %s frames %d..%d travel removed %.3f m" % (sex, stem, start, end, removed))
	report["rest_pose_max_mismatch_m"] = round(rest_mismatch, 5)
	if "source" in report["doll_key"]:
		report["doll_key"]["garments_solved"] = solve_cloth_doll_key(armature, body, pieces)
	report["fps"] = bpy.context.scene.render.fps
	animation.action = None
	mask = torso_vertex_mask(body)
	# Bind pose: with the clips on NLA tracks the POSE position shows the top track (doll_pose), which drags the groin.
	armature.data.pose_position = "REST"
	hidden = hidden_polygons(body, pieces, mask)
	armature.data.pose_position = "POSE"
	visible = {p.index for p in body.data.polygons if not any(p.index in polys for polys in hidden.values())}
	deform_check(armature, body, pieces, covered, visible, report)
	armature.data.pose_position = "REST"
	finish_underwear(body, pieces, sex)
	armature.data.pose_position = "POSE"
	parts = split_body(body, hidden)
	if "source" in report["doll_key"]:
		for obj in [body] + list(parts.values()) + pieces:
			drop_empty_doll_key(obj)
		report["doll_key"]["meshes_with_key"] = sorted(
			obj.data.name for obj in [body] + list(parts.values()) + pieces if obj.data.shape_keys is not None)
	report["body_meshes"] = {obj.data.name: triangle_count(obj.data) for obj in [body] + list(parts.values())}
	report["hidden_margin"] = "hem band %.3f m" % HEM_BAND_M
	render_hidden_preview(list(parts.values()), pieces, sex)
	return armature, [body] + list(parts.values()), pieces


def export_glb(objects, path):
	make_active(objects)
	bpy.ops.export_scene.gltf(
		filepath=path,
		export_format="GLB",
		use_selection=True,
		export_yup=True,
		export_apply=False,
		export_texcoords=True,
		export_normals=True,
		export_tangents=False,
		export_materials="EXPORT",
		export_image_format="JPEG",
		export_jpeg_quality=TEXTURE_JPEG_QUALITY,
		export_skins=True,
		export_influence_nb=MAX_INFLUENCES,
		export_all_influences=False,
		export_def_bones=False,
		export_leaf_bone=False,
		export_rest_position_armature=True,
		export_animations=True,
		export_animation_mode="NLA_TRACKS",
		export_anim_slide_to_zero=True,
		export_force_sampling=True,
		export_optimize_animation_size=True,
		# The doll_groin shape key as a dense POSITION-only morph target at weight 0. No normal deltas: the frozen custom
		# normals would put a non-zero normal delta on every vertex; no sparse accessors, to keep the loader simple.
		export_morph=True,
		export_morph_normal=False,
		export_morph_tangent=False,
		export_morph_animation=False,
		export_try_sparse_sk=False,
		export_cameras=False,
		export_lights=False,
	)


def read_glb(path):
	with open(path, "rb") as stream:
		data = stream.read()
	magic, _, _ = struct.unpack_from("<III", data, 0)
	if magic != GLB_MAGIC:
		raise RuntimeError("not a GLB: " + path)
	offset = GLB_HEADER_BYTES
	document = None
	binary = b""
	while offset < len(data):
		length, kind = struct.unpack_from("<II", data, offset)
		chunk = data[offset + GLB_CHUNK_HEADER_BYTES:offset + GLB_CHUNK_HEADER_BYTES + length]
		if kind == GLB_CHUNK_JSON:
			document = json.loads(chunk.decode("utf-8"))
		else:
			binary = chunk
		offset += GLB_CHUNK_HEADER_BYTES + length
	return document, binary


def read_accessor(document, binary, index, raw=False):
	accessor = document["accessors"][index]
	view = document["bufferViews"][accessor["bufferView"]]
	code, scale = GLTF_COMPONENT_FORMATS[accessor["componentType"]]
	width = GLTF_TYPE_WIDTH[accessor["type"]]
	item_bytes = struct.calcsize("<" + code) * width
	stride = view.get("byteStride", item_bytes)
	base = view.get("byteOffset", 0) + accessor.get("byteOffset", 0)
	normalized = accessor.get("normalized", False) and code != "f" and not raw
	rows = []
	for i in range(accessor["count"]):
		values = struct.unpack_from("<" + code * width, binary, base + i * stride)
		rows.append([value / scale for value in values] if normalized else list(values))
	return rows


def skin_meshes(document):
	return [
		mesh for mesh in document["meshes"]
		if any(document["materials"][p["material"]].get("name") == SKIN_MATERIAL for p in mesh["primitives"] if "material" in p)
	]


def skin_corners(document, binary):
	"""Every body triangle over all skin meshes: (key, normals, mesh name), key = per-corner (position, joints,
	weights) rotated so the smallest corner leads (winding kept). Vertex indexing and mesh split drop out."""
	joint_names = [document["nodes"][i].get("name") for i in document["skins"][0]["joints"]]
	triangles = []
	for mesh in skin_meshes(document):
		for primitive in mesh["primitives"]:
			data = {name: read_accessor(document, binary, primitive["attributes"][name], True) for name in BODY_ATTRIBUTES}
			indices = [row[0] for row in read_accessor(document, binary, primitive["indices"], True)]
			for start in range(0, len(indices), 3):
				corners = []
				for index in indices[start:start + 3]:
					key = (
						tuple(data["POSITION"][index]),
						tuple(joint_names[j] for j in data["JOINTS_0"][index]),
						tuple(data["WEIGHTS_0"][index]),
					)
					corners.append((key, tuple(data["NORMAL"][index])))
				lead = min(range(3), key=lambda k: corners[k][0])
				corners = corners[lead:] + corners[:lead]
				triangles.append((tuple(c[0] for c in corners), tuple(c[1] for c in corners), mesh.get("name")))
	return triangles


def normal_gap(first, second):
	return max(abs(a - b) for a, b in zip(first, second))


def compare_body(document, binary, old_document, old_binary):
	"""The split body against the previous glb: same triangle set (positions, joints, weights exact), normals
	within NORMAL_TOLERANCE."""
	new = sorted(skin_corners(document, binary))
	old = sorted(skin_corners(old_document, old_binary))
	same_triangles = [t[0] for t in new] == [t[0] for t in old]
	worst = 0.0
	if same_triangles:
		for a, b in zip(new, old):
			for first, second in zip(a[1], b[1]):
				worst = max(worst, normal_gap(first, second))
	return {
		"triangles_new": len(new), "triangles_old": len(old), "same_triangles": same_triangles,
		"max_normal_gap": round(worst, 5), "normals_within_tolerance": same_triangles and worst <= NORMAL_TOLERANCE,
	}


def seam_check(document, binary):
	"""Positions shared by two or more skin meshes must carry the same joints, weights and normal."""
	seen = {}
	for key, normals, mesh_name in skin_corners(document, binary):
		for corner, normal in zip(key, normals):
			seen.setdefault(corner[0], []).append((mesh_name, corner[1], corner[2], normal))
	seam = 0
	mismatched = 0
	worst = 0.0
	for entries in seen.values():
		if len({entry[0] for entry in entries}) < 2:
			continue
		seam += 1
		first = entries[0]
		gap = max(normal_gap(first[3], entry[3]) for entry in entries)
		worst = max(worst, gap)
		if any(entry[1:3] != first[1:3] for entry in entries) or gap > NORMAL_TOLERANCE:
			mismatched += 1
	return {"seam_positions": seam, "mismatched": mismatched, "max_normal_gap": round(worst, 5)}


def check_glb_file(path, compare_path):
	"""Exact checks straight from the GLB bytes."""
	document, binary = read_glb(path)
	result = {"animations": {}, "meshes": {}}
	for animation in document.get("animations", []):
		times = [document["accessors"][sampler["input"]] for sampler in animation["samplers"]]
		result["animations"][animation["name"]] = round(max(t["max"][0] for t in times) - min(t["min"][0] for t in times), 4)
	result["joint_count"] = len(document["skins"][0]["joints"])
	skinned_nodes = [node for node in document["nodes"] if "mesh" in node]
	result["skins_used"] = sorted({node.get("skin", -1) for node in skinned_nodes})
	for mesh in document["meshes"]:
		primitives = mesh["primitives"]
		entry = {
			"triangle_count": sum(document["accessors"][p["indices"]]["count"] // 3 for p in primitives),
			"has_joints_1": any("JOINTS_1" in p["attributes"] for p in primitives),
			"has_texcoord": any("TEXCOORD_0" in p["attributes"] for p in primitives),
			"materials": [document["materials"][p["material"]].get("name") for p in primitives if "material" in p],
		}
		influences = 0
		weight_error = 0.0
		for primitive in primitives:
			for row in read_accessor(document, binary, primitive["attributes"]["WEIGHTS_0"]):
				influences = max(influences, len([w for w in row if w > 0.0]))
				weight_error = max(weight_error, abs(sum(row) - 1.0))
		entry["max_influences"] = influences
		entry["max_weight_sum_error"] = round(weight_error, 5)
		if any("targets" in p for p in primitives):
			morph = {"names": mesh.get("extras", {}).get("targetNames"), "default_weights": mesh.get("weights"), "primitives": []}
			for primitive in primitives:
				for target in primitive.get("targets", []):
					rows = read_accessor(document, binary, target["POSITION"])
					lengths = [sum(v * v for v in row) ** 0.5 for row in rows]
					morph["primitives"].append({
						"attributes": sorted(target), "vertex_count": len(rows),
						"position_vertex_count": document["accessors"][primitive["attributes"]["POSITION"]]["count"],
						"nonzero": len([n for n in lengths if n >= DOLL_KEY_ZERO_M]), "max_delta_m": round(max(lengths), 4),
						"sparse": "sparse" in document["accessors"][target["POSITION"]],
					})
			entry["morph"] = morph
		result["meshes"][mesh.get("name")] = entry
	result["images"] = [
		{"mime": image.get("mimeType"), "bytes": document["bufferViews"][image["bufferView"]]["byteLength"]}
		for image in document.get("images", []) if "bufferView" in image
	]
	result["root_nodes"] = [document["nodes"][i].get("name") for i in document["scenes"][0]["nodes"]]
	result["root_node_transforms"] = [
		{key: document["nodes"][i][key] for key in ("translation", "rotation", "scale") if key in document["nodes"][i]}
		for i in document["scenes"][0]["nodes"]
	]
	result["skin_triangle_total"] = sum(result["meshes"][m.get("name")]["triangle_count"] for m in skin_meshes(document))
	result["mesh_node_count"] = len(skinned_nodes)
	result["seams"] = seam_check(document, binary)
	if compare_path:
		old_document, old_binary = read_glb(compare_path)
		result["body_vs_previous"] = compare_body(document, binary, old_document, old_binary)
	return result


def check_reimport(path, sex):
	"""Re-import into a fresh scene, count what Blender sees, and render clips."""
	bpy.ops.wm.read_factory_settings(use_empty=True)
	use_scratch_temp()
	bpy.ops.import_scene.gltf(filepath=path)
	armature = next(obj for obj in bpy.data.objects if obj.type == "ARMATURE")
	# Skinned meshes only: the importer adds an unskinned bone-display shape of its own.
	meshes = [obj for obj in bpy.data.objects if obj.type == "MESH" and any(m.type == "ARMATURE" for m in obj.modifiers)]
	result = {"action_names": sorted(action.name for action in bpy.data.actions), "meshes": {}}
	for obj in meshes:
		result["meshes"][obj.data.name] = {
			"triangle_count": triangle_count(obj.data),
			"max_influences": max_influences(obj.data),
			"materials": [m.name for m in obj.data.materials],
			"armature": next((m.object.name for m in obj.modifiers if m.type == "ARMATURE" and m.object), None),
		}
	result["bone_count"] = len(armature.data.bones)
	fps = bpy.context.scene.render.fps
	result["durations_s"] = {
		action.name: round((action.frame_range[1] - action.frame_range[0]) / fps, 4) for action in bpy.data.actions
	}
	hips = armature.data.bones[ROOT_BONE]
	result["hips_height_m"] = round((armature.matrix_world @ hips.head_local).z, 4)
	colour_for_preview(meshes)
	setup_preview_scene("OBJECT")
	parts = []
	for stem in PREVIEW_CLIPS:
		action = next((a for a in bpy.data.actions if a.name.startswith(stem)), None)
		if action is None:
			continue
		play_action(armature, action)
		start, end = action.frame_range
		bpy.context.scene.frame_set(int(round(start + (end - start) * PREVIEW_PHASE)))
		part = os.path.join(SCRATCH_DIR, "%s_clip_%s.png" % (sex, stem))
		render_png(part)
		parts.append(part)
	compose_side_by_side(parts, os.path.join(OUT_DIR, "player_%s_clips.png" % sex))
	result["dying_horizontal_travel_m"] = render_dying(armature, sex)
	return result


def render_dying(armature, sex):
	"""Render start/middle/end of the death clip; return each slide bone's max horizontal travel from frame 0."""
	action = next((a for a in bpy.data.actions if a.name.startswith(DYING_STEM)), None)
	if action is None:
		return None
	play_action(armature, action)
	start, end = int(round(action.frame_range[0])), int(round(action.frame_range[1]))
	travel = {}
	origin = {}
	for frame in range(start, end + 1):
		bpy.context.scene.frame_set(frame)
		for name in SLIDE_BONES:
			head = armature.matrix_world @ armature.pose.bones[name].head
			flat = Vector((head.x, head.y))
			origin.setdefault(name, flat)
			travel[name] = max(travel.get(name, 0.0), (flat - origin[name]).length)
	parts = []
	for phase in DYING_PHASES:
		bpy.context.scene.frame_set(int(round(start + (end - start) * phase)))
		part = os.path.join(SCRATCH_DIR, "%s_dying_%d.png" % (sex, int(phase * 100)))
		render_png(part)
		parts.append(part)
	compose_side_by_side(parts, os.path.join(OUT_DIR, "player_%s_dying.png" % sex))
	return {name: round(value, 4) for name, value in travel.items()}


def find_failures(report, file_check):
	expected = [clip["name"] for clip in report["clips"]]
	pieces = UNDERWEAR_PIECES[report["sex"]]
	expected_meshes = [BODY_NAME] + [under_name(piece) for piece in pieces] + pieces
	failures = []
	if file_check["mesh_node_count"] > MAX_SUBMESHES or len(file_check["meshes"]) > MAX_SUBMESHES:
		failures.append("more than %d meshes" % MAX_SUBMESHES)
	if file_check["skin_triangle_total"] != report["triangle_count"]:
		failures.append("skin meshes total %d triangles, body has %d" % (file_check["skin_triangle_total"], report["triangle_count"]))
	if file_check["seams"]["mismatched"] > 0:
		failures.append("%d seam positions differ in normal or weights" % file_check["seams"]["mismatched"])
	for stem, entry in report["deform_check"].items():
		if entry["max_pokes_with_hidden_removed"] > 0:
			failures.append("%s: skin pokes through with the hidden pieces removed" % stem)
	if sorted(file_check["animations"]) != sorted(expected):
		failures.append("animation names differ from the clip list")
	if sorted(file_check["meshes"]) != sorted(expected_meshes):
		failures.append("glTF meshes are %s" % sorted(file_check["meshes"]))
	if file_check["skins_used"] != [0]:
		failures.append("meshes do not all use skin 0")
	for name, entry in file_check["meshes"].items():
		if entry["max_influences"] > MAX_INFLUENCES or entry["has_joints_1"]:
			failures.append("%s: more than %d influences" % (name, MAX_INFLUENCES))
	if "source" not in report["doll_key"]:
		if any("morph" in entry for entry in file_check["meshes"].values()):
			failures.append("morph targets exported although the doll key was skipped")
	else:
		keyed = report["doll_key"]["meshes_with_key"]
		if BODY_NAME not in keyed:
			failures.append("the body has no %s key" % DOLL_KEY_NAME)
		for name, entry in file_check["meshes"].items():
			morph = entry.get("morph")
			if (morph is not None) != (name in keyed):
				failures.append("%s: morph target presence differs from the shape keys" % name)
			elif morph is not None:
				if morph["names"] != [DOLL_KEY_NAME] or morph["default_weights"] not in (None, [0.0], [0]):
					failures.append("%s: morph targets %s weights %s" % (name, morph["names"], morph["default_weights"]))
				for primitive in morph["primitives"]:
					if primitive["vertex_count"] != primitive["position_vertex_count"] or primitive["attributes"] != ["POSITION"]:
						failures.append("%s: morph target layout differs from the mesh" % name)
	previous = file_check.get("body_vs_previous")
	if previous is not None and not previous["normals_within_tolerance"]:
		failures.append("body differs from the previous glb")
	reimport = report["reimport_check"]
	if len(reimport["action_names"]) != len(expected):
		failures.append("re-import action count differs")
	for name, entry in reimport["meshes"].items():
		if entry["max_influences"] > MAX_INFLUENCES:
			failures.append("re-import %s shows more than %d influences" % (name, MAX_INFLUENCES))
		if name in file_check["meshes"] and entry["triangle_count"] != file_check["meshes"][name]["triangle_count"]:
			failures.append("re-import %s triangle count differs" % name)
	if report["rest_coverage"]["pokes"] > 0:
		failures.append("skin pokes through the garment in the bind pose")
	if not report["under_size_budget"]:
		failures.append("over the size budget")
	return failures


def main():
	global TARGET_TRIS, OUT_DIR, FITTED_DIR
	args = parse_args()
	TARGET_TRIS = args.target_tris
	OUT_DIR = os.path.abspath(args.out_dir)
	FITTED_DIR = os.path.join(OUT_DIR, "fitted")
	os.makedirs(OUT_DIR, exist_ok=True)
	os.makedirs(FITTED_DIR, exist_ok=True)
	os.makedirs(SCRATCH_DIR, exist_ok=True)
	glb_path = os.path.join(OUT_DIR, "player_%s.glb" % args.sex)
	for texture_size in TEXTURE_SIZES:
		report = {"sex": args.sex}
		armature, body_parts, pieces = build_scene(args.sex, report, texture_size, not args.no_doll_key)
		export_glb([armature] + body_parts + pieces, glb_path)
		report["file_bytes"] = os.path.getsize(glb_path)
		report["under_size_budget"] = report["file_bytes"] <= SIZE_BUDGET_BYTES
		if report["under_size_budget"]:
			break
		log("%s: %d bytes with a %d px texture, retrying smaller" % (args.sex, report["file_bytes"], texture_size))
	file_check = check_glb_file(glb_path, args.compare_body)
	for clip in report["clips"]:
		clip["duration_s"] = file_check["animations"].get(clip["name"])
		clip["frames"] = int(round(clip["duration_s"] * report["fps"])) + 1 if clip["duration_s"] is not None else None
	report["glb_check"] = file_check
	report["reimport_check"] = check_reimport(glb_path, args.sex)
	report["failures"] = find_failures(report, file_check)
	report_path = os.path.join(OUT_DIR, "player_%s.json" % args.sex)
	with open(report_path, "w", encoding="utf-8", newline="\n") as stream:
		json.dump(report, stream, indent="\t")
		stream.write("\n")
	log("%s: %d bytes, meshes %s, %d clips, failures: %s" % (
		args.sex, report["file_bytes"], sorted(file_check["meshes"]), len(report["clips"]),
		", ".join(report["failures"]) if report["failures"] else "none"))
	if report["failures"]:
		sys.exit(1)


if __name__ == "__main__":
	main()
