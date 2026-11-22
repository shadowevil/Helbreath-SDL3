"""Cover zones: the body split into named regions, one id per face, so a worn item can hide the skin it covers.

The contract with the client (player_model.cpp reads it):
  glTF vertex attribute _COVER_ZONE, accessor componentType UNSIGNED_BYTE (5121), type SCALAR, one per vertex,
  bufferView byteStride 4 (glTF aligns every vertex attribute element to 4 bytes); values 0..31.
  0 = "none" (also what an absent attribute means); real zones are 1..31; the names are ZONES, written to
  data/item_models.json "zones" (index = id).
Faces are split at zone borders, so every vertex of a face carries that face's zone.

Bodies are zoned by dominant bone, plus height bands where the bones do not separate a zone (chest / belly,
upper / lower back, the pelvis' hips / groin / seat, the knee). Everything else (underwear, items) takes the zone of
the nearest body face. Positions are glTF bind space: metres, y up, the body facing +z, its left side at +x.
Standard library + numpy, no Blender.
"""

import math

import numpy

ZONES = (
	"none",
	"crown", "face", "neck",
	"chest", "belly", "upper_back", "lower_back",
	"shoulder_l", "shoulder_r", "upper_arm_l", "upper_arm_r", "forearm_l", "forearm_r", "hand_l", "hand_r",
	"hips", "groin", "seat",
	"thigh_l", "thigh_r", "knee_l", "knee_r", "shin_l", "shin_r", "foot_l", "foot_r",
	# wave 1 fix pass, appended so the first 27 ids keep their values: the neckline band front and back (with the
	# shoulder tops beside the neck), and the bottom of the groin between the legs
	"upper_chest", "upper_back_top", "crotch",
)
ZONE_ID = {name: index for index, name in enumerate(ZONES)}
NO_ZONE = 0
# the vertex attribute holds a u8 and the client's hidden-zone mask is 32 bits
MAX_ZONE = 31
assert len(ZONES) - 1 <= MAX_ZONE
ATTRIBUTE = "_COVER_ZONE"
# glTF: a vertex attribute element starts on a 4-byte boundary, so the one-byte zone is padded to 4
ATTRIBUTE_STRIDE = 4

BONE_PREFIX = "mixamorig:"
SIDE_SUFFIX = {"Left": "_l", "Right": "_r"}
# the waist border sits at the underwear's waistband (export_player_glb.WAISTBAND_ABOVE_HIPS_M), so the pelvis
# zones and the briefs share an edge
WAIST_ABOVE_HIPS_M = 0.02
# chest / belly (and upper / lower back) split: halfway between the Spine1 and Spine2 joints, about the bottom of
# the ribcage's front on both bodies
CHEST_SPLIT_SHARE = 0.5
# the neckline band: chest / upper back (and shoulder faces within COLLAR_HALF_WIDTH_M of the midline) above this
# share of the way from Spine2 up to Neck; measured 2026-11-11, a crew-necked hauberk's neckline lies 1-3 cm above it
# on both bodies (male 1.403 m against a 1.389 m border, female 1.419 against 1.395)
COLLAR_SHARE = 0.55
COLLAR_HALF_WIDTH_M = 0.13
# the crotch zone: the groin wedge within this height above the crotch (between the legs, under a skirt's bridge)
CROTCH_BAND_M = 0.08
# the crotch: the lowest body point this close to the midline, searched in this height range (export_player_glb's
# CROTCH_HALF_WIDTH_M / CROTCH_SEARCH_Z)
CROTCH_HALF_WIDTH_M = 0.01
CROTCH_SEARCH_Y = (0.6, 1.0)
# pelvis sectors seen from above, about the hips joint: the front wedge is the groin, the back wedge the seat
GROIN_HALF_ANGLE_DEG = 40.0
SEAT_FROM_FRONT_DEG = 115.0
# the knee band: this far above and below the knee joint
KNEE_HALF_M = 0.06
# the shoulder cap: an upper-arm face within this share of the upper arm from the shoulder joint
SHOULDER_CAP_SHARE = 0.25
# the face: in front of the head joint by this much and under the brow; the rest of the head is the crown
FACE_FRONT_M = 0.035
BROW_SHARE = 0.42       # brow height: this share of the way from the crown down to the Head joint (build_outfit)
# a vertex weight below this does not count toward a face's dominant bone
WEIGHT_FLOOR = 1e-4
NEAREST_CHUNK = 256          # points per brute-force block (256 x ~8k faces x 3 doubles stays near 50 MB)


