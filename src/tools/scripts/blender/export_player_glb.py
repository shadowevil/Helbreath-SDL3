"""Export one player .glb per sex from the Mixamo FBX rig and clips plus the Tripo underwear (Blender 5.2, headless).

Body decimated to ~8k tris with a neutral 'skin' material; underwear pieces fitted onto the bind-pose body,
skinned from it, textured with a desaturated off-white basecolor. Body faces under a garment become their own
mesh, body_under_<slot>, for the renderer to hide while that slot is worn. Every mesh has <= 4 normalised influences on
the one 65-bone skin; every clip is a named animation (the FBX file stem) with horizontal root travel removed. A clip
only the other sex has is adopted from its folder (adopt_action).
Re-imports the result, checks it, and writes player_<sex>.json plus small preview PNGs next to the .glb.

usage: blender -b --factory-startup -P src/tools/scripts/blender/export_player_glb.py -- --sex male
       [--compare-body <previous player_<sex>.glb>] [--out-dir <dir>] [--no-doll-key]
       [--zones-from <player_<sex>.glb>]
The doll pose's corrective shape key (working/player_renders/doll_pose/<sex>_doll_groin.npz) rides along as the
morph target doll_groin, weight 0, on every mesh it moves.
Every mesh carries cover zones (item_fit/zones.py: the _COVER_ZONE vertex attribute, faces split at zone borders).
--zones-from adds them to an already exported .glb instead of rebuilding it, and checks that its joints, inverse
binds, clips, morphs and triangles are unchanged.
"""

import argparse
import copy
import hashlib
import json
import math
import os
import struct
import sys
import tempfile

import bmesh
import bpy
import numpy
from mathutils import Matrix, Quaternion, Vector, geometry, kdtree
from mathutils.bvhtree import BVHTree

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from item_fit import glb as glb_io  # noqa: E402 (the package sits beside this script)
from item_fit import zones as cover_zones  # noqa: E402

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
	"picking_up", "gathering", "doll_pose",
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
# Clip -> replacement FBX stem, used when either sex has that file; the clip keeps its own name in the .glb.
# The melee swing is attack_melee2 (user 2026-11-11: "switch the attack to attack_melee2.fbx"). The running2 jog was
# tried and reverted (user 2026-11-10: "it feels... stiff").
CLIP_FILE_OVERRIDES = {"attack_melee": "attack_melee2"}
# A clip FBX only one sex has is adopted by the other (user 2026-11-11: "adoption is fine"): each bone keeps the source
# clip's rotation relative to its own rest pose in world space and the hips offset scales by the hip-height ratio.
# Measured: this rebuilds Mixamo's own male attack_melee from the female one within 0.1 mm; copying the local rotations
# raw misses by up to 10.6 cm (the rigs' rest orientations differ, forearms ~10 deg). True = the raw local copy.
ADOPT_RAW_LOCAL_COPY = False
OTHER_SEX = {"male": "female", "female": "male"}
LEG_SIDES = ("Left", "Right")
# The combat idle takes the 1999 sprite's space (user 2026-11-11: "The combat stance has a wide stance, we need to
# match that of the original sprite if possible so it takes up the same amount of space. Maybe adjusting the arms a bit
# to match the sprite as well"). Per frame the ankles' sideways gap scales by lateral_scale and their fore-aft gap by
# stagger_scale (both about their midpoint), the hips rise by one constant for the clip until the mean knee bend is
# knee_flex_deg, leg IK keeps the feet where they were sent, and each whole arm swings out from the body by
# arm_out_deg (left, right) about the facing axis at the shoulder; the rest of the upper body keeps its own motion.
# Values fitted 2026-11-11 so the model's silhouette at the game camera (pitch 27, px_per_metre) matches the sprite
# strips in working/player_renders/<sex>/stand_combat_*.png: height, leg spread south and east, arm reach south.
STANCE_RESHAPE_STEMS = {"stand_combat"}
COMBAT_STANCE = {
	"male": {"lateral_scale": 0.82, "stagger_scale": 0.46, "knee_flex_deg": 34.6, "arm_out_deg": (11.2, 11.2)},
	# the female sprite stands far narrower than the male one; the knee bend is held at its 15 deg floor (not locked)
	"female": {"lateral_scale": 0.26, "stagger_scale": 0.29, "knee_flex_deg": 15.0, "arm_out_deg": (4.5, 4.5)},
}
# Walk and run take the sprite's step (user 2026-11-11: "If possible, can we fix the stride so it matches that of the
# sprite version?"): each foot's fore-aft offset from its hip joint scales by the clip's factor (knees re-solved by leg
# IK, so a planted foot still tracks the ground at the new loop_metres), and the arms' swing scales the same way about
# the clip's mean arm pose. Fitted 2026-11-11 against the sprites' leg spread in the east strips (male / female fits:
# walk_peace 0.55 / 0.15, walk_combat 0.37 / 0.21, run 0.84 / 0.70); both sexes take the mean so they move alike (user
# 2026-11-11: "we want both the male and female to match relatively close"). The combat walk takes a middle stride
# instead, near the sprite's 3.7 steps/s (user 2026-11-11: "Scale lift + middle"; the 0.29 fit scurried at 5.9).
# Each foot's treadmill travel scales exactly by the factor, so a clip's loop_metres becomes the shipped value times
# its factor; walk 0.45 and combat walk 0.55 land near the sprite's 3.7 steps/s at game speed, the run at 0.77 ~3.5.
STRIDE_SCALE = {
	"male": {"walking_peace": 0.45, "walking_combat": 0.55, "running": 0.77},
	"female": {"walking_peace": 0.45, "walking_combat": 0.55, "running": 0.77},
}
STRIDE_ARM_BONES = ("Arm", "ForeArm")
# Source frames kept per clip (inclusive), cut after the other-sex mapping (measured 2026-11-11 on the female source):
# attack_melee2's weapon hand peaks on frame 26 of 1..69 (0.37); keeping 1..57 puts it at 0.45, the client's impact
# mark (coordinator 2026-11-11). picking_up keeps only the reach down and back up, 12..48 of 1..66 (wrist 0.78 m ->
# 0.23 m -> 0.77 m), so it reads at the 0.4 s pickup action (user 2026-11-11: "Trim and deepen").
CLIP_FRAME_TRIM = {"attack_melee": (1, 57), "picking_up": (12, 48)}
FRAME_EPSILON = 0.01
# The melee starts and ends at the combat stance's hips height, faded in over this share of the clip at each end, so
# the stand_combat <-> attack_melee crossfade has no hip dip (user 2026-11-11, after the stance was raised 11-15 cm).
HIPS_MEET = {"attack_melee": "stand_combat"}
HIPS_MEET_FADE = 0.25
# ...but never past this share of the leg's full length (the melee's wide start stance cannot reach the full height).
HIPS_RAISE_REACH = 0.98
# picking_up bends deeper until the reaching hand's knuckles are this high (m) at the lowest point: the hand reaches
# the ground near the feet (user 2026-11-11: "Trim and deepen").
DEEPEN_REACH = {"picking_up": 0.03}
# Spine pitch back (deg) per clip so the torso stands as upright as the sprite's (user 2026-11-11: "The female looks to
# be leaning forward more, where the original sprite does not"); measured hips-to-neck lean at the game camera's
# east view, sprite vs model.
# Measured 2026-11-11 (hips-to-head from vertical, east view, sprite / model before): stand_combat 4.5 / 20.1 male and
# 3.8 / 19.7 female after the stance reshape, walking_combat 6.6 / 19.0 and 7.3 / 20.0; walk and run do not lean more
# than their sprites, so they keep their posture. Both sexes lean alike, so both are straightened.
TORSO_UPRIGHT_DEG = {
	"male": {"stand_combat": 16.0, "walking_combat": 15.0},
	"female": {"stand_combat": 16.0, "walking_combat": 15.0},
}
# The hip raise is bisected in [0, this] metres for this many steps (well under a millimetre).
STANCE_RAISE_MAX_M = 0.3
STANCE_RAISE_STEPS = 30
# Leg IK keeps the hip-to-ankle distance this far (m) inside the leg's reach either way, so the knee never locks or folds.
IK_REACH_MARGIN_M = 0.001
# Below this |thigh x shin| (m^2) the leg counts as straight and the knee hinges about the shin's X axis.
IK_STRAIGHT_LEG = 1e-5
# Locomotion: the game moves the entity, so these always lose horizontal travel.
LOCOMOTION_STEMS = {"walking_peace", "walking_combat", "running"}
# Coordinator ruling 2026-11-10: the corpse stays on its tile, so these hold the hips' horizontal start
# position on every frame (vertical drop and rotation kept).
PINNED_STEMS = {"dying"}
# The hips end off their start while both feet stay put (measured 2026-11-11: picking_up ends 0.066 m forward, feet
# still): a lean, not travel, so the offset stays; stripping it slid both planted feet 0.066 m.
IN_PLACE_STEMS = {"picking_up"}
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
# The body's tangent-space normal map (src/tools/scripts/blender/body_normal/, the "clean B" bake) is drawn on this
# unwrap of the decimated body. The unwrap is re-run here and its UVs must hash to the map's json (re-run run_bake.py
# when the FBX, TARGET_TRIS or Blender changes). Settings as step1_bake.py.
BODY_NORMAL_MAP = "%s_normal_512"
BODY_UV_NAME = "UVMap"
BODY_UNWRAP_ANGLE_DEG = 66.0
BODY_UNWRAP_MARGIN = 4 / 512
BODY_UV_HASH_DECIMALS = 5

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
DEFORM_CHECK_CLIPS = ["stand_peace", "walking_peace", "running", "attack_melee", "dying", "picking_up", "gathering", "doll_pose"]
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
	# Add cover zones to this exported glb (written to --out-dir) instead of rebuilding from the FBX sources.
	parser.add_argument("--zones-from", default=None)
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


