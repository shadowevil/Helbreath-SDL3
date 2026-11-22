"""The body in Blender: import, clips, the fit pose, fists, skinned positions and skinning matrices.

Everything is in the armature's space (Blender, z up, the body facing -y, its left at +x) unless named otherwise.
"""

import math
import os
import tempfile

import bpy
import numpy
from mathutils import Matrix, Vector

BONE = "mixamorig:"
FINGERS = ("Index", "Middle", "Ring", "Pinky", "Thumb")
DOLL_CLIP = "doll_pose"
DOLL_KEY = "doll_groin"
# the garments were generated arms-down: they are fitted with the upper arms this far below horizontal
# (build_outfit.FIT_ARM_DOWN_DEG; a sleeved garment searches its own angle, fit.sleeve_angle)
FIT_ARM_DOWN_DEG = 55.0
# the glTF importer adds a bone-display sphere of its own; it is not part of the body
IMPORTER_SHAPE_PREFIX = "Icosphere"
UNDERWEAR_PREFIX = "underwear"
BODY_UNDER_PREFIX = "body_under_"
BODY_NAME = "body"


def use_scratch_temp(scratch):
	"""Every temp write goes to the project scratch, never the system temp folder."""
	os.makedirs(scratch, exist_ok=True)
	os.environ["TEMP"] = scratch
	os.environ["TMP"] = scratch
	tempfile.tempdir = scratch
	bpy.context.preferences.filepaths.temporary_directory = scratch


def import_glb(path):
	before = set(bpy.data.objects)
	bpy.ops.import_scene.gltf(filepath=path)
	return [o for o in bpy.data.objects if o not in before]


def load_body(path):
	"""The body glb into the current scene: (armature, {mesh name: object})."""
	objects = import_glb(path)
	arm = next(o for o in objects if o.type == "ARMATURE")
	for o in objects:
		if o.type == "MESH" and o.name.startswith(IMPORTER_SHAPE_PREFIX):
			bpy.data.objects.remove(o, do_unlink=True)
	meshes = {o.data.name: o for o in arm.children if o.type == "MESH"}
	for name, o in meshes.items():
		o.name = name
	return arm, meshes


def set_action(arm, name):
	action = bpy.data.actions[name]
	data = arm.animation_data or arm.animation_data_create()
	for track in list(data.nla_tracks):
		data.nla_tracks.remove(track)
	data.action = action
	if action.slots:
		data.action_slot = action.slots[0]
	return action


def clip_length(action):
	return max(1, int(round(action.frame_range[1] - action.frame_range[0])))


def fcurves(action):
	out = []
	for layer in action.layers:
		for strip in layer.strips:
			for slot in action.slots:
				bag = strip.channelbag(slot)
				if bag:
					out.extend(bag.fcurves)
	return out


def is_finger(name):
	return "Hand" in name and any(f in name for f in FINGERS)


def doll_fingers(arm):
	"""Finger quaternions of the doll_pose clip (the hands closed on the 1999 grips): the reference fist."""
	set_action(arm, DOLL_CLIP)
	bpy.context.scene.frame_set(0)
	return {pb.name: pb.rotation_quaternion.copy() for pb in arm.pose.bones if is_finger(pb.name)}


def strip_fingers(sides):
	"""Remove the holding hands' finger channels from every clip, so the grip curl stays put."""
	removed = 0
	for action in bpy.data.actions:
		for layer in action.layers:
			for strip in layer.strips:
				for slot in action.slots:
					bag = strip.channelbag(slot)
					if not bag:
						continue
					for curve in list(bag.fcurves):
						if any(('"%s%sHand' % (BONE, side)) in curve.data_path for side in sides) and any(f in curve.data_path for f in FINGERS):
							bag.fcurves.remove(curve)
							removed += 1
	return removed


def apply_fist(arm, quaternions, sides):
	for name, quaternion in quaternions.items():
		if any(("%s%sHand" % (BONE, side)) in name for side in sides):
			bone = arm.pose.bones[name]
			bone.rotation_mode = "QUATERNION"
			bone.rotation_quaternion = quaternion


def set_doll_key(meshes, value):
	for o in meshes:
		keys = o.data.shape_keys
		if keys and DOLL_KEY in keys.key_blocks:
			keys.key_blocks[DOLL_KEY].value = value