def joint_positions(names, globals_by_joint):
	"""Bone name without prefix -> rest head position (3,)."""
	return {name[len(BONE_PREFIX):] if name.startswith(BONE_PREFIX) else name: matrix[:3, 3]
		for name, matrix in zip(names, globals_by_joint)}


def body_landmarks(joints, body_positions):
	hips = joints["Hips"]
	near_mid = body_positions[(numpy.abs(body_positions[:, 0]) < CROTCH_HALF_WIDTH_M)
		& (body_positions[:, 1] > CROTCH_SEARCH_Y[0]) & (body_positions[:, 1] < CROTCH_SEARCH_Y[1])]
	crotch_y = float(near_mid[:, 1].min()) if len(near_mid) else float(hips[1] - 0.1)
	top_y = float(joints["HeadTop_End"][1])
	head_y = float(joints["Head"][1])
	return {
		"waist_y": float(hips[1] + WAIST_ABOVE_HIPS_M),
		"chest_split_y": float(joints["Spine1"][1] + CHEST_SPLIT_SHARE * (joints["Spine2"][1] - joints["Spine1"][1])),
		"collar_y": float(joints["Spine2"][1] + COLLAR_SHARE * (joints["Neck"][1] - joints["Spine2"][1])),
		"crotch_y": crotch_y,
		"brow_y": top_y - BROW_SHARE * (top_y - head_y),
		"face_front_z": float(joints["Head"][2] + FACE_FRONT_M),
		"hips": hips,
		"spine_chain": [joints[n] for n in ("Hips", "Spine", "Spine1", "Spine2", "Neck")],
	}


def spine_z_at(chain, y):
	"""The spine's z at a height, by straight lines between the joints (front / back split of the torso)."""
	ys = [p[1] for p in chain]
	zs = [p[2] for p in chain]
	return float(numpy.interp(y, ys, zs))


def dominant_bones(joints_attr, weights_attr, triangles, names):
	"""Per triangle: the bone name (prefix stripped) with the largest summed corner weight."""
	totals = {}
	for corner in range(3):
		corners = triangles[:, corner]
		for slot in range(joints_attr.shape[1]):
			ids = joints_attr[corners, slot]
			w = weights_attr[corners, slot]
			for bone in numpy.unique(ids[w > WEIGHT_FLOOR]):
				column = totals.setdefault(int(bone), numpy.zeros(len(triangles)))
				column += numpy.where(ids == bone, w, 0.0)
	bones = sorted(totals)
	stack = numpy.stack([totals[b] for b in bones], 1)
	best = numpy.array(bones)[stack.argmax(1)]
	return [names[b][len(BONE_PREFIX):] if names[b].startswith(BONE_PREFIX) else names[b] for b in best]


def side_of(bone):
	for side, suffix in SIDE_SUFFIX.items():
		if bone.startswith(side):
			return side, suffix
	return None, ""


def collar_zone(z, y, marks):
	return ZONE_ID["upper_chest" if z > spine_z_at(marks["spine_chain"], y) else "upper_back_top"]