def body_map_paths(sex):
	stem = os.path.join(SOURCE_DIR, sex, BODY_NORMAL_MAP % sex)
	return stem + ".png", stem + ".json"


def unwrap_body(body, sex):
	"""UV-unwrap the decimated body as the normal-map bake did, and refuse a body whose UVs the map does not fit."""
	image_path, json_path = body_map_paths(sex)
	for path in (image_path, json_path):
		if not os.path.isfile(path):
			raise RuntimeError("%s: missing %s (run body_normal/run_bake.py)" % (sex, path))
	with open(json_path, "r", encoding="utf-8") as stream:
		expected = json.load(stream)["uv_sha256"]
	body.data.uv_layers.new(name=BODY_UV_NAME)
	make_active([body])
	bpy.ops.object.mode_set(mode="EDIT")
	bpy.ops.mesh.select_all(action="SELECT")
	bpy.ops.uv.smart_project(angle_limit=math.radians(BODY_UNWRAP_ANGLE_DEG), island_margin=BODY_UNWRAP_MARGIN,
	                         margin_method="FRACTION")
	bpy.ops.object.mode_set(mode="OBJECT")
	uv = numpy.empty(len(body.data.loops) * 2, numpy.float64)
	body.data.uv_layers[BODY_UV_NAME].data.foreach_get("uv", uv)
	actual = hashlib.sha256(numpy.round(uv.reshape(-1, 2), BODY_UV_HASH_DECIMALS).astype(numpy.float32).tobytes()).hexdigest()
	if actual != expected:
		raise RuntimeError("%s: the body's UVs hash %s, the normal map expects %s (re-run body_normal/run_bake.py)" % (
			sex, actual, expected))
	return image_path


def apply_skin_material(body, normal_map_path):
	material = bpy.data.materials.new(SKIN_MATERIAL)
	bsdf = material.node_tree.nodes.get("Principled BSDF")
	bsdf.inputs["Base Color"].default_value = SKIN_COLOR
	bsdf.inputs["Roughness"].default_value = SKIN_ROUGHNESS
	material.diffuse_color = SKIN_COLOR
	# Image Texture (Non-Color) -> Normal Map (tangent space, the body's UVs) -> BSDF Normal: the glTF exporter writes it
	# as the material's normalTexture
	nodes = material.node_tree.nodes
	image = bpy.data.images.load(normal_map_path)
	image.colorspace_settings.name = "Non-Color"
	texture = nodes.new("ShaderNodeTexImage")
	texture.image = image
	normal_node = nodes.new("ShaderNodeNormalMap")
	normal_node.space = "TANGENT"
	normal_node.uv_map = BODY_UV_NAME
	material.node_tree.links.new(texture.outputs["Color"], normal_node.inputs["Color"])
	material.node_tree.links.new(normal_node.outputs["Normal"], bsdf.inputs["Normal"])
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
	if stem in STATIC_STEMS or stem in IN_PLACE_STEMS:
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


