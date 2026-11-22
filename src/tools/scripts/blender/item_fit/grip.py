"""Handles, the hand closing on them, and the hold classes (where each hand holds a weapon in which clips).

Curl: a finger's rotation is its doll_pose fist rotation scaled about its axis from the bind pose, so 0 = the
bind pose's straight finger, 1 = the doll fist, CURL_MAX the most closed, CURL_OPEN opened past straight.
Directions are the armature's: right is -x, forward is -y, up is +z.
"""

import math

import bpy
import numpy
from mathutils import Matrix, Quaternion

from . import scene

# a handle thicker than 3.5 cm is thinned (user: a haft about 3-3.5 cm) to 3.2 cm across
HAFT_R_MAX = 0.0175
HAFT_R_TARGET = 0.016
# the grip region of an item: the slab this close to its origin plane, along its handle axis (item z)
GRIP_SLAB_HALF_M = 0.04
# a slab wider than this times the grip radius is a guard, pommel or head; a grip shorter than GRIP_SHORT_M between
# them is centred under the hand
GRIP_GUARD_R = 2.2
GRIP_SHORT_M = 0.2
GRIP_STEP_M = 0.01
GRIP_SEARCH_M = 0.3
# a thinned slab is at most this many times the handle radius (wider = not the haft)
THIN_SLAB_R = 1.6
THIN_STEP_M = 0.02
# the radius the grip closes on: this percentile of the slab's distances off the axis
GRIP_R_PERCENTILE = 90
GRIP_CLEAR = 0.0015          # fingers and palm stop this far off the handle surface
GRIP_SLAB = 0.06             # hand vertices within this distance along the handle count for the grip
FINGER_SLAB = 0.12           # ... and for a finger's own test
CURL_MAX = 1.5
CURL_OPEN = -0.8
CURL_BISECT_STEPS = 9
THUMB_STEP = 0.1
# the channel search: offsets across the handle (m) and the widest angular gap the hand may leave open
CHANNEL_REACH_M = 0.035
CHANNEL_STEP_M = 0.0025
CHANNEL_MIN_VERTS = 10
CHANNEL_MAX_GAP_DEG = 120.0
PALM_SEARCH_M = (-0.04, 0.08, 0.001)
FINGER_ORDER = ("Thumb", "Index", "Middle", "Ring", "Pinky")   # curl[] order in item_models.json

# Per hold class, per hand: the grip point off that side's shoulder (offset_m in metres plus offset_arm in arm
# lengths, upper arm + forearm), the handle axis, and the hand's forward hint ("shoulder" = from the shoulder to the
# grip). Authored in build_outfit.weapon_targets to read at 1x; the two-hander's left hand sits on the haft
# haft_m along the axis from the right grip.
HOLD_CLASSES = {
	"one_hand": {
		"Right": {"offset_m": (-0.03, 0.0, 0.0), "offset_arm": (0.0, -0.55, -0.62), "axis": (-0.2, -0.55, 0.8), "forward": "shoulder"},
	},
	"one_hand_shield": {
		"Right": {"offset_m": (-0.03, 0.0, 0.0), "offset_arm": (0.0, -0.55, -0.62), "axis": (-0.2, -0.55, 0.8), "forward": "shoulder"},
		"Left": {"offset_m": (-0.07, 0.0, 0.0), "offset_arm": (0.0, -0.62, -0.42), "axis": (0.0, 0.15, 1.0), "forward": (-1.0, -0.35, 0.0)},
	},
	"two_hand": {
		"Right": {"offset_m": (0.07, 0.0, 0.0), "offset_arm": (0.0, -0.45, -0.80), "axis": (0.62, -0.28, 0.72), "forward": "shoulder"},
		"Left": {"haft_m": 0.30, "forward": "shoulder"},
	},
	"bow": {
		"Left": {"offset_m": (0.05, 0.0, 0.0), "offset_arm": (0.0, -0.50, -0.68), "axis": (0.0, -0.12, 1.0), "forward": (0.0, -1.0, -0.2)},
	},
	"wand": {
		"Right": {"offset_m": (-0.03, 0.0, 0.0), "offset_arm": (0.0, -0.60, -0.58), "axis": (-0.08, -0.45, 0.9), "forward": "shoulder"},
	},
}
TARGET_PREFIX = "hold_target_"
TARGET_LENGTH_M = 0.05
TARGET_PARENT = scene.BONE + "Spine2"