def zone_of_face(bone, centroid, joints, marks):
	"""The zone id of one body face from its dominant bone and centroid."""
	x, y, z = centroid
	side, suffix = side_of(bone)
	part = bone[len(side):] if side else bone
	if part in ("Head", "HeadTop_End"):
		return ZONE_ID["face"] if z > marks["face_front_z"] and y < marks["brow_y"] else ZONE_ID["crown"]
	if part == "Neck":
		return ZONE_ID["neck"]
	if part == "Shoulder":
		if y >= marks["collar_y"] and abs(x) < COLLAR_HALF_WIDTH_M:
			return collar_zone(z, y, marks)
		return ZONE_ID["shoulder" + suffix]
	if part == "Arm":
		start = joints[side + "Arm"]
		axis = joints[side + "ForeArm"] - start
		share = float(numpy.dot(centroid - start, axis) / max(numpy.dot(axis, axis), 1e-9))
		return ZONE_ID[("shoulder" if share < SHOULDER_CAP_SHARE else "upper_arm") + suffix]
	if part == "ForeArm":
		return ZONE_ID["forearm" + suffix]
	if part.startswith("Hand"):
		return ZONE_ID["hand" + suffix]
	if part in ("Foot", "ToeBase", "Toe_End"):
		return ZONE_ID["foot" + suffix]
	if part in ("UpLeg", "Leg") and (part == "Leg" or y < marks["crotch_y"]):
		knee_y = joints[side + "Leg"][1]
		if abs(y - knee_y) < KNEE_HALF_M:
			return ZONE_ID["knee" + suffix]
		return ZONE_ID[("thigh" if y > knee_y else "shin") + suffix]
	# the trunk: Hips, the spine, and the top of the thighs inside the pelvis band
	if y >= marks["waist_y"]:
		if y >= marks["collar_y"]:
			return collar_zone(z, y, marks)
		front = z > spine_z_at(marks["spine_chain"], y)
		upper = y >= marks["chest_split_y"]
		if front:
			return ZONE_ID["chest" if upper else "belly"]
		return ZONE_ID["upper_back" if upper else "lower_back"]
	hips = marks["hips"]
	angle = abs(math.degrees(math.atan2(x - hips[0], z - hips[2])))
	if angle < GROIN_HALF_ANGLE_DEG:
		return ZONE_ID["crotch" if y < marks["crotch_y"] + CROTCH_BAND_M else "groin"]
	if angle > SEAT_FROM_FRONT_DEG:
		return ZONE_ID["seat"]
	return ZONE_ID["hips"]


def body_face_zones(positions, joints_attr, weights_attr, triangles, names, joints, marks):
	bones = dominant_bones(joints_attr, weights_attr, triangles, names)
	centroids = positions[triangles].mean(1)
	return numpy.array([zone_of_face(b, c, joints, marks) for b, c in zip(bones, centroids)], dtype=numpy.uint8)


def nearest_face_zones(points, body_centroids, body_zones):
	"""Per point: the zone of the body face whose centroid is nearest (chunked brute force)."""
	out = numpy.zeros(len(points), dtype=numpy.uint8)
	for start in range(0, len(points), NEAREST_CHUNK):
		chunk = points[start:start + NEAREST_CHUNK]
		d = ((chunk[:, None, :] - body_centroids[None, :, :]) ** 2).sum(2)
		out[start:start + NEAREST_CHUNK] = body_zones[d.argmin(1)]
	return out


def split_by_face_zone(triangles, face_zones, vertex_count):
	"""Duplicate the vertices shared by faces of different zones.
	Returns (rows, new_triangles, vertex_zones): rows[i] = the source vertex of new vertex i; the first
	vertex_count rows are the source vertices in order (each keeps the zone of the first face naming it), the
	copies follow."""
	rows = list(range(vertex_count))
	vertex_zones = [None] * vertex_count
	copies = {}
	new_triangles = numpy.empty_like(triangles)
	for face, corners in enumerate(triangles):
		zone = int(face_zones[face])
		for k, vertex in enumerate(corners):
			vertex = int(vertex)
			if vertex_zones[vertex] is None:
				vertex_zones[vertex] = zone
			if vertex_zones[vertex] == zone:
				new_triangles[face, k] = vertex
				continue
			key = (vertex, zone)
			if key not in copies:
				copies[key] = len(rows)
				rows.append(vertex)
				vertex_zones.append(zone)
			new_triangles[face, k] = copies[key]
	zones_out = numpy.array([NO_ZONE if z is None else z for z in vertex_zones], dtype=numpy.uint8)
	return numpy.array(rows, dtype=numpy.int64), new_triangles, zones_out


def zone_names(ids):
	return [ZONES[i] for i in sorted(set(int(i) for i in ids)) if i != NO_ZONE]