def adopt_action(source_armature, source_action, armature, stem):
	"""Rebuild another sex's clip on this rig: per frame, every keyed bone takes the source bone's world rotation
	relative to its rest, applied to this rig's rest; the hips offset from rest scales by the hip-height ratio. Each
	foot then follows the source foot's offset from its rest (scaled the same) by two-bone leg IK, so a planted foot
	stays planted on legs of other proportions. Returns the new action (keys on every frame, rotation plus hips
	location) and its stats."""
	source_bag = channelbag(source_action)
	keyed = {curve.data_path.split('"')[1] for curve in source_bag.fcurves if curve.data_path.startswith("pose.bones")}
	source_world = source_armature.matrix_world
	target_world_inverse = armature.matrix_world.inverted()
	source_bones = source_armature.data.bones
	target_bones = armature.data.bones
	source_hips = source_world @ source_bones[ROOT_BONE].head_local
	target_hips = armature.matrix_world @ target_bones[ROOT_BONE].head_local
	ratio = target_hips.z / source_hips.z
	rest_offsets = {}
	for bone in target_bones:
		source_rest = (source_world @ source_bones[bone.name].matrix_local).to_quaternion()
		target_rest = (armature.matrix_world @ bone.matrix_local).to_quaternion()
		rest_offsets[bone.name] = source_rest.inverted() @ target_rest
	play_action(source_armature, source_action)
	start, end = (int(round(value)) for value in source_action.frame_range)
	frames = list(range(start, end + 1))
	sampled = []
	for frame in frames:
		bpy.context.scene.frame_set(frame)
		sampled.append({pose.name: source_world @ pose.matrix for pose in source_armature.pose.bones})
	action = bpy.data.actions.new(stem)
	play_action(armature, action)
	order = [bone for bone in target_bones if bone.parent is None]
	for bone in order:
		order.extend(bone.children)
	rest_relative = {bone.name: bone.matrix_local if bone.parent is None else bone.parent.matrix_local.inverted() @ bone.matrix_local
		for bone in target_bones}
	previous = {}
	stats = {"ik_clamped_frames": 0, "ik_max_knee_shift_m": 0.0}
	for frame, source_pose in zip(frames, sampled):
		rotations = {name: (target_world_inverse @ source_pose[name]).to_quaternion() @ rest_offsets[name] for name in keyed}
		hips = target_world_inverse @ (target_hips + (source_pose[ROOT_BONE].translation - source_hips) * ratio)
		posed = pose_chain(order, rest_relative, rotations, hips)
		for side in LEG_SIDES:
			foot = "mixamorig:%sFoot" % side
			source_offset = source_pose[foot].translation - source_world @ source_bones[foot].head_local
			goal = target_world_inverse @ (armature.matrix_world @ target_bones[foot].head_local + source_offset * ratio)
			clamped, knee_shift = plant_leg(posed, rotations, side, goal)
			stats["ik_clamped_frames"] += int(clamped)
			stats["ik_max_knee_shift_m"] = max(stats["ik_max_knee_shift_m"], knee_shift)
		posed = pose_chain(order, rest_relative, rotations, hips)
		for bone in order:
			if bone.name not in keyed:
				continue
			parent = Matrix.Identity(4) if bone.parent is None else posed[bone.parent.name]
			basis_location, basis_rotation, _ = (rest_relative[bone.name].inverted() @ parent.inverted() @ posed[bone.name]).decompose()
			# Neighbouring keys stay on one hemisphere so interpolation never takes the long way round.
			if bone.name in previous and previous[bone.name].dot(basis_rotation) < 0.0:
				basis_rotation.negate()
			previous[bone.name] = basis_rotation
			pose_bone = armature.pose.bones[bone.name]
			pose_bone.rotation_mode = "QUATERNION"
			pose_bone.rotation_quaternion = basis_rotation
			pose_bone.keyframe_insert("rotation_quaternion", frame=frame)
			if bone.parent is None:
				pose_bone.location = basis_location
				pose_bone.keyframe_insert("location", frame=frame)
	armature.animation_data.action = None
	for pose_bone in armature.pose.bones:
		pose_bone.location = (0.0, 0.0, 0.0)
		pose_bone.rotation_quaternion = (1.0, 0.0, 0.0, 0.0)
	stats["hips_ratio"] = round(ratio, 4)
	stats["ik_max_knee_shift_m"] = round(stats["ik_max_knee_shift_m"], 4)
	return action, stats


def pose_chain(order, rest_relative, rotations, hips):
	"""Armature-space pose matrices: keyed bones take their rotation, the rest follow their parent; the hips sit at hips."""
	posed = {}
	for bone in order:
		parent = Matrix.Identity(4) if bone.parent is None else posed[bone.parent.name]
		chained = parent @ rest_relative[bone.name]
		location = hips if bone.parent is None else chained.translation
		rotation = rotations.get(bone.name, chained.to_quaternion())
		posed[bone.name] = Matrix.Translation(location) @ rotation.to_matrix().to_4x4()
	return posed


def plant_leg(posed, rotations, side, goal):
	"""Two-bone IK: turn the thigh and shin so the foot reaches goal, keeping the knee on its side of the bend plane;
	the foot keeps its own rotation. Returns (goal out of reach, knee shift in m)."""
	thigh, shin = "mixamorig:%sUpLeg" % side, "mixamorig:%sLeg" % side
	hip = posed[thigh].translation
	knee = posed[shin].translation
	ankle = posed["mixamorig:%sFoot" % side].translation
	upper = (knee - hip).length
	lower = (ankle - knee).length
	reach = goal - hip
	distance = min(max(reach.length, abs(upper - lower) + IK_REACH_MARGIN_M), upper + lower - IK_REACH_MARGIN_M)
	clamped = distance != reach.length
	bend = (knee - hip).cross(ankle - knee)
	if bend.length < IK_STRAIGHT_LEG:
		# a straight leg names no bend plane: the knee hinges about the shin's own X axis
		bend = posed[shin].to_3x3().col[0]
	bend.normalize()
	cosine = (upper * upper + distance * distance - lower * lower) / (2.0 * upper * distance)
	angle = math.acos(min(1.0, max(-1.0, cosine)))
	aim = reach.normalized()
	options = [hip + (Quaternion(bend, sign * angle) @ aim) * upper for sign in (1.0, -1.0)]
	new_knee = min(options, key=lambda point: (point - knee).length)
	turn_thigh = (knee - hip).rotation_difference(new_knee - hip)
	turn_shin = (turn_thigh @ (ankle - knee)).rotation_difference(hip + aim * distance - new_knee)
	rotations[thigh] = turn_thigh @ rotations[thigh]
	rotations[shin] = turn_shin @ turn_thigh @ rotations[shin]
	return clamped, (new_knee - knee).length


def knee_flex_deg(upper, lower, distance):
	"""The knee's bend from straight for a hip-to-ankle distance on a leg of these segment lengths."""
	cosine = (upper * upper + lower * lower - distance * distance) / (2.0 * upper * lower)
	return 180.0 - math.degrees(math.acos(min(1.0, max(-1.0, cosine))))