def rig_state(clip):
	"""Which clips carry the hold layer: pose = every holding hand; melee = only a two-hander's left hand on the haft;
	off = the clip's own arms (the other attacks, dying, the doll)."""
	if clip == "attack_melee":
		return "melee"
	if clip == scene.DOLL_CLIP or clip.startswith("attack") or clip == "dying":
		return "off"
	return "pose"


def normalised(v):
	v = numpy.array(v, float)
	return v / numpy.linalg.norm(v)


def grip_frame(arm, side, grip_points=None):
	"""(centre, handle axis g, forward f, palm normal n) of a closed hand. grip_points[side] (a point in the hand
	bone's space) replaces the fist's own centre once the grip is adapted."""
	prefix = scene.BONE + side + "Hand"
	H = arm.pose.bones[prefix].matrix
	knuckles = [numpy.array(arm.pose.bones[prefix + f + "1"].head[:]) for f in ("Index", "Middle", "Ring", "Pinky")]
	tips = [numpy.array(arm.pose.bones[prefix + f + "3"].head[:]) for f in ("Index", "Middle", "Ring", "Pinky")]
	g = normalised(knuckles[0] - knuckles[3])
	f = numpy.array(H.col[1][:3])
	f = normalised(f - g * (f @ g))
	n = numpy.cross(g, f)
	if n @ (numpy.mean(tips, 0) - numpy.mean(knuckles, 0)) < 0:
		n = -n
	c = (numpy.mean(knuckles, 0) + numpy.mean(tips, 0)) / 2
	if grip_points and side in grip_points:
		c = (numpy.array(H) @ numpy.append(grip_points[side], 1.0))[:3]
	return c, g, f, n


def slab_radius(V, z0):
	chosen = (V[:, 2] >= z0) & (V[:, 2] < z0 + GRIP_STEP_M)
	if chosen.sum() < 3:
		return 0.0
	centre = V[chosen, :2].mean(0)
	return float(numpy.linalg.norm(V[chosen, :2] - centre, axis=1).max())


def prep_handle(V, centre_short_grip):
	"""Centre the handle on the item axis (item z) at the grip, centre a short grip between its guard and pommel, and
	thin a too-thick haft (the head keeps its size). Returns (V, grip radius, info)."""
	info = {}
	slab = V[numpy.abs(V[:, 2]) < GRIP_SLAB_HALF_M]
	centre = slab[:, :2].mean(0)
	V = V - numpy.array([centre[0], centre[1], 0.0])
	slab = V[numpy.abs(V[:, 2]) < GRIP_SLAB_HALF_M]
	r = float(numpy.median(numpy.linalg.norm(slab[:, :2], axis=1)))
	info["handle_r_m"] = round(r, 4)
	z_low = z_high = 0.0
	while z_high < GRIP_SEARCH_M and 0.0 < slab_radius(V, z_high) < GRIP_GUARD_R * r:
		z_high += GRIP_STEP_M
	while z_low > -GRIP_SEARCH_M and 0.0 < slab_radius(V, z_low - GRIP_STEP_M) < GRIP_GUARD_R * r:
		z_low -= GRIP_STEP_M
	if z_high - z_low < GRIP_SHORT_M and centre_short_grip:
		shift = (z_low + z_high) / 2
		V = V - numpy.array([0.0, 0.0, shift])
		info["grip_span_m"] = [round(z_low, 3), round(z_high, 3)]
		info["grip_centre_shift_m"] = round(shift, 3)
	if r > HAFT_R_MAX:
		k = HAFT_R_TARGET / r
		thinned = 0
		for z0 in numpy.arange(V[:, 2].min(), V[:, 2].max(), THIN_STEP_M):
			chosen = (V[:, 2] >= z0) & (V[:, 2] < z0 + THIN_STEP_M)
			if chosen.sum() < 3:
				continue
			c2 = V[chosen, :2].mean(0)
			if numpy.linalg.norm(V[chosen, :2] - c2, axis=1).max() < THIN_SLAB_R * r:
				V[chosen, :2] = c2 + (V[chosen, :2] - c2) * k
				thinned += int(chosen.sum())
		info.update({"handle_thinned_to_r_m": HAFT_R_TARGET, "thinned_verts": thinned})
	slab = V[numpy.abs(V[:, 2]) < GRIP_SLAB_HALF_M]
	r = float(numpy.percentile(numpy.linalg.norm(slab[:, :2], axis=1), GRIP_R_PERCENTILE))
	info["grip_r_used_m"] = round(r, 4)
	return V, r, info