def set_fit_pose(arm, degrees=None):
	"""The rest pose with the upper arms swung down to degrees below horizontal (finger bones keep their pose)."""
	degrees = FIT_ARM_DOWN_DEG if degrees is None else degrees
	if arm.animation_data:
		arm.animation_data.action = None
	for bone in arm.pose.bones:
		if not is_finger(bone.name):
			bone.rotation_mode = "QUATERNION"
			bone.rotation_quaternion = (1, 0, 0, 0)
			bone.location = (0, 0, 0)
			bone.scale = (1, 1, 1)
	bpy.context.view_layer.update()
	for side in ("Left", "Right"):
		bone = arm.pose.bones[BONE + side + "Arm"]
		head = bone.head.copy()
		current = (bone.tail - bone.head).normalized()
		sign = 1.0 if current.x >= 0 else -1.0
		target = Vector((sign * math.cos(math.radians(degrees)), 0.0, -math.sin(math.radians(degrees))))
		turn = current.rotation_difference(target).to_matrix().to_4x4()
		bone.matrix = Matrix.Translation(head) @ turn @ Matrix.Translation(-head) @ bone.matrix
		bpy.context.view_layer.update()


def set_rest(arm):
	"""Every bone at rest (the bind pose), fingers included."""
	if arm.animation_data:
		arm.animation_data.action = None
	for bone in arm.pose.bones:
		bone.rotation_mode = "QUATERNION"
		bone.rotation_quaternion = (1, 0, 0, 0)
		bone.location = (0, 0, 0)
		bone.scale = (1, 1, 1)
	bpy.context.view_layer.update()


def evaluated(obj):
	"""(positions in armature space, vertex normals in armature space, triangles) of the evaluated mesh."""
	graph = bpy.context.evaluated_depsgraph_get()
	ev = obj.evaluated_get(graph)
	mesh = ev.to_mesh()
	count = len(mesh.vertices)
	co = numpy.empty(count * 3, dtype=numpy.float64)
	mesh.vertices.foreach_get("co", co)
	normals = numpy.empty(count * 3, dtype=numpy.float64)
	mesh.vertex_normals.foreach_get("vector", normals)
	mesh.calc_loop_triangles()
	tris = numpy.empty(len(mesh.loop_triangles) * 3, dtype=numpy.int64)
	mesh.loop_triangles.foreach_get("vertices", tris)
	ev.to_mesh_clear()
	arm = obj.parent
	to_arm = numpy.array(arm.matrix_world.inverted() @ obj.matrix_world) if arm else numpy.array(obj.matrix_world)
	co = co.reshape(-1, 3) @ to_arm[:3, :3].T + to_arm[:3, 3]
	normals = normals.reshape(-1, 3) @ to_arm[:3, :3].T
	lengths = numpy.linalg.norm(normals, axis=1)
	normals = normals / numpy.maximum(lengths, 1e-12)[:, None]
	return co, normals, tris.reshape(-1, 3)


def positions(obj):
	return evaluated(obj)[0]


def polygons(obj):
	return [tuple(p.vertices) for p in obj.data.polygons]


def weight_matrix(obj, names):
	"""(vertices, len(names)) vertex-group weights, columns in names' order."""
	out = numpy.zeros((len(obj.data.vertices), len(names)))
	column = {g.index: names.index(g.name) for g in obj.vertex_groups if g.name in names}
	for vertex in obj.data.vertices:
		for entry in vertex.groups:
			if entry.group in column:
				out[vertex.index, column[entry.group]] = entry.weight
	return out


def body_state(arm, body):
	"""The body as posed now: P (positions), T (triangles), W (weights), names (vertex group names)."""
	P, _N, T = evaluated(body)
	names = [g.name for g in body.vertex_groups]
	return P, T, weight_matrix(body, names), names


def skin_matrices(arm, names):
	"""Per bone in names: pose matrix times inverse rest matrix (armature space), (len(names), 4, 4)."""
	out = []
	for name in names:
		bone = arm.pose.bones.get(name)
		out.append(numpy.array(bone.matrix @ bone.bone.matrix_local.inverted()) if bone else numpy.eye(4))
	return numpy.array(out)


def unpose(V, weights, matrices):
	"""Posed positions back to the bind pose through the inverse of each vertex's blended skin matrix."""
	blended = numpy.tensordot(weights, matrices, axes=1)
	homogeneous = numpy.concatenate([V, numpy.ones((len(V), 1))], 1)
	return numpy.linalg.solve(blended, homogeneous[:, :, None])[:, :3, 0]


def bone_head(arm, name):
	return numpy.array(arm.pose.bones[name].head[:])


def to_gltf(arm, points):
	"""Armature-space points -> glTF space (y up): through the armature's world matrix, then (x, z, -y)."""
	world = numpy.array(arm.matrix_world)
	p = points @ world[:3, :3].T + world[:3, 3]
	return numpy.stack([p[:, 0], p[:, 2], -p[:, 1]], 1)


def to_gltf_direction(arm, vectors):
	world = numpy.array(arm.matrix_world)
	v = vectors @ world[:3, :3].T
	v = numpy.stack([v[:, 0], v[:, 2], -v[:, 1]], 1)
	return v / numpy.maximum(numpy.linalg.norm(v, axis=1), 1e-12)[:, None]