def action_poses(action, armature, names):
	"""Every frame's armature-space pose of the action on armature (one key per frame), plus the curves of names
	(rotation, and location for the root) for write_action_poses. Raises when a curve of names lacks a key per frame."""
	bag = channelbag(action)
	bones = armature.data.bones
	order = [bone for bone in bones if bone.parent is None]
	for bone in order:
		order.extend(bone.children)
	rest_relative = {bone.name: bone.matrix_local if bone.parent is None else bone.parent.matrix_local.inverted() @ bone.matrix_local
		for bone in bones}
	start, end = (int(round(value)) for value in action.frame_range)
	frames = list(range(start, end + 1))
	rotation_curves = {}
	location_curves = {}
	for bone in bones:
		path = 'pose.bones["%s"]' % bone.name
		rotation_curves[bone.name] = [bag.fcurves.find(path + ".rotation_quaternion", index=axis) for axis in range(4)]
		location_curves[bone.name] = [bag.fcurves.find(path + ".location", index=axis) for axis in range(3)]
	for name in names:
		curves = rotation_curves[name] + (location_curves[name] if name == ROOT_BONE else [])
		if any(curve is None or len(curve.keyframe_points) != len(frames) for curve in curves):
			raise RuntimeError("%s: %s needs a key on every frame" % (action.name, name))
	poses = []
	for frame in frames:
		posed = {}
		for bone in order:
			rotation = Quaternion([curve.evaluate(frame) for curve in rotation_curves[bone.name]]) \
				if rotation_curves[bone.name][0] is not None else Quaternion()
			location = Vector([curve.evaluate(frame) for curve in location_curves[bone.name]]) \
				if location_curves[bone.name][0] is not None else Vector()
			parent = Matrix.Identity(4) if bone.parent is None else posed[bone.parent.name]
			posed[bone.name] = parent @ rest_relative[bone.name] @ Matrix.Translation(location) @ rotation.normalized().to_matrix().to_4x4()
		poses.append(posed)
	return {"order": order, "rest_relative": rest_relative, "poses": poses, "names": names,
		"rotation_curves": rotation_curves, "location_curves": location_curves, "bones": bones}


def write_action_poses(chain, finals):
	"""Rewrite the keys of chain["names"] so each frame shows finals[frame index] (armature-space poses)."""
	bones = chain["bones"]
	rest_relative = chain["rest_relative"]
	for index, final in enumerate(finals):
		for name in chain["names"]:
			bone = bones[name]
			parent = Matrix.Identity(4) if bone.parent is None else final[bone.parent.name]
			location, rotation, _ = (rest_relative[name].inverted() @ parent.inverted() @ final[name]).decompose()
			curves = chain["rotation_curves"][name]
			if Quaternion([curve.keyframe_points[index].co[1] for curve in curves]).dot(rotation) < 0.0:
				rotation.negate()
			values = list(zip(curves, rotation))
			if name == ROOT_BONE:
				values += list(zip(chain["location_curves"][name], location))
			for curve, value in values:
				point = curve.keyframe_points[index]
				point.co[1] = value
				# re-derived from the new neighbours on update(), so no handle overshoots between keys
				point.handle_left_type = "AUTO_CLAMPED"
				point.handle_right_type = "AUTO_CLAMPED"
	for name in chain["names"]:
		for curve in chain["rotation_curves"][name] + (chain["location_curves"][name] if name == ROOT_BONE else []):
			curve.update()


def leg_names():
	return [("mixamorig:%sUpLeg" % side, "mixamorig:%sLeg" % side, "mixamorig:%sFoot" % side) for side in LEG_SIDES]


def swing_arm(rotations, chain, side, degrees):
	"""Turn one whole arm (upper arm and everything below it) out from the body about the facing axis at the shoulder."""
	if degrees == 0.0:
		return
	# the rig faces -Y: the left arm (+X) swings out about -Y, the right arm about +Y
	axis = Vector((0.0, -1.0, 0.0)) if side == "Left" else Vector((0.0, 1.0, 0.0))
	turn = Quaternion(axis, math.radians(degrees))
	top = chain["bones"]["mixamorig:%sArm" % side]
	for bone in [top] + list(top.children_recursive):
		rotations[bone.name] = turn @ rotations[bone.name]


def reshape_stance(action, armature, shape):
	"""Re-stand a standing clip in place to shape (COMBAT_STANCE): rewrites the hips location, both legs' thigh, shin
	and foot rotations and both upper arms; every other key is untouched. Returns its stats."""
	legs = leg_names()
	arms = ["mixamorig:%sArm" % side for side in LEG_SIDES]
	chain = action_poses(action, armature, [ROOT_BONE] + [name for leg in legs for name in leg] + arms)
	order, rest_relative = chain["order"], chain["rest_relative"]
	upright = Vector((0.0, 0.0, 1.0))
	lateral, forward = 0, 1  # X and Y: the rig is baked to face -Y with Z up
	targets = []
	for posed in chain["poses"]:
		ankles = [posed[foot].translation.copy() for _, _, foot in legs]
		middle = (ankles[0] + ankles[1]) / 2.0
		goals = []
		for ankle in ankles:
			goal = ankle.copy()
			goal[lateral] = middle[lateral] + (ankle[lateral] - middle[lateral]) * shape["lateral_scale"]
			goal[forward] = middle[forward] + (ankle[forward] - middle[forward]) * shape["stagger_scale"]
			goals.append(goal)
		targets.append((ankles, goals))
	first = chain["poses"][0]
	segment = {thigh: ((first[shin].translation - first[thigh].translation).length, (first[foot].translation - first[shin].translation).length)
		for thigh, shin, foot in legs}

	def mean_flex(raise_m):
		total = 0.0
		for posed, (_, goals) in zip(chain["poses"], targets):
			for (thigh, _, _), goal in zip(legs, goals):
				upper, lower = segment[thigh]
				total += knee_flex_deg(upper, lower, (goal - posed[thigh].translation - upright * raise_m).length)
		return total / (len(chain["poses"]) * len(legs))

	low, high = 0.0, STANCE_RAISE_MAX_M
	for _ in range(STANCE_RAISE_STEPS):
		middle_raise = (low + high) / 2.0
		if mean_flex(middle_raise) > shape["knee_flex_deg"]:
			low = middle_raise
		else:
			high = middle_raise
	raise_m = (low + high) / 2.0
	gap = lambda points, axis: abs(points[0][axis] - points[1][axis])
	stats = {"hips_raise_m": round(raise_m, 4), "knee_flex_mean_deg_before": round(mean_flex(0.0), 1),
		"knee_flex_mean_deg_after": round(mean_flex(raise_m), 1),
		"ankle_gap_sideways_m": [round(gap(targets[0][0], lateral), 4), round(gap(targets[0][1], lateral), 4)],
		"ankle_gap_fore_aft_m": [round(gap(targets[0][0], forward), 4), round(gap(targets[0][1], forward), 4)],
		"arm_out_deg": list(shape["arm_out_deg"]), "ik_clamped_frames": 0}
	finals = []
	for posed, (_, goals) in zip(chain["poses"], targets):
		rotations = {name: matrix.to_quaternion() for name, matrix in posed.items()}
		for side, degrees in zip(LEG_SIDES, shape["arm_out_deg"]):
			swing_arm(rotations, chain, side, degrees)
		hips = posed[ROOT_BONE].translation + upright * raise_m
		raised = pose_chain(order, rest_relative, rotations, hips)
		for side, goal in zip(LEG_SIDES, goals):
			clamped, _ = plant_leg(raised, rotations, side, goal)
			stats["ik_clamped_frames"] += int(clamped)
		finals.append(pose_chain(order, rest_relative, rotations, hips))
	write_action_poses(chain, finals)
	return stats