def dominant_names(obj):
	groups = {g.index: g.name for g in obj.vertex_groups}
	return numpy.array([groups[max(v.groups, key=lambda e: e.weight).group] if v.groups else "" for v in obj.data.vertices])


def adapt_grip(arm, body, fist, side, r):
	"""Close the hand on a handle of radius r: the axis runs through the fist's channel with the palm resting on it,
	then each finger curls until it touches the handle surface, never inside it. Returns (finger quaternions,
	curl per finger, report, grip point in the hand bone's space)."""
	prefix = scene.BONE + side + "Hand"
	dominant = dominant_names(body)
	finger_mask = {F: numpy.array([d.startswith(prefix + F) for d in dominant]) for F in scene.FINGERS}
	palm = dominant == prefix
	base = {name: q.copy() for name, q in fist.items() if name.startswith(prefix)}

	def set_curl(curl):
		for name, q in base.items():
			F = next(F for F in scene.FINGERS if name.startswith(prefix + F))
			axis, angle = q.to_axis_angle()
			bone = arm.pose.bones[name]
			bone.rotation_mode = "QUATERNION"
			bone.rotation_quaternion = Quaternion(axis, angle * curl[F])
		bpy.context.view_layer.update()

	set_curl({F: 1.0 for F in scene.FINGERS})
	c, g, f, n = grip_frame(arm, side)
	X = scene.positions(body)
	hand = palm | numpy.any([finger_mask[F] for F in scene.FINGERS], axis=0)

	def off_axis(points, offset):
		q = points - (c + offset)
		along = q @ g
		return numpy.linalg.norm(q - numpy.outer(along, g), axis=1), along, q

	best = (-1.0, numpy.zeros(3))
	steps = numpy.arange(-CHANNEL_REACH_M, CHANNEL_REACH_M + 1e-4, CHANNEL_STEP_M)
	for a_ in steps:
		for b_ in steps:
			o = f * a_ + n * b_
			d, along, q = off_axis(X[hand], o)
			chosen = numpy.abs(along) < GRIP_SLAB
			if chosen.sum() < CHANNEL_MIN_VERTS:
				continue
			angles = numpy.sort(numpy.arctan2(q[chosen] @ n, q[chosen] @ f))
			gap = max(numpy.max(numpy.diff(angles)), angles[0] + 2 * numpy.pi - angles[-1])
			if gap > math.radians(CHANNEL_MAX_GAP_DEG):
				continue
			m = d[chosen].min()
			if m > best[0]:
				best = (m, o)
	rho, o = best
	set_curl({F: 0.0 for F in scene.FINGERS})
	X = scene.positions(body)
	a_channel = float(o @ f)
	rest = palm | numpy.any([finger_mask[F] for F in scene.FINGERS if F != "Thumb"], axis=0)

	def palm_gap(b_):
		d, along, _q = off_axis(X[rest], f * a_channel + n * b_)
		chosen = numpy.abs(along) < GRIP_SLAB
		return d[chosen].min() if chosen.any() else 9.0

	want = r + GRIP_CLEAR
	offsets = numpy.arange(*PALM_SEARCH_M)
	gaps = numpy.array([palm_gap(b_) for b_ in offsets])
	inside = numpy.nonzero(gaps < want)[0]
	b_best = offsets[min(inside[-1] + 1, len(offsets) - 1)] if len(inside) else offsets[int(numpy.argmin(numpy.abs(gaps - want)))]
	o = f * a_channel + n * b_best
	low = {F: 0.0 for F in scene.FINGERS}
	high = {F: CURL_MAX for F in scene.FINGERS}
	for F in scene.FINGERS:
		d, along, _q = off_axis(X[finger_mask[F]], o)
		chosen = numpy.abs(along) < FINGER_SLAB
		if chosen.any() and d[chosen].min() < r + GRIP_CLEAR:
			low[F], high[F] = CURL_OPEN, 0.0

	def clears(points):
		d, along, _q = off_axis(points, o)
		chosen = numpy.abs(along) < FINGER_SLAB
		return (not chosen.any()) or d[chosen].min() >= r + GRIP_CLEAR

	for _ in range(CURL_BISECT_STEPS):
		middle = {F: (low[F] + high[F]) / 2 for F in scene.FINGERS}
		set_curl(middle)
		X = scene.positions(body)
		for F in scene.FINGERS:
			if clears(X[finger_mask[F]]):
				low[F] = middle[F]
			else:
				high[F] = middle[F]
	if low["Thumb"] == CURL_OPEN:
		best_thumb, nearest = None, (-9.0, 0.0)
		for t in numpy.arange(CURL_OPEN, CURL_MAX + 1e-6, THUMB_STEP):
			set_curl(dict(low, Thumb=float(t)))
			d, along, _q = off_axis(scene.positions(body)[finger_mask["Thumb"]], o)
			chosen = numpy.abs(along) < FINGER_SLAB
			gap = (d[chosen].min() - want) if chosen.any() else 9.0
			if gap >= 0:
				best_thumb = float(t)
			elif gap > nearest[0]:
				nearest = (gap, float(t))
		low["Thumb"] = best_thumb if best_thumb is not None else nearest[1]
	set_curl(low)
	X = scene.positions(body)
	worst = 9.0
	for F in scene.FINGERS:
		d, along, _q = off_axis(X[finger_mask[F]], o)
		chosen = numpy.abs(along) < FINGER_SLAB
		if chosen.any():
			worst = min(worst, float(d[chosen].min() - r))
	d, along, _q = off_axis(X[palm], o)
	chosen = numpy.abs(along) < GRIP_SLAB
	palm_left = float(d[chosen].min() - r) if chosen.any() else None
	quaternions = {name: arm.pose.bones[name].rotation_quaternion.copy() for name in base}
	H = numpy.array(arm.pose.bones[prefix].matrix)
	point = (numpy.linalg.inv(H) @ numpy.append(c + o, 1.0))[:3]
	report = {"handle_r_m": round(r, 4), "channel_r_m": round(float(rho), 4), "axis_offset_m": numpy.round(o, 4).tolist(),
		"curl": {F: round(low[F], 3) for F in scene.FINGERS}, "min_finger_gap_m": round(worst, 4),
		"palm_gap_m": round(palm_left, 4) if palm_left is not None else None}
	return quaternions, {F: float(low[F]) for F in scene.FINGERS}, report, point


def place_rigid(V, origin, X, Y, Z):
	return V @ numpy.stack([X, Y, Z], 1).T + origin


def hand_local(arm, side, grip_points):
	"""The grip frame in the hand bone's own space (constant while the fist is held)."""
	c, g, f, n = grip_frame(arm, side, grip_points)
	inverse = numpy.array(arm.pose.bones[scene.BONE + side + "Hand"].matrix.inverted())
	R = inverse[:3, :3]
	return {"c": (inverse @ numpy.append(c, 1))[:3], "g": R @ g, "f": R @ f, "n": R @ n}


def hand_matrix(local, grip_position, axis, forward_hint):
	"""The hand bone matrix putting the grip centre at grip_position, the handle along axis and the hand's forward as
	close to forward_hint as the handle allows (the grip frame's handedness kept)."""
	g = normalised(axis)
	f = forward_hint - g * (forward_hint @ g)
	f = f / numpy.linalg.norm(f)
	sign = numpy.sign(local["n"] @ numpy.cross(local["g"], local["f"]))
	n = sign * numpy.cross(g, f)
	R = numpy.stack([f, g, n], 1) @ numpy.linalg.inv(numpy.stack([local["f"], local["g"], local["n"]], 1))
	M = numpy.eye(4)
	M[:3, :3] = R
	M[:3, 3] = grip_position - R @ local["c"]
	return M