def scale_stride(action, armature, scale):
	"""Shorten (or lengthen) a walk or run's step in place (STRIDE_SCALE): each ankle's fore-aft offset from its hip joint
	scales, the knees re-solve by leg IK, and the upper and lower arms' swing scales about their mean pose. Returns stats."""
	legs = leg_names()
	arm_bones = ["mixamorig:%s%s" % (side, part) for side in LEG_SIDES for part in STRIDE_ARM_BONES]
	chain = action_poses(action, armature, [name for leg in legs for name in leg] + arm_bones)
	order, rest_relative = chain["order"], chain["rest_relative"]
	forward, up = 1, 2  # Y and Z: the rig is baked to face -Y with Z up
	stats = {"scale": scale, "ik_clamped_frames": 0}
	# the foot's lift above its lowest point scales too, so a short step does not lift the knee high (user 2026-11-11:
	# "Scale lift + middle")
	# The lift is the foot's lowest point (ankle or ball) above its own floor, so lowering the ankle never pushes a
	# pitched-down toe through the ground.
	toes = {foot: foot.replace("Foot", "ToeBase") for _, _, foot in legs}
	floors = {name: min(posed[name].translation[up] for posed in chain["poses"]) for _, _, foot in legs for name in (foot, toes[foot])}
	finals = []
	for posed in chain["poses"]:
		rotations = {name: matrix.to_quaternion() for name, matrix in posed.items()}
		hips = posed[ROOT_BONE].translation
		for side, (thigh, _, foot) in zip(LEG_SIDES, legs):
			goal = posed[foot].translation.copy()
			goal[forward] = posed[thigh].translation[forward] + (goal[forward] - posed[thigh].translation[forward]) * scale
			lift = min(goal[up] - floors[foot], posed[toes[foot]].translation[up] - floors[toes[foot]])
			goal[up] -= max(0.0, lift) * (1.0 - scale)
			clamped, _ = plant_leg(posed, rotations, side, goal)
			stats["ik_clamped_frames"] += int(clamped)
			posed = pose_chain(order, rest_relative, rotations, hips)
		finals.append(posed)
	# arm swing: each arm bone's local rotation eases toward the clip's mean local rotation by the same factor
	local_poses = []
	for final in finals:
		local_poses.append({bone.name: rest_relative[bone.name].inverted() @
			(final[bone.name] if bone.parent is None else final[bone.parent.name].inverted() @ final[bone.name]) for bone in order})
	for name in arm_bones:
		rotations = [local[name].to_quaternion() for local in local_poses]
		mean = Quaternion((0.0, 0.0, 0.0, 0.0))
		for rotation in rotations:
			mean += rotation if rotation.dot(rotations[0]) >= 0.0 else -rotation
		mean.normalize()
		for local, rotation in zip(local_poses, rotations):
			if rotation.dot(mean) < 0.0:
				rotation.negate()
			local[name] = Matrix.Translation(local[name].translation) @ mean.slerp(rotation, scale).to_matrix().to_4x4()
	finals = []
	for local in local_poses:
		final = {}
		for bone in order:
			parent = Matrix.Identity(4) if bone.parent is None else final[bone.parent.name]
			final[bone.name] = parent @ rest_relative[bone.name] @ local[bone.name]
		finals.append(final)
	write_action_poses(chain, finals)
	return stats


def trim_action(action, first, last):
	"""Keep source frames first..last (inclusive) of every curve, moved back so the clip still starts on its old first
	frame. Returns the frames kept."""
	start = action.frame_range[0]
	shift = first - start
	for curve in channelbag(action).fcurves:
		points = curve.keyframe_points
		for index in reversed(range(len(points))):
			if not first - FRAME_EPSILON <= points[index].co[0] <= last + FRAME_EPSILON:
				points.remove(points[index])
		for point in points:
			point.co[0] -= shift
			point.handle_left[0] -= shift
			point.handle_right[0] -= shift
		curve.update()
	return last - first + 1


def smoothstep(value):
	value = min(1.0, max(0.0, value))
	return value * value * (3.0 - 2.0 * value)


def raise_hips(action, armature, offsets):
	"""Move the hips up (or down) by offsets[frame index] metres while leg IK keeps both feet where they were."""
	legs = leg_names()
	chain = action_poses(action, armature, [ROOT_BONE] + [name for leg in legs for name in leg])
	order, rest_relative = chain["order"], chain["rest_relative"]
	clamped_frames = 0
	capped = 0.0
	finals = []
	for posed, offset in zip(chain["poses"], offsets):
		rotations = {name: matrix.to_quaternion() for name, matrix in posed.items()}
		# a raise stops where a leg would straighten past HIPS_RAISE_REACH of its length, so the feet never leave the floor
		for thigh, shin, foot in legs:
			reach = HIPS_RAISE_REACH * ((posed[shin].translation - posed[thigh].translation).length
				+ (posed[foot].translation - posed[shin].translation).length)
			gap = posed[foot].translation - posed[thigh].translation
			room = gap.z * gap.z - gap.length_squared + reach * reach
			limit = gap.z + math.sqrt(room) if room > 0.0 else 0.0
			if offset > limit:
				capped = max(capped, offset - max(0.0, limit))
				offset = max(0.0, limit)
		hips = posed[ROOT_BONE].translation + Vector((0.0, 0.0, offset))
		moved = pose_chain(order, rest_relative, rotations, hips)
		for side, (_, _, foot) in zip(LEG_SIDES, legs):
			clamped, _ = plant_leg(moved, rotations, side, posed[foot].translation)
			clamped_frames += int(clamped)
		finals.append(pose_chain(order, rest_relative, rotations, hips))
	write_action_poses(chain, finals)
	return clamped_frames, capped


def hips_heights(action, armature):
	chain = action_poses(action, armature, [])
	return [posed[ROOT_BONE].translation.z for posed in chain["poses"]]


def meet_hips(action, armature, target_z):
	"""Fade the clip's first and last hips height to target_z (the stance it blends from and back to), over
	HIPS_MEET_FADE of the clip at each end; feet stay planted. Returns stats."""
	heights = hips_heights(action, armature)
	count = len(heights)
	start_gap = target_z - heights[0]
	end_gap = target_z - heights[-1]
	offsets = []
	for index in range(count):
		phase = index / max(1, count - 1)
		offsets.append(start_gap * (1.0 - smoothstep(phase / HIPS_MEET_FADE))
			+ end_gap * smoothstep((phase - (1.0 - HIPS_MEET_FADE)) / HIPS_MEET_FADE))
	clamped, capped = raise_hips(action, armature, offsets)
	return {"start_gap_m": round(start_gap, 4), "end_gap_m": round(end_gap, 4), "ik_clamped_frames": clamped,
		"raise_short_by_m": round(capped, 4)}


def deepen_reach(action, armature, knuckle_target_m):
	"""Lower the hips in proportion to how far the clip already crouches, so the lowest hand's knuckles reach
	knuckle_target_m above the floor at the deepest frame; feet stay planted. Returns stats."""
	chain = action_poses(action, armature, [])
	knuckles = [min(posed["mixamorig:%sHandMiddle1" % side].translation.z for side in LEG_SIDES) for posed in chain["poses"]]
	heights = [posed[ROOT_BONE].translation.z for posed in chain["poses"]]
	drop = max(0.0, min(knuckles) - knuckle_target_m)
	top = max(heights)
	deepest = max(top - height for height in heights)
	offsets = [-drop * (top - height) / deepest if deepest > 0.0 else 0.0 for height in heights]
	clamped, _ = raise_hips(action, armature, offsets)
	return {"hips_drop_m": round(drop, 4), "knuckle_low_m_before": round(min(knuckles), 4), "ik_clamped_frames": clamped}


def straighten_torso(action, armature, degrees):
	"""Pitch the spine (and everything above it) back by degrees about the rig's sideways axis at the spine's root,
	every frame, so a forward-leaning clip stands as upright as its sprite; hips and legs are untouched."""
	spine = "mixamorig:Spine"
	chain = action_poses(action, armature, [spine])
	order, rest_relative = chain["order"], chain["rest_relative"]
	# the rig faces -Y: a turn about +X tips the top forward, so straightening turns about -X
	turn = Quaternion(Vector((-1.0, 0.0, 0.0)), math.radians(degrees))
	top = chain["bones"][spine]
	finals = []
	for posed in chain["poses"]:
		rotations = {name: matrix.to_quaternion() for name, matrix in posed.items()}
		for bone in [top] + list(top.children_recursive):
			rotations[bone.name] = turn @ rotations[bone.name]
		finals.append(pose_chain(order, rest_relative, rotations, posed[ROOT_BONE].translation))
	write_action_poses(chain, finals)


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


def fbx_stems(folder):
	return {os.path.splitext(name)[0] for name in os.listdir(folder) if name.lower().endswith(".fbx")}


def build_scene(sex, report, texture_size, doll_key=True):
	source_dir = os.path.join(SOURCE_DIR, sex)
	other_dir = os.path.join(SOURCE_DIR, OTHER_SEX[sex])
	present = fbx_stems(source_dir)
	other_present = fbx_stems(other_dir)
	clip_paths = {}
	adopted = set()
	for stem in CLIP_STEMS:
		for file_stem in [CLIP_FILE_OVERRIDES.get(stem), stem]:
			if file_stem in present:
				clip_paths[stem] = os.path.join(source_dir, file_stem + ".fbx")
			elif file_stem in other_present:
				clip_paths[stem] = os.path.join(other_dir, file_stem + ".fbx")
				adopted.add(stem)
			else:
				continue
			break
	report["clips_missing"] = [stem for stem in CLIP_STEMS if stem not in clip_paths]
	report["clip_files"] = {stem: os.path.relpath(clip_paths[stem], source_dir).replace("\\", "/") for stem in CLIP_STEMS if stem in clip_paths}
	used = {os.path.splitext(os.path.basename(path))[0] for stem, path in clip_paths.items() if stem not in adopted}
	report["files_unused"] = sorted(present - used - {BASE_STEM})
	report["clips_adopted"] = {}
	clips = [stem for stem in CLIP_STEMS if stem in clip_paths]
	own_clips = [os.path.splitext(os.path.basename(clip_paths[stem]))[0] for stem in clips if stem not in adopted]
	if BASE_STEM not in present and not own_clips:
		raise RuntimeError("%s: no %s.fbx and no clip of its own to take the mesh from" % (source_dir, BASE_STEM))
	base_stem = BASE_STEM if BASE_STEM in present else own_clips[0]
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
	# before split_body, so the body and every body_under_* piece share the one atlas
	normal_map_path = unwrap_body(body, sex)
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
	apply_skin_material(body, normal_map_path)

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
	stance_hips = {}
	for stem in clips:
		objects, actions = import_fbx(clip_paths[stem], True)
		clip_armature = next(obj for obj in objects if obj.type == "ARMATURE")
		clip_heads = bone_world_heads(clip_armature)
		if set(clip_heads) != set(base_heads):
			raise RuntimeError("%s/%s: bone names differ from the mesh source" % (sex, stem))
		action = actions[0]
		for extra in actions[1:]:
			bpy.data.actions.remove(extra)
		if stem not in adopted:
			rest_mismatch = max(rest_mismatch, max((clip_heads[n] - base_heads[n]).length for n in base_heads))
		elif not ADOPT_RAW_LOCAL_COPY:
			source_action = action
			action, stats = adopt_action(clip_armature, source_action, armature, stem)
			bpy.data.actions.remove(source_action)
			report["clips_adopted"][stem] = {"from": report["clip_files"][stem], "mapping": "rest_relative", **stats}
		else:
			report["clips_adopted"][stem] = {"from": report["clip_files"][stem], "mapping": "raw_local_copy"}
		delete_objects(objects)
		action.name = stem
		action.use_fake_user = True
		if stem in CLIP_FRAME_TRIM:
			report.setdefault("clips_trimmed", {})[stem] = {"source_frames_kept": list(CLIP_FRAME_TRIM[stem]),
				"frames": trim_action(action, *CLIP_FRAME_TRIM[stem])}
		removed = strip_root_travel(action, stem, rest_rotation)
		if stem in STANCE_RESHAPE_STEMS:
			report.setdefault("stance_reshaped", {})[stem] = reshape_stance(action, armature, COMBAT_STANCE[sex])
		if STRIDE_SCALE[sex].get(stem, 1.0) != 1.0:
			report.setdefault("stride_scaled", {})[stem] = scale_stride(action, armature, STRIDE_SCALE[sex][stem])
		if stem in DEEPEN_REACH:
			report.setdefault("reach_deepened", {})[stem] = deepen_reach(action, armature, DEEPEN_REACH[stem])
		if stem in HIPS_MEET and HIPS_MEET[stem] in stance_hips:
			report.setdefault("hips_met", {})[stem] = meet_hips(action, armature, stance_hips[HIPS_MEET[stem]])
		if TORSO_UPRIGHT_DEG[sex].get(stem, 0.0) != 0.0:
			straighten_torso(action, armature, TORSO_UPRIGHT_DEG[sex][stem])
			report.setdefault("torso_straightened_deg", {})[stem] = TORSO_UPRIGHT_DEG[sex][stem]
		if stem in HIPS_MEET.values():
			heights = hips_heights(action, armature)
			stance_hips[stem] = sum(heights) / len(heights)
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
		export_tangents=True, # MikkTSpace, for the body's normal map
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