def hold_targets(arm, hold, local):
	"""Per hand of the hold class: the hand bone matrix at rest-armature coordinates."""
	bones = arm.data.bones
	head = lambda n: numpy.array(bones[scene.BONE + n].head_local[:])
	out = {}
	spec = HOLD_CLASSES[hold]
	for side in ("Right", "Left"):
		hand = spec.get(side)
		if hand is None or "haft_m" in hand:
			continue
		shoulder = head(side + "Arm")
		reach = numpy.linalg.norm(head(side + "ForeArm") - shoulder) + numpy.linalg.norm(head(side + "Hand") - head(side + "ForeArm"))
		position = shoulder + numpy.array(hand["offset_m"]) + numpy.array(hand["offset_arm"]) * reach
		forward = normalised(position - shoulder) if hand["forward"] == "shoulder" else normalised(hand["forward"])
		out[side] = hand_matrix(local[side], position, numpy.array(hand["axis"], float), forward)
	left = spec.get("Left")
	if left is not None and "haft_m" in left:
		axis = normalised(spec["Right"]["axis"])
		right_grip = (out["Right"] @ numpy.append(local["Right"]["c"], 1))[:3]
		position = right_grip + axis * left["haft_m"]
		shoulder = head("LeftArm")
		out["Left"] = hand_matrix(local["Left"], position, axis, normalised(position - shoulder))
		out["haft"] = True
	return out


def build_hold_rig(arm, hold, local):
	"""Target bones (under Spine2; a two-hander's left under the right hand) with IK on each forearm and the target's
	rotation copied to each hand; influences start at 0 (set_rig switches them per clip)."""
	targets = hold_targets(arm, hold, local)
	if not any(k in targets for k in ("Left", "Right")):
		return {}
	bpy.context.view_layer.objects.active = arm
	bpy.ops.object.select_all(action="DESELECT")
	arm.select_set(True)
	bpy.ops.object.mode_set(mode="EDIT")
	edit = arm.data.edit_bones
	made = {}
	for side in ("Right", "Left"):
		if side not in targets:
			continue
		M = Matrix(targets[side].tolist())
		parent = TARGET_PARENT
		if side == "Left" and targets.get("haft"):
			rest_right = arm.data.bones[scene.BONE + "RightHand"].matrix_local.copy()
			M = rest_right @ (Matrix(targets["Right"].tolist()).inverted() @ M)
			parent = scene.BONE + "RightHand"
		bone = edit.new(TARGET_PREFIX + side)
		bone.head = (0, 0, 0)
		bone.tail = (0, TARGET_LENGTH_M, 0)
		bone.matrix = M
		bone.length = TARGET_LENGTH_M
		bone.parent = edit[parent]
		bone.use_deform = False
		made[side] = bone.name
	bpy.ops.object.mode_set(mode="OBJECT")
	constraints = {}
	for side, name in made.items():
		forearm = arm.pose.bones[scene.BONE + side + "ForeArm"]
		ik = forearm.constraints.new("IK")
		ik.target = arm
		ik.subtarget = name
		ik.chain_count = 2
		ik.use_tail = True
		ik.influence = 0.0
		hand = arm.pose.bones[scene.BONE + side + "Hand"]
		copy = hand.constraints.new("COPY_ROTATION")
		copy.target = arm
		copy.subtarget = name
		copy.influence = 0.0
		constraints[side] = (ik, copy)
	return {"constraints": constraints, "targets": made, "haft": bool(targets.get("haft"))}


def set_rig(rig, state):
	if not rig:
		return
	for side, (ik, copy) in rig["constraints"].items():
		on = state == "pose" or (state == "melee" and side == "Left" and rig["haft"])
		ik.influence = 1.0 if on else 0.0
		copy.influence = 1.0 if on else 0.0
	bpy.context.view_layer.update()


def hold_class_rows(clips):
	"""item_models.json hold_classes: per class its hands, its hand targets in glTF axes (x, y up, z toward the
	front) and which clips carry the hold layer."""
	def gltf(v):
		return [round(float(v[0]), 4), round(float(v[2]), 4), round(float(-v[1]), 4)]
	rows = []
	for name, spec in HOLD_CLASSES.items():
		hands = {}
		for side in ("Right", "Left"):
			hand = spec.get(side)
			if hand is None:
				continue
			if "haft_m" in hand:
				hands[side.lower()] = {"on_haft_m": hand["haft_m"], "forward": hand["forward"]}
				continue
			hands[side.lower()] = {
				"offset_m": gltf(hand["offset_m"]), "offset_arm": gltf(hand["offset_arm"]), "axis": gltf(hand["axis"]),
				"forward": hand["forward"] if isinstance(hand["forward"], str) else gltf(hand["forward"]),
			}
		rows.append({"name": name, "hands": hands, "clips": {clip: rig_state(clip) for clip in clips}})
	return rows