# ---- cover zones ----

# glTF primitive mode 4 = triangle list (the exporter writes nothing else)
GLTF_TRIANGLES = 4
# index component type by vertex count: u16 holds up to this many vertices
U16_VERTEX_LIMIT = 65535


def triangle_primitives(document):
	"""(mesh index, primitive) for every triangle-list primitive."""
	for mesh_index, mesh in enumerate(document["meshes"]):
		for primitive in mesh["primitives"]:
			if primitive.get("mode", GLTF_TRIANGLES) != GLTF_TRIANGLES or "indices" not in primitive:
				raise RuntimeError("mesh %s: only indexed triangle lists are zoned" % mesh.get("name"))
			yield mesh_index, primitive


def primitive_triangles(document, binary, primitive):
	return glb_io.accessor_array(document, binary, primitive["indices"]).reshape(-1, 3).astype(numpy.int64)


def zone_faces(document, binary):
	"""Per primitive (keyed by id()): its face zone ids. Skin meshes by bone and height band, the rest by the
	nearest body face. Returns (zones by primitive, landmarks)."""
	names = glb_io.skin_joint_names(document)
	node_matrices = glb_io.node_globals(document)
	joints = cover_zones.joint_positions(names, [node_matrices[j] for j in document["skins"][0]["joints"]])
	skin_ids = {id(mesh) for mesh in skin_meshes(document)}
	body = next(mesh for mesh in document["meshes"] if mesh.get("name") == BODY_NAME)
	body_positions = glb_io.accessor_array(document, binary, body["primitives"][0]["attributes"]["POSITION"])
	marks = cover_zones.body_landmarks(joints, body_positions.astype(numpy.float64))
	result = {}
	centroids = []
	body_zones = []
	others = []
	for mesh_index, primitive in triangle_primitives(document):
		triangles = primitive_triangles(document, binary, primitive)
		positions = glb_io.accessor_array(document, binary, primitive["attributes"]["POSITION"]).astype(numpy.float64)
		if id(document["meshes"][mesh_index]) not in skin_ids:
			others.append((primitive, positions[triangles].mean(1)))
			continue
		attributes = primitive["attributes"]
		zones = cover_zones.body_face_zones(
			positions,
			glb_io.accessor_array(document, binary, attributes["JOINTS_0"]).astype(numpy.int64),
			glb_io.accessor_array(document, binary, attributes["WEIGHTS_0"]).astype(numpy.float64),
			triangles, names, joints, marks)
		result[id(primitive)] = zones
		centroids.append(positions[triangles].mean(1))
		body_zones.append(zones)
	centroids = numpy.concatenate(centroids)
	body_zones = numpy.concatenate(body_zones)
	for primitive, face_centroids in others:
		result[id(primitive)] = cover_zones.nearest_face_zones(face_centroids, centroids, body_zones)
	return result, marks


def write_cover_zones(source_path, out_path):
	"""Rewrite a player glb with _COVER_ZONE on every vertex: each triangle primitive's vertices are split where
	its faces' zones differ; every other accessor (inverse binds, clips, images) is copied byte for byte."""
	document, binary = glb_io.read_glb(source_path)
	for _mesh, primitive in triangle_primitives(document):
		if cover_zones.ATTRIBUTE in primitive["attributes"]:
			raise RuntimeError("%s already carries %s" % (source_path, cover_zones.ATTRIBUTE))
	face_zones, marks = zone_faces(document, binary)
	out = copy.deepcopy(document)
	out["bufferViews"] = []
	out["accessors"] = []
	writer = glb_io.builder(out)
	split_accessors = set()
	for _mesh, primitive in triangle_primitives(document):
		split_accessors.update(primitive["attributes"].values())
		split_accessors.add(primitive["indices"])
		for target in primitive.get("targets", []):
			split_accessors.update(target.values())
	remap = {}
	for index in range(len(document["accessors"])):
		if index not in split_accessors:
			remap[index] = writer.copy_accessor(document, binary, index)
	report = {"zones": list(cover_zones.ZONES), "landmarks_m": {k: round(v, 4) for k, v in marks.items() if isinstance(v, float)},
		"meshes": {}}
	for (mesh_index, primitive), (_m, new_primitive) in zip(triangle_primitives(document), triangle_primitives(out)):
		triangles = primitive_triangles(document, binary, primitive)
		vertex_count = document["accessors"][primitive["attributes"]["POSITION"]]["count"]
		rows, new_triangles, vertex_zones = cover_zones.split_by_face_zone(triangles, face_zones[id(primitive)], vertex_count)
		new_primitive["attributes"] = {name: writer.copy_accessor(document, binary, accessor, rows)
			for name, accessor in primitive["attributes"].items()}
		new_primitive["attributes"][cover_zones.ATTRIBUTE] = writer.add_accessor(
			vertex_zones, glb_io.UNSIGNED_BYTE, "SCALAR", stride=cover_zones.ATTRIBUTE_STRIDE)
		if "targets" in primitive:
			new_primitive["targets"] = [{name: writer.copy_accessor(document, binary, accessor, rows)
				for name, accessor in target.items()} for target in primitive["targets"]]
		component = glb_io.UNSIGNED_SHORT if len(rows) <= U16_VERTEX_LIMIT else glb_io.UNSIGNED_INT
		new_primitive["indices"] = writer.add_accessor(new_triangles.reshape(-1), component, "SCALAR",
			target=glb_io.TARGET_INDICES)
		counts = numpy.bincount(face_zones[id(primitive)], minlength=len(cover_zones.ZONES))
		report["meshes"][document["meshes"][mesh_index].get("name")] = {
			"vertices": vertex_count, "vertices_split": int(len(rows)), "faces": int(len(triangles)),
			"faces_by_zone": {cover_zones.ZONES[z]: int(n) for z, n in enumerate(counts) if n},
		}
	for animation in out.get("animations", []):
		for sampler in animation["samplers"]:
			sampler["input"] = remap[sampler["input"]]
			sampler["output"] = remap[sampler["output"]]
	for skin in out.get("skins", []):
		skin["inverseBindMatrices"] = remap[skin["inverseBindMatrices"]]
	for image in out.get("images", []):
		view = document["bufferViews"][image["bufferView"]]
		start = view.get("byteOffset", 0)
		image["bufferView"] = writer.add_view(binary[start:start + view["byteLength"]])
	out["asset"]["generator"] = document["asset"].get("generator", "") + " + export_player_glb cover zones"
	glb_io.write_glb(out_path, out, writer.finish())
	return report


def corner_keys(document, binary, primitive, skip):
	"""Per triangle: its corners' stored bytes (every attribute and morph target but skip), rotated so the
	smallest corner leads (winding kept)."""
	columns = [glb_io.accessor_array(document, binary, accessor).view(numpy.uint8).reshape(
		document["accessors"][accessor]["count"], -1) for name, accessor in sorted(primitive["attributes"].items()) if name != skip]
	for target in primitive.get("targets", []):
		columns += [glb_io.accessor_array(document, binary, a).view(numpy.uint8).reshape(document["accessors"][a]["count"], -1)
			for _n, a in sorted(target.items())]
	rows = numpy.concatenate(columns, 1)
	keys = [row.tobytes() for row in rows]
	out = []
	for corners in primitive_triangles(document, binary, primitive):
		key = [keys[c] for c in corners]
		lead = min(range(3), key=lambda k: key[k])
		out.append(tuple(key[lead:] + key[:lead]))
	return sorted(out)


def compare_zoned(source_path, out_path):
	"""The zoned glb against its source: joints, inverse binds, nodes, clips, materials and images byte-equal, every
	triangle's corners byte-equal in every attribute and morph target, and the source vertices first, in order."""
	old, old_binary = glb_io.read_glb(source_path)
	new, new_binary = glb_io.read_glb(out_path)
	result = {}
	old_primitives = list(triangle_primitives(old))
	new_primitives = list(triangle_primitives(new))
	# every zip below pairs equal-length lists (a shorter side would pass silently)
	result["counts_equal"] = len(old["skins"]) == len(new["skins"]) \
		and len(old.get("animations", [])) == len(new.get("animations", [])) \
		and all(len(a["samplers"]) == len(b["samplers"]) for a, b in zip(old.get("animations", []), new.get("animations", []))) \
		and len(old.get("images", [])) == len(new.get("images", [])) \
		and len(old["meshes"]) == len(new["meshes"]) and len(old_primitives) == len(new_primitives) \
		and all(set(pa["attributes"]) <= set(pb["attributes"]) for (_a, pa), (_b, pb) in zip(old_primitives, new_primitives))
	result["joints_equal"] = glb_io.skin_joint_names(old) == glb_io.skin_joint_names(new)
	result["inverse_binds_byte_equal"] = all(
		glb_io.accessor_bytes(old, old_binary, a["inverseBindMatrices"]) == glb_io.accessor_bytes(new, new_binary, b["inverseBindMatrices"])
		for a, b in zip(old["skins"], new["skins"]))
	result["nodes_equal"] = old["nodes"] == new["nodes"]
	clips_equal = True
	for a, b in zip(old.get("animations", []), new.get("animations", [])):
		clips_equal = clips_equal and a["name"] == b["name"] and a["channels"] == b["channels"]
		for sa, sb in zip(a["samplers"], b["samplers"]):
			clips_equal = clips_equal and sa.get("interpolation") == sb.get("interpolation") \
				and glb_io.accessor_bytes(old, old_binary, sa["input"]) == glb_io.accessor_bytes(new, new_binary, sb["input"]) \
				and glb_io.accessor_bytes(old, old_binary, sa["output"]) == glb_io.accessor_bytes(new, new_binary, sb["output"])
	result["clips_byte_equal"] = clips_equal
	result["materials_equal"] = old.get("materials") == new.get("materials") and old.get("textures") == new.get("textures")
	result["images_byte_equal"] = all(
		old_binary[old["bufferViews"][a["bufferView"]].get("byteOffset", 0):][:old["bufferViews"][a["bufferView"]]["byteLength"]]
		== new_binary[new["bufferViews"][b["bufferView"]].get("byteOffset", 0):][:new["bufferViews"][b["bufferView"]]["byteLength"]]
		for a, b in zip(old.get("images", []), new.get("images", [])))
	triangles_equal = True
	prefix_equal = True
	morph_names_equal = True
	for (_ma, pa), (_mb, pb) in zip(old_primitives, new_primitives):
		triangles_equal = triangles_equal and corner_keys(old, old_binary, pa, None) == corner_keys(new, new_binary, pb, cover_zones.ATTRIBUTE)
		for name, accessor in pa["attributes"].items():
			before = glb_io.accessor_bytes(old, old_binary, accessor)
			prefix_equal = prefix_equal and glb_io.accessor_bytes(new, new_binary, pb["attributes"][name])[:len(before)] == before
	for a, b in zip(old["meshes"], new["meshes"]):
		morph_names_equal = morph_names_equal and a.get("extras") == b.get("extras") and a.get("weights") == b.get("weights")
	result["triangles_byte_equal"] = triangles_equal
	result["source_vertices_first"] = prefix_equal
	result["morph_names_equal"] = morph_names_equal
	result["identical"] = all(result.values())
	return result


def zone_existing(args):
	"""--zones-from: zone an exported glb into --out-dir and check it against the source."""
	source = os.path.abspath(args.zones_from)
	out_path = os.path.join(OUT_DIR, "player_%s.glb" % args.sex)
	if os.path.normcase(source) == os.path.normcase(out_path):
		raise RuntimeError("--zones-from must not be the output file")
	report = {"sex": args.sex, "source": os.path.relpath(source, ROOT)}
	report.update(write_cover_zones(source, out_path))
	report["source_check"] = compare_zoned(source, out_path)
	report["file_bytes"] = os.path.getsize(out_path)
	report["under_size_budget"] = report["file_bytes"] <= SIZE_BUDGET_BYTES
	with open(os.path.join(OUT_DIR, "player_%s_zones.json" % args.sex), "w", encoding="utf-8", newline="\n") as stream:
		json.dump(report, stream, indent="\t")
		stream.write("\n")
	log("%s: zoned %s -> %s, identical to the source apart from the zones: %s" % (
		args.sex, report["source"], os.path.relpath(out_path, ROOT), report["source_check"]["identical"]))
	if not report["source_check"]["identical"]:
		sys.exit(1)
	if not report["under_size_budget"]:
		log("%s: %d bytes after zoning, over the %d byte budget" % (args.sex, report["file_bytes"], SIZE_BUDGET_BYTES))
		sys.exit(1)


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
	if args.zones_from:
		zone_existing(args)
		return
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
	# in place on purpose: the fresh glb is read whole into memory before the rewrite, and it carries no zones yet
	report["cover_zones"] = write_cover_zones(glb_path, glb_path)
	# the zone attribute and the border splits add bytes: the budget holds for the file as written
	report["file_bytes"] = os.path.getsize(glb_path)
	report["under_size_budget"] = report["file_bytes"] <= SIZE_BUDGET_BYTES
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
