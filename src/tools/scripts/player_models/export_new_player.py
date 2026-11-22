"""Bake the new Tripo player models + masks + matched animations into game-ready player_<sex>.glb files.

One command, from any directory:  python export_new_player.py [male|female ...]
Rebuilds the hand-out package in working/new_models/exported (models, game images, source copies, animation copies,
reports, README.md). Reads only from working/new_models.

The pose and the curve are defined by working/new_models/animation_work/viewer/viewer.js (applyPose, sample, footLock);
this script ports those functions and bakes their result into dense linear glTF tracks. check_export.py verifies the
bake against the real viewer.js (run in headless Edge) and does not share any code with this file.
"""
import io
import json
import math
import shutil
import struct
import sys
import time
from pathlib import Path

sys.dont_write_bytecode = True

import numpy as np
from PIL import Image

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[3]                 # src/tools/scripts/player_models -> repo root
MODELS = REPO / "working" / "new_models"
ANIMS = MODELS / "animation_work" / "anims"
TEXTURES = MODELS / "textures"
OUT = MODELS / "exported"
SOURCE_FILES = {                       # package name -> texture file suffix after the model base name
	"basecolor_master.png": "basecolor_master.png",
	"skin_mask.png": "skin_mask.png",
	"underwear_mask.png": "underwear_mask.png",
	"uv_wire.png": "uv_wire.png",
}

SEXES = {
	"male": {"glb": "male body 3d model.glb", "base": "male_body_3d_model"},
	"female": {"glb": "female human 3d model.glb", "base": "female_human_3d_model"},
}
ACTIONS = ["stand_peace", "stand_combat", "walk_peace", "walk_combat", "run", "attack_peace", "attack_combat",
	"bow_attack", "spell_charge", "pickup", "hit", "dying"]

# viewer.js constants (kept identical)
BONE_PREFIX = "mixamorig:"
DEFAULT_FRAMES = 8
DEFAULT_FRAME_MS = 68
PLANT_UP_TOL = 0.015
PLANT_SLIDE_TOL = 0.02
LOCK_SKIP = 1e-5
REACH_MARGIN = 1e-4
KEY_EXACT = 1e-6
SIDES = ["Left", "Right"]
LEG_CHAIN = ["UpLeg", "Leg", "Foot"]
THREE_EPSILON = 2.220446049250313e-16
DEG = math.pi / 180.0

# bake settings
SAMPLE_HZ = 120.0                  # starting grid; refined where linear playback would drift
REFINE_FRACTIONS = (0.25, 0.5, 0.75)   # points inside an interval where linear playback is compared with the curve
REFINE_TOL_M = 0.00025            # subdivide while a midpoint is further than this from the viewer curve (limit is 1 mm)
MIN_STEP_MS = 0.5                  # never subdivide below this
END_EPS_MS = 0.02                  # grid points closer than this to a key are dropped
CONSTANT_TOL = 1e-9                # a channel that never changes by more than this becomes a two-key track
BASE_SIZE = 2048
BASE_JPEG_QUALITY = 90
MASK_SIZE = 2048
ISLAND_VALID = 0.5                 # reduced island coverage at or above this counts as island texel
TANGENT_MIN_DET = 1e-18            # UV triangles below this area are skipped
TANGENT_MIN_LENGTH = 1e-6          # a vertex whose tangent sum is shorter than this gets a fallback tangent
MAX_BYTE = 255

GLB_MAGIC = 0x46546C67
CHUNK_JSON = 0x4E4F534A
CHUNK_BIN = 0x004E4942
COMP_FLOAT = 5126
COMP_USHORT = 5123
COMP_UINT = 5125
TARGET_ARRAY = 34962
TARGET_ELEMENT = 34963


class ExportError(Exception):
	"""A source file or an input breaks a rule the bake relies on."""


def require(condition, message):
	if not condition:
		raise ExportError(message)


# ------------------------------------------------------------------ quaternion and matrix helpers (x, y, z, w)

def qmul(a, b):
	ax, ay, az, aw = a[..., 0], a[..., 1], a[..., 2], a[..., 3]
	bx, by, bz, bw = b[..., 0], b[..., 1], b[..., 2], b[..., 3]
	return np.stack([ax * bw + aw * bx + ay * bz - az * by,
		ay * bw + aw * by + az * bx - ax * bz,
		az * bw + aw * bz + ax * by - ay * bx,
		aw * bw - ax * bx - ay * by - az * bz], axis=-1)


def qconj(q):
	return q * np.array([-1.0, -1.0, -1.0, 1.0])


def qnorm(q):
	return q / np.linalg.norm(q, axis=-1, keepdims=True)


def quat_to_mat3(q):
	x, y, z, w = q
	return np.array([
		[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
		[2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
		[2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])


def mat3_to_quat(m):
	"""three.js Quaternion.setFromRotationMatrix."""
	tr = m[0, 0] + m[1, 1] + m[2, 2]
	if tr > 0:
		s = 0.5 / math.sqrt(tr + 1.0)
		q = [(m[2, 1] - m[1, 2]) * s, (m[0, 2] - m[2, 0]) * s, (m[1, 0] - m[0, 1]) * s, 0.25 / s]
	elif m[0, 0] > m[1, 1] and m[0, 0] > m[2, 2]:
		s = 2.0 * math.sqrt(1.0 + m[0, 0] - m[1, 1] - m[2, 2])
		q = [0.25 * s, (m[0, 1] + m[1, 0]) / s, (m[0, 2] + m[2, 0]) / s, (m[2, 1] - m[1, 2]) / s]
	elif m[1, 1] > m[2, 2]:
		s = 2.0 * math.sqrt(1.0 + m[1, 1] - m[0, 0] - m[2, 2])
		q = [(m[0, 1] + m[1, 0]) / s, 0.25 * s, (m[1, 2] + m[2, 1]) / s, (m[0, 2] - m[2, 0]) / s]
	else:
		s = 2.0 * math.sqrt(1.0 + m[2, 2] - m[0, 0] - m[1, 1])
		q = [(m[0, 2] + m[2, 0]) / s, (m[1, 2] + m[2, 1]) / s, 0.25 * s, (m[1, 0] - m[0, 1]) / s]
	return qnorm(np.array(q))


def decompose(m):
	"""three.js Matrix4.decompose: (translation, quaternion, scale); shear is dropped."""
	t = m[:3, 3].copy()
	s = np.linalg.norm(m[:3, :3], axis=0)
	if np.linalg.det(m[:3, :3]) < 0:
		s[0] = -s[0]
	return t, mat3_to_quat(m[:3, :3] / s), s


def compose(t, q, s):
	m = np.eye(4)
	m[:3, :3] = quat_to_mat3(q) * s
	m[:3, 3] = t
	return m


def world_quat(m):
	return decompose(m)[1]


def rot_y(theta):
	c, s = math.cos(theta), math.sin(theta)
	m = np.eye(4)
	m[0, 0], m[0, 2], m[2, 0], m[2, 2] = c, s, -s, c
	return m


def slerp(a, b, t):
	"""three.js Quaternion.slerp (shortest path)."""
	cos = float(np.dot(a, b))
	if cos < 0:
		b = -b
		cos = -cos
	if cos >= 1:
		return a.copy()
	sqr = 1.0 - cos * cos
	if sqr <= THREE_EPSILON:
		s = 1.0 - t
		return qnorm(a * s + b * t)
	sin = math.sqrt(sqr)
	half = math.atan2(sin, cos)
	return a * (math.sin((1 - t) * half) / sin) + b * (math.sin(t * half) / sin)


def slerp_many(a, b, t):
	"""Row-wise slerp of (N,4) arrays at one t, shortest path."""
	cos = np.sum(a * b, axis=1)
	b = np.where((cos < 0)[:, None], -b, b)
	cos = np.abs(cos)
	out = np.empty_like(a)
	near = cos > 1.0 - 1e-12
	sin = np.sqrt(np.maximum(1.0 - cos * cos, 1e-300))
	half = np.arctan2(sin, cos)
	ra = np.sin((1 - t) * half) / sin
	rb = np.sin(t * half) / sin
	out[:] = a * ra[:, None] + b * rb[:, None]
	out[near] = qnorm(a[near] * (1 - t) + b[near] * t)
	return out


def from_unit_vectors(vf, vt):
	"""three.js Quaternion.setFromUnitVectors."""
	r = float(np.dot(vf, vt)) + 1.0
	if r < THREE_EPSILON:
		if abs(vf[0]) > abs(vf[2]):
			q = [-vf[1], vf[0], 0.0, 0.0]
		else:
			q = [0.0, -vf[2], vf[1], 0.0]
	else:
		q = [vf[1] * vt[2] - vf[2] * vt[1], vf[2] * vt[0] - vf[0] * vt[2], vf[0] * vt[1] - vf[1] * vt[0], r]
	return qnorm(np.array(q))


def rotate(q, v):
	return quat_to_mat3(q) @ v


def euler_xyz_to_quat(e):
	"""three.js Quaternion.setFromEuler, order XYZ; e is (B,3) in radians."""
	c1, c2, c3 = np.cos(e[:, 0] / 2), np.cos(e[:, 1] / 2), np.cos(e[:, 2] / 2)
	s1, s2, s3 = np.sin(e[:, 0] / 2), np.sin(e[:, 1] / 2), np.sin(e[:, 2] / 2)
	return np.stack([s1 * c2 * c3 + c1 * s2 * s3, c1 * s2 * c3 - s1 * c2 * s3,
		c1 * c2 * s3 + s1 * s2 * c3, c1 * c2 * c3 - s1 * s2 * s3], axis=1)


# ------------------------------------------------------------------ glb io

def read_glb(path):
	data = Path(path).read_bytes()
	magic, _version, _length = struct.unpack_from("<III", data, 0)
	if magic != GLB_MAGIC:
		raise ValueError("not a glb: %s" % path)
	off = 12
	doc = None
	binary = b""
	while off < len(data):
		size, kind = struct.unpack_from("<II", data, off)
		chunk = data[off + 8:off + 8 + size]
		if kind == CHUNK_JSON:
			doc = json.loads(chunk.decode("utf-8"))
		elif kind == CHUNK_BIN:
			binary = bytes(chunk)
		off += 8 + size
	return doc, binary


def read_accessor(doc, binary, index):
	a = doc["accessors"][index]
	bv = doc["bufferViews"][a["bufferView"]]
	comps = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}[a["type"]]
	dtype = {COMP_FLOAT: "<f4", COMP_USHORT: "<u2", COMP_UINT: "<u4", 5121: "u1"}[a["componentType"]]
	off = bv.get("byteOffset", 0) + a.get("byteOffset", 0)
	return np.frombuffer(binary, dtype=dtype, count=a["count"] * comps, offset=off).reshape(a["count"], comps)


def view_bytes(doc, binary, index):
	bv = doc["bufferViews"][index]
	return binary[bv.get("byteOffset", 0):bv.get("byteOffset", 0) + bv["byteLength"]]


class Packer:
	"""Collects bufferViews and accessors into one binary buffer, 4-byte aligned."""

	def __init__(self):
		self.blob = bytearray()
		self.views = []
		self.accessors = []

	def view(self, data, target=None):
		while len(self.blob) % 4:
			self.blob.append(0)
		entry = {"buffer": 0, "byteOffset": len(self.blob), "byteLength": len(data)}
		if target:
			entry["target"] = target
		self.blob += data
		self.views.append(entry)
		return len(self.views) - 1

	def accessor(self, array, comp_type, kind, target=None, minmax=False, normalized=False):
		dtype = {COMP_FLOAT: "<f4", COMP_USHORT: "<u2", COMP_UINT: "<u4"}[comp_type]
		arr = np.ascontiguousarray(array, dtype=dtype)
		entry = {"bufferView": self.view(arr.tobytes(), target), "componentType": comp_type, "count": int(arr.shape[0]), "type": kind}
		if normalized:
			entry["normalized"] = True
		if minmax:
			flat = arr.reshape(arr.shape[0], -1)
			entry["min"] = [float(x) for x in flat.min(axis=0)]
			entry["max"] = [float(x) for x in flat.max(axis=0)]
		self.accessors.append(entry)
		return len(self.accessors) - 1


def write_glb(path, doc, packer):
	doc["buffers"] = [{"byteLength": len(packer.blob) + ((-len(packer.blob)) % 4)}]
	doc["bufferViews"] = packer.views
	doc["accessors"] = packer.accessors
	text = json.dumps(doc, separators=(",", ":")).encode("utf-8")
	text += b" " * ((-len(text)) % 4)
	blob = bytes(packer.blob) + b"\x00" * ((-len(packer.blob)) % 4)
	total = 12 + 8 + len(text) + 8 + len(blob)
	with open(path, "wb") as handle:
		handle.write(struct.pack("<III", GLB_MAGIC, 2, total))
		handle.write(struct.pack("<II", len(text), CHUNK_JSON) + text)
		handle.write(struct.pack("<II", len(blob), CHUNK_BIN) + blob)


# ------------------------------------------------------------------ the rig (source skeleton baked to the game frame)

def node_local(node):
	if "matrix" in node:
		m = np.array(node["matrix"], dtype=np.float64).reshape(4, 4).T
		t, q, s = decompose(m)
	else:
		t = np.array(node.get("translation", [0, 0, 0]), dtype=np.float64)
		q = np.array(node.get("rotation", [0, 0, 0, 1]), dtype=np.float64)
		s = np.array(node.get("scale", [1, 1, 1]), dtype=np.float64)
	return t, q, s


class Rig:
	def __init__(self, source_path, height_m):
		doc, binary = read_glb(source_path)
		self.doc, self.binary = doc, binary
		nodes = doc["nodes"]
		parent = {}
		for i, n in enumerate(nodes):
			for c in n.get("children", []):
				parent[c] = i
		world = {}

		def world_of(i):
			if i not in world:
				t, q, s = node_local(nodes[i])
				local = compose(t, q, s)
				world[i] = local if i not in parent else world_of(parent[i]) @ local
			return world[i]

		skin = doc["skins"][0]
		self.joint_src = list(skin["joints"])
		self.joint_names = [nodes[j]["name"] for j in self.joint_src]
		mesh_node = [i for i, n in enumerate(nodes) if "mesh" in n][0]
		hips_src = [i for i, n in enumerate(nodes) if n.get("name") == BONE_PREFIX + "Hips"][0]
		armature = parent[hips_src]
		by_name = {n.get("name"): i for i, n in enumerate(nodes)}

		# the bone tree in DFS order (Hips first); only skin joints are kept, nodes the skin does not need are dropped
		order = []
		joint_lookup = set(self.joint_src)

		def walk(i):
			order.append(i)
			for c in nodes[i].get("children", []):
				if c in joint_lookup:
					walk(c)

		walk(hips_src)
		require(len(order) == len(joint_lookup), "%s: %d skin joints are not reachable through joints from Hips" % (source_path.name, len(joint_lookup) - len(order)))
		self.order = order
		self.index = {src: k for k, src in enumerate(order)}
		self.parent_idx = [self.index[parent[src]] if parent[src] in self.index else -1 for src in order]
		self.names = [nodes[src].get("name") for src in order]
		self.short = [n[len(BONE_PREFIX):] if n and n.startswith(BONE_PREFIX) else n for n in self.names]
		self.short_index = {nm: k for k, nm in enumerate(self.short)}
		self.joint_idx = [self.index[j] for j in self.joint_src]
		self.joint_set = set(self.joint_idx)

		# skin consistency: world * inverse bind must equal the mesh node's world for every joint (rest skinning)
		ibm = read_accessor(doc, binary, skin["inverseBindMatrices"]).reshape(-1, 4, 4).transpose(0, 2, 1)
		mesh_world = world_of(mesh_node)
		self.skin_dev = max(float(np.abs(world_of(j) @ ibm[k] - mesh_world).max()) for k, j in enumerate(self.joint_src))

		prim = doc["meshes"][nodes[mesh_node]["mesh"]]["primitives"][0]
		self.pos_src = read_accessor(doc, binary, prim["attributes"]["POSITION"]).astype(np.float64)
		self.nrm_src = read_accessor(doc, binary, prim["attributes"]["NORMAL"]).astype(np.float64)
		self.uv_src = read_accessor(doc, binary, prim["attributes"]["TEXCOORD_0"])
		self.joints_src = read_accessor(doc, binary, prim["attributes"]["JOINTS_0"])
		self.weights_src = read_accessor(doc, binary, prim["attributes"]["WEIGHTS_0"]).astype(np.float64)
		self.index_src = read_accessor(doc, binary, prim["indices"]).reshape(-1)
		self.mesh_world = mesh_world
		self.material_src = doc["materials"][prim["material"]]

		# viewer.js loadModel: face +Z (snapped quarter turn), ground = lowest vertex, hips centred, scaled to height_m
		f = np.zeros(3)
		for side in SIDES:
			f += world_of(by_name[BONE_PREFIX + side + "ToeBase"])[:3, 3] - world_of(by_name[BONE_PREFIX + side + "Foot"])[:3, 3]
		self.facing_deg = round(math.atan2(f[0], f[2]) / DEG / 90.0) * 90
		ry = rot_y(-self.facing_deg * DEG)
		self.ry = ry
		world_pos = (ry @ mesh_world @ np.c_[self.pos_src, np.ones(len(self.pos_src))].T).T[:, :3]
		self.ground_y = float(world_pos[:, 1].min())
		self.model_height = float(world_pos[:, 1].max() - self.ground_y)
		self.scale = height_m / self.model_height
		hips_world = ry @ world_of(hips_src)
		self.center = (float(hips_world[0, 3]), float(hips_world[2, 3]))
		s = self.scale
		self.shift = np.array([-self.center[0] * s, -self.ground_y * s, -self.center[1] * s])
		fix = np.eye(4)
		fix[:3, :3] = ry[:3, :3] * s
		fix[:3, 3] = self.shift
		inv_s = np.diag([1 / s, 1 / s, 1 / s, 1.0])

		# baked vertices: positions and normals in the game frame
		self.pos_out = (fix @ mesh_world @ np.c_[self.pos_src, np.ones(len(self.pos_src))].T).T[:, :3]
		rot = (ry @ mesh_world)[:3, :3] / np.linalg.norm(mesh_world[:3, :3], axis=0)
		nrm = self.nrm_src @ rot.T
		self.nrm_out = nrm / np.linalg.norm(nrm, axis=1, keepdims=True)

		# rest local TRS in the game frame: translations scaled, Hips takes the whole parent chain
		n = len(order)
		self.rest_t = np.zeros((n, 3))
		self.rest_q = np.zeros((n, 4))
		self.scl = np.zeros((n, 3))
		for k, src in enumerate(order):
			t, q, sc = node_local(nodes[src])
			if k == 0:
				t, q, sc = decompose(fix @ world_of(src) @ inv_s)
			else:
				t = t * s
			self.rest_t[k], self.rest_q[k], self.scl[k] = t, q, sc
		self.rest_world = self.fk_matrices(self.rest_q, self.rest_t[0])
		self.rest_wq = np.array([world_quat(m) for m in self.rest_world])
		# inverse binds carry the source's own binds into the game frame, so skinning equals the viewer's (three.js) skinning
		# even where the source binds differ from its rest pose by a fraction of a millimetre
		to_game = np.diag([s, s, s, 1.0])
		from_game = np.linalg.inv(fix @ mesh_world)
		self.ibm_out = [to_game @ ibm[k] @ from_game for k in range(len(self.joint_src))]

	def fk_matrices(self, quats, hips_t):
		out = [None] * len(self.order)
		for k in range(len(self.order)):
			t = hips_t if k == 0 else self.rest_t[k]
			local = compose(t, quats[k], self.scl[k])
			p = self.parent_idx[k]
			out[k] = local if p < 0 else out[p] @ local
		return out

	def fk_joint_positions(self, quats, hips_t):
		mats = self.fk_matrices(quats, hips_t)
		return np.array([mats[k][:3, 3] for k in self.joint_idx])


# ------------------------------------------------------------------ one animation: the viewer's pose, ported

class Clip:
	def __init__(self, rig, path):
		self.rig = rig
		a = json.loads(Path(path).read_text(encoding="utf-8"))
		self.doc = a
		self.name = a["action"]
		n = a.get("frames", DEFAULT_FRAMES)
		self.n = n
		self.loop = a.get("loop") is not False
		keys = a["keys"]
		require(len(keys) == n, "%s: %d keys, expected %d" % (self.name, len(keys), n))
		fms = a.get("frame_ms") or DEFAULT_FRAME_MS
		key_ms = a.get("key_ms")
		self.seg_ms = [float(key_ms[k]) if key_ms and key_ms[k] > 0 else float(fms) for k in range(n)]
		self.t_key = [0.0]
		for k in range(n):
			self.t_key.append(self.t_key[-1] + self.seg_ms[k])
		# the euler channels: bones named in any key (and present in the model), missing entries are zero
		names = []
		for key in keys:
			for nm in key.get("rot", {}):
				if nm in rig.short_index and rig.short_index[nm] in rig.joint_set and nm not in names:
					names.append(nm)
		self.anim_bones = [rig.short_index[nm] for nm in names]
		self.eul = np.array([[key.get("rot", {}).get(nm, [0.0, 0.0, 0.0]) for nm in names] for key in keys], dtype=np.float64)
		self.root = np.array([key.get("root", [0.0, 0.0, 0.0]) for key in keys], dtype=np.float64)
		# An authored path can pass around another limb between two original sprite poses.
		# The offsets are in the same model-space degrees and metres as the main keys.
		self.subdivisions = 0
		if "subframe_offsets" in a:
			path = a["subframe_offsets"]
			self.subdivisions = path["subdivisions"]
			offsets = path["keys"]
			require(isinstance(self.subdivisions, int) and self.subdivisions > 1,
				"%s: invalid subframe subdivisions" % self.name)
			expected = (n if self.loop else n - 1) * self.subdivisions + (0 if self.loop else 1)
			require(len(offsets) == expected, "%s: %d subframes, expected %d" % (self.name, len(offsets), expected))
			self.sub_rot = np.array([[key.get("rot", {}).get(nm, [0., 0., 0.]) for nm in names] for key in offsets])
			self.sub_root = np.array([key.get("root", [0., 0., 0.]) for key in offsets])
		ab = self.anim_bones
		# A = qL * inverse(qW) per animated bone (viewer applyPose); Hips uses its game-frame rest local
		self.A = qmul(rig.rest_q[ab], qconj(rig.rest_wq[ab]))
		self.qw = rig.rest_wq[ab]
		self.cache = {}
		self.plant = None
		self.feet_rest = None
		self.reach_warned = False
		self.build_foot_cache()

	# viewer.js sample(): Catmull-Rom, wrapped for loops, clamped for one-shots
	def catmull(self, vals, seg, u):
		n = len(vals)
		def v(i):
			return vals[i % n] if self.loop else vals[min(max(i, 0), n - 1)]
		p1 = v(seg)
		if u < KEY_EXACT:
			return p1
		p0, p2, p3 = v(seg - 1), v(seg + 1), v(seg + 2)
		return 0.5 * (2 * p1 + (-p0 + p2) * u + (2 * p0 - 5 * p1 + 4 * p2 - p3) * u * u + (-p0 + 3 * p1 - 3 * p2 + p3) * u * u * u)

	def fk_pose(self, seg, u):
		"""applyPose without the foot lock: local quaternions of every node and the Hips translation."""
		rig = self.rig
		quats = rig.rest_q.copy()
		e = self.catmull(self.eul, seg, u)
		root = self.catmull(self.root, seg, u)
		if self.subdivisions:
			t = (seg + u) * self.subdivisions
			frame = int(t)
			e = e + self.catmull(self.sub_rot, frame, t - frame)
			root = root + self.catmull(self.sub_root, frame, t - frame)
		if self.anim_bones:
			qe = euler_xyz_to_quat(e * DEG)
			quats[self.anim_bones] = qmul(qmul(self.A, qe), self.qw)
		hips_t = rig.rest_t[0] + root
		return quats, hips_t

	def build_foot_cache(self):
		rig = self.rig
		ids = {}
		for side in SIDES:
			for part in LEG_CHAIN + ["ToeBase"]:
				if side + part not in rig.short_index:
					return
			ids[side] = [rig.short_index[side + p] for p in LEG_CHAIN]
		self.leg_ids = ids
		self.toe_ids = {side: rig.short_index[side + "ToeBase"] for side in SIDES}
		rest = rig.rest_world
		self.feet_rest = {}
		for side in SIDES:
			self.feet_rest[side] = (float("%.3f" % rest[ids[side][2]][1, 3]), float("%.3f" % rest[self.toe_ids[side]][1, 3]))
		data = []
		for k in range(self.n):
			quats, hips_t = self.fk_pose(k, 0.0)
			mats = rig.fk_matrices(quats, hips_t)
			row = {}
			for side in SIDES:
				foot = mats[ids[side][2]]
				row[side] = {"pos": foot[:3, 3].copy(), "quat": world_quat(foot), "up": foot[1, 3], "toe_up": mats[self.toe_ids[side]][1, 3]}
			data.append(row)
		count = self.n if self.loop else self.n - 1
		plant = []
		for k in range(count):
			a, b = data[k], data[(k + 1) % self.n]
			seg = {}
			for side in SIDES:
				rf, rt = self.feet_rest[side]
				on_ground = all(abs(r[side]["up"] - rf) <= PLANT_UP_TOL and abs(r[side]["toe_up"] - rt) <= PLANT_UP_TOL for r in (a, b))
				slide = math.hypot(b[side]["pos"][0] - a[side]["pos"][0], b[side]["pos"][2] - a[side]["pos"][2])
				seg[side] = bool(on_ground and slide <= PLANT_SLIDE_TOL)
			plant.append(seg)
		self.foot_keys = data
		self.plant = plant

	def foot_lock(self, seg, u, quats, hips_t):
		if self.plant is None or seg >= len(self.plant) or u < KEY_EXACT:
			return
		locked = [s for s in SIDES if self.plant[seg][s]]
		if not locked:
			return
		mats = self.rig.fk_matrices(quats, hips_t)
		a, b = self.foot_keys[seg], self.foot_keys[(seg + 1) % self.n]
		for side in locked:
			self.solve_leg(side, a[side], b[side], u, quats, mats)

	def solve_leg(self, side, ka, kb, u, quats, mats):
		up_i, leg_i, foot_i = self.leg_ids[side]
		target = ka["pos"] + (kb["pos"] - ka["pos"]) * u
		ankle = mats[foot_i][:3, 3]
		if np.linalg.norm(ankle - target) < LOCK_SKIP:
			return
		hip, knee = mats[up_i][:3, 3], mats[leg_i][:3, 3]
		upper, lower = np.linalg.norm(hip - knee), np.linalg.norm(knee - ankle)
		direction = target - hip
		d = np.linalg.norm(direction)
		reach = upper + lower - REACH_MARGIN
		if d > reach:
			self.reach_warned = True
			d = reach
		d = max(d, abs(upper - lower) + REACH_MARGIN)
		direction = direction / np.linalg.norm(direction)
		pole = knee - hip
		pole = pole - direction * np.dot(pole, direction)
		if np.dot(pole, pole) < LOCK_SKIP * LOCK_SKIP:
			pole = np.array([0.0, 0.0, 1.0]) - direction * direction[2]
		pole = pole / np.linalg.norm(pole)
		along = (upper * upper - lower * lower + d * d) / (2 * d)
		knee2 = hip + direction * along + pole * math.sqrt(max(upper * upper - along * along, 0.0))
		reached = hip + direction * d
		q1 = from_unit_vectors((knee - hip) / np.linalg.norm(knee - hip), (knee2 - hip) / np.linalg.norm(knee2 - hip))
		ankle_dir = rotate(q1, ankle - knee)
		ankle_dir = ankle_dir / np.linalg.norm(ankle_dir)
		to = reached - knee2
		q2 = from_unit_vectors(ankle_dir, to / np.linalg.norm(to))
		w_up, w_leg = world_quat(mats[up_i]), world_quat(mats[leg_i])
		parent_q = world_quat(mats[self.rig.parent_idx[up_i]])
		new_up = qmul(q1, w_up)
		new_leg = qmul(qmul(q2, q1), w_leg)
		quats[up_i] = qmul(qconj(parent_q), new_up)
		quats[leg_i] = qmul(qconj(new_up), new_leg)
		quats[foot_i] = qmul(qconj(new_leg), slerp(ka["quat"], kb["quat"], u))

	def pose(self, seg, u):
		key = (seg, round(u, 12))
		got = self.cache.get(key)
		if got is None:
			quats, hips_t = self.fk_pose(seg, u)
			self.foot_lock(seg, u, quats, hips_t)
			got = (quats, hips_t)
			self.cache[key] = got
		return got


# ------------------------------------------------------------------ sampling and refinement

class Sample:
	__slots__ = ("ms", "seg", "u")

	def __init__(self, ms, seg, u):
		self.ms, self.seg, self.u = ms, seg, u


def interval_error(clip, a, b):
	"""Largest joint distance (m) between the viewer's pose and the linear blend of the interval's ends, tested at
	the quarter, middle and three-quarter points."""
	if a.seg == b.seg and a.u == b.u:
		return 0.0
	ub = b.u if b.seg == a.seg else 1.0
	qa, ha = clip.pose(a.seg, a.u)
	qb, hb = clip.pose(b.seg, b.u)
	rig = clip.rig
	idx = rig.joint_idx
	worst = 0.0
	for frac in REFINE_FRACTIONS:
		qm, hm = clip.pose(a.seg, a.u + frac * (ub - a.u))
		lin = qa.copy()
		lin[idx] = slerp_many(qa[idx], qb[idx], frac)
		pa = rig.fk_joint_positions(lin, ha + (hb - ha) * frac)
		pb = rig.fk_joint_positions(qm, hm)
		worst = max(worst, float(np.linalg.norm(pa - pb, axis=1).max()))
	return worst


def sample_clip(clip):
	n = clip.n
	nseg = n if clip.loop else n - 1
	t = clip.t_key
	samples = []
	step = 1000.0 / SAMPLE_HZ
	for k in range(nseg):
		samples.append(Sample(t[k], k, 0.0))
		m = int(math.floor(t[k] / step)) + 1
		while m * step < t[k + 1] - END_EPS_MS:
			ms = m * step
			if ms > t[k] + END_EPS_MS:
				samples.append(Sample(ms, k, (ms - t[k]) / clip.seg_ms[k]))
			m += 1
	if clip.loop:
		samples.append(Sample(t[n], 0, 0.0))
	else:
		samples.append(Sample(t[n - 1], n - 1, 0.0))
		samples.append(Sample(t[n], n - 1, 0.0))
	# refine: insert midpoints where linear playback drifts from the viewer curve
	out = []
	worst = 0.0

	def refine(a, b):
		nonlocal worst
		err = interval_error(clip, a, b)
		if err > REFINE_TOL_M and (b.ms - a.ms) > 2 * MIN_STEP_MS:
			ub = b.u if b.seg == a.seg else 1.0
			mid = Sample(0.5 * (a.ms + b.ms), a.seg, 0.5 * (a.u + ub))
			refine(a, mid)
			refine(mid, b)
		else:
			worst = max(worst, err)
			out.append(a)

	for a, b in zip(samples[:-1], samples[1:]):
		refine(a, b)
	out.append(samples[-1])
	return out, worst


def bake_tracks(clip, samples):
	rig = clip.rig
	poses = [clip.pose(s.seg, s.u) for s in samples]
	rot = np.array([[p[0][i] for p in poses] for i in rig.joint_idx])        # (joint, sample, 4)
	for j in range(rot.shape[0]):
		for i in range(1, rot.shape[1]):
			if np.dot(rot[j, i - 1], rot[j, i]) < 0:
				rot[j, i] = -rot[j, i]
	rot = qnorm(rot)
	hips = np.array([p[1] for p in poses])
	return rot, hips


# ------------------------------------------------------------------ textures

def reduce_float(array):
	"""Lanczos reduction of a float32 image to MASK_SIZE (kept in float, no clipping)."""
	img = Image.fromarray(np.ascontiguousarray(array, dtype=np.float32), mode="F")
	return np.asarray(img.resize((MASK_SIZE, MASK_SIZE), Image.Resampling.LANCZOS), dtype=np.float64)


def nearest_valid(valid):
	"""Jump flooding: (row, column) of the nearest True texel for every texel."""
	h, w = valid.shape
	yy, xx = np.indices((h, w), dtype=np.int32)
	sy = np.where(valid, yy, -1).astype(np.int32)
	sx = np.where(valid, xx, -1).astype(np.int32)
	step = max(h, w) // 2
	while step >= 1:
		best = np.where(sy >= 0, (sy - yy).astype(np.int64) ** 2 + (sx - xx).astype(np.int64) ** 2, np.iinfo(np.int64).max)
		for dy in (-step, 0, step):
			for dx in (-step, 0, step):
				if dy == 0 and dx == 0:
					continue
				cy = np.full_like(sy, -1)
				cx = np.full_like(sx, -1)
				ys, yd = (slice(dy, h), slice(0, h - dy)) if dy > 0 else ((slice(0, h + dy), slice(-dy, h)) if dy < 0 else (slice(0, h), slice(0, h)))
				xs, xd = (slice(dx, w), slice(0, w - dx)) if dx > 0 else ((slice(0, w + dx), slice(-dx, w)) if dx < 0 else (slice(0, w), slice(0, w)))
				cy[ys, xs] = sy[yd, xd]
				cx[ys, xs] = sx[yd, xd]
				dist = np.where(cy >= 0, (cy - yy).astype(np.int64) ** 2 + (cx - xx).astype(np.int64) ** 2, np.iinfo(np.int64).max)
				better = dist < best
				sy = np.where(better, cy, sy)
				sx = np.where(better, cx, sx)
				best = np.where(better, dist, best)
		step //= 2
	require(bool((sy >= 0).all()), "mask padding left texels without an island")
	return sy, sx


def compute_tangents(pos, nrm, uv, tris):
	"""Per-vertex tangents (x, y, z, w) from POSITION, NORMAL and TEXCOORD_0.

	T = dP/du, bitangent = dP/d(-v): the glTF / OpenGL convention (green = up in the image), which this normal map
	uses (see README). Corner-angle weighted, orthogonalised against the normal; w = handedness of (T, B, N)."""
	count = len(pos)
	acc_t, acc_b = np.zeros((count, 3)), np.zeros((count, 3))
	p0, p1, p2 = pos[tris[:, 0]], pos[tris[:, 1]], pos[tris[:, 2]]
	e1, e2 = p1 - p0, p2 - p0
	d1, d2 = uv[tris[:, 1]] - uv[tris[:, 0]], uv[tris[:, 2]] - uv[tris[:, 0]]
	det = d1[:, 0] * d2[:, 1] - d2[:, 0] * d1[:, 1]
	ok = np.abs(det) > TANGENT_MIN_DET
	r = np.where(ok, 1.0 / np.where(ok, det, 1.0), 0.0)[:, None]
	tan_t = (e1 * d2[:, 1:2] - e2 * d1[:, 1:2]) * r
	tan_b = -((e2 * d1[:, 0:1] - e1 * d2[:, 0:1]) * r)
	tan_t = tan_t / np.maximum(np.linalg.norm(tan_t, axis=1, keepdims=True), 1e-30)
	tan_b = tan_b / np.maximum(np.linalg.norm(tan_b, axis=1, keepdims=True), 1e-30)
	for corner in range(3):
		a = pos[tris[:, (corner + 1) % 3]] - pos[tris[:, corner]]
		b = pos[tris[:, (corner + 2) % 3]] - pos[tris[:, corner]]
		cos = np.sum(a * b, axis=1) / np.maximum(np.linalg.norm(a, axis=1) * np.linalg.norm(b, axis=1), 1e-30)
		weight = (np.arccos(np.clip(cos, -1.0, 1.0)) * ok)[:, None]
		np.add.at(acc_t, tris[:, corner], tan_t * weight)
		np.add.at(acc_b, tris[:, corner], tan_b * weight)
	t = acc_t - nrm * np.sum(nrm * acc_t, axis=1, keepdims=True)
	length = np.linalg.norm(t, axis=1)
	bad = length < TANGENT_MIN_LENGTH
	axis = np.where((np.abs(nrm[:, 0]) < 0.9)[:, None], np.array([1.0, 0.0, 0.0]), np.array([0.0, 1.0, 0.0]))
	t[bad] = np.cross(nrm[bad], axis[bad])
	t = t / np.linalg.norm(t, axis=1, keepdims=True)
	w = np.where(np.sum(np.cross(nrm, t) * acc_b, axis=1) < 0, -1.0, 1.0)
	return np.column_stack([t, w]), int(bad.sum())


def reduce_textures(sex, rig, report):
	info = SEXES[sex]
	doc, binary = rig.doc, rig.binary
	images = doc["images"]
	base_view = images[doc["textures"][doc["materials"][0]["pbrMetallicRoughness"]["baseColorTexture"]["index"]]["source"]]["bufferView"]
	normal_view = images[doc["textures"][doc["materials"][0]["normalTexture"]["index"]]["source"]]["bufferView"]
	base = Image.open(io.BytesIO(view_bytes(doc, binary, base_view))).convert("RGB")
	base_small = base.resize((BASE_SIZE, BASE_SIZE), Image.Resampling.LANCZOS)
	buf = io.BytesIO()
	base_small.save(buf, format="JPEG", quality=BASE_JPEG_QUALITY)
	base_bytes = buf.getvalue()
	normal_bytes = view_bytes(doc, binary, normal_view)
	norm_img = Image.open(io.BytesIO(normal_bytes))
	require(norm_img.size == (BASE_SIZE, BASE_SIZE), "%s: normal map is %s, expected %d square" % (sex, norm_img.size, BASE_SIZE))
	# island coverage = the master's alpha (UV islands plus their 4 px rim, where the masks carry values)
	alpha = np.asarray(Image.open(TEXTURES / ("%s_basecolor_master.png" % info["base"])).getchannel("A")) > 0
	require(alpha.shape == (base.size[1], base.size[0]), "%s: master alpha %s vs base %s" % (sex, alpha.shape, base.size))
	cover = reduce_float(alpha.astype(np.float32))
	valid = cover >= ISLAND_VALID
	masks = {}
	for kind in ("skin", "underwear"):
		m = Image.open(TEXTURES / ("%s_%s_mask.png" % (info["base"], kind)))
		require(m.size == base.size, "%s: %s mask %s vs base %s" % (sex, kind, m.size, base.size))
		if m.mode != "L":
			m = m.convert("L")
		# island-weighted reduction: empty space does not darken island edges
		weighted = reduce_float(np.asarray(m, dtype=np.float32) * alpha) / np.clip(cover, 1e-6, 1.0)      # ringing above 1 must not darken interior texels
		masks[kind] = np.clip(np.rint(weighted), 0, MAX_BYTE).astype(np.int32)
	total = masks["skin"] + masks["underwear"]
	over = total > MAX_BYTE
	report["mask_texels_over_255_before_fix"] = int(over.sum())
	if over.any():
		scale = MAX_BYTE / total[over]
		for kind in masks:
			masks[kind][over] = np.floor(masks[kind][over] * scale).astype(np.int32)
	require(int((masks["skin"] + masks["underwear"]).max()) <= MAX_BYTE, "%s: tint mask still over 255 after the fix" % sex)
	# true region means of the exported base colour, weighted by the UNPADDED mask (padding would skew a load-time mean)
	pixels = np.asarray(Image.open(io.BytesIO(base_bytes)).convert("RGB"), dtype=np.float64)
	means = {}
	for kind in masks:
		weight = np.where(valid, masks[kind], 0).astype(np.float64)
		means[kind] = [round(float((pixels[..., c] * weight).sum() / weight.sum()), 3) for c in range(3)]
	report["tint_region_mean_rgb"] = means
	# edge padding: every texel outside the islands takes the value of its nearest island texel (both channels together,
	# so skin + underwear keeps its bound), which keeps island-edge values through the mip chain
	sy, sx = nearest_valid(valid)
	empty = ~valid
	for kind in masks:
		masks[kind][empty] = masks[kind][sy[empty], sx[empty]]
	report["mask_padded_texels"] = int(empty.sum())
	tint = np.zeros((MASK_SIZE, MASK_SIZE, 3), dtype=np.uint8)
	tint[..., 0] = masks["skin"]
	tint[..., 1] = masks["underwear"]
	buf = io.BytesIO()
	Image.fromarray(tint, "RGB").save(buf, format="PNG", optimize=True)
	report["mask_skin_texels"] = int((masks["skin"] > 0).sum())
	report["mask_underwear_texels"] = int((masks["underwear"] > 0).sum())
	return base_bytes, normal_bytes, buf.getvalue()


# ------------------------------------------------------------------ assemble the glb

def build(sex):
	t0 = time.time()
	info = SEXES[sex]
	clips_docs = {}
	heights = set()
	for action in ACTIONS:
		p = ANIMS / ("%s_%s.json" % (sex, action))
		d = json.loads(p.read_text(encoding="utf-8"))
		require(d["model"] == info["glb"], "%s: model is %s, expected %s" % (p.name, d["model"], info["glb"]))
		heights.add(d["height_m"])
		clips_docs[action] = p
	require(len(heights) == 1, "height_m differs across %s anims: %s" % (sex, sorted(heights)))
	height_m = heights.pop()
	rig = Rig(MODELS / info["glb"], height_m)
	report = {"sex": sex, "source": info["glb"], "height_m": height_m, "model_height_source_units": rig.model_height,
		"scale": rig.scale, "facing_deg": rig.facing_deg, "skin_rest_deviation": rig.skin_dev,
		"vertices": int(len(rig.pos_out)), "triangles": int(len(rig.index_src) // 3)}
	base_bytes, normal_bytes, tint_bytes = reduce_textures(sex, rig, report)
	report["textures_seconds"] = round(time.time() - t0, 2)

	pk = Packer()
	# weights: renormalised to sum 1 (float source is quantised to 1/255)
	w = rig.weights_src
	sums = w.sum(axis=1)
	report["weights_sum_min_before"] = float(sums.min())
	report["weights_sum_max_before"] = float(sums.max())
	require(sums.min() > 0.5, "%s: a vertex has no skin weight" % sex)
	w_out = (w / sums[:, None]).astype(np.float32)
	report["weights_max_change"] = float(np.abs(w_out - w).max())
	idx_type = COMP_UINT if len(rig.pos_out) > 65535 else COMP_USHORT
	a_pos = pk.accessor(rig.pos_out, COMP_FLOAT, "VEC3", TARGET_ARRAY, minmax=True)
	a_nrm = pk.accessor(rig.nrm_out, COMP_FLOAT, "VEC3", TARGET_ARRAY)
	tangents, fallback = compute_tangents(rig.pos_out, rig.nrm_out, rig.uv_src.astype(np.float64), rig.index_src.reshape(-1, 3).astype(np.int64))
	report["tangent_fallback_vertices"] = fallback
	report["tangent_convention"] = "glTF / OpenGL: green = +Y up in the image (-dP/dv), w = handedness of (T, B, N)"
	a_tan = pk.accessor(tangents, COMP_FLOAT, "VEC4", TARGET_ARRAY)
	a_uv = pk.accessor(rig.uv_src, COMP_FLOAT, "VEC2", TARGET_ARRAY)
	a_jnt = pk.accessor(rig.joints_src, COMP_USHORT, "VEC4", TARGET_ARRAY)
	a_wgt = pk.accessor(w_out, COMP_FLOAT, "VEC4", TARGET_ARRAY)
	a_idx = pk.accessor(rig.index_src, idx_type, "SCALAR", TARGET_ELEMENT)
	ibm = np.array([m.T.reshape(-1) for m in rig.ibm_out])
	a_ibm = pk.accessor(ibm, COMP_FLOAT, "MAT4")
	img_base = pk.view(base_bytes)
	img_norm = pk.view(normal_bytes)
	img_tint = pk.view(tint_bytes)

	# nodes: 0 root, 1 body, then the bone tree
	nodes = [{"name": "player_" + sex, "children": [1, 2]}, {"name": "body", "mesh": 0, "skin": 0}]
	base_node = 2
	for k in range(len(rig.order)):
		node = {"name": rig.names[k], "translation": [float(x) for x in rig.rest_t[k]],
			"rotation": [float(x) for x in rig.rest_q[k]]}
		if np.abs(rig.scl[k] - 1.0).max() > 1e-6:
			node["scale"] = [float(x) for x in rig.scl[k]]
		kids = [base_node + c for c in range(len(rig.order)) if rig.parent_idx[c] == k]
		if kids:
			node["children"] = kids
		nodes.append(node)
	joints = [base_node + i for i in rig.joint_idx]

	# animations
	animations = []
	clip_report = {}
	for action in ACTIONS:
		tc = time.time()
		clip = Clip(rig, clips_docs[action])
		require(clip.name == action, "%s: action field is %s" % (clips_docs[action].name, clip.name))
		samples, internal = sample_clip(clip)
		rot, hips = bake_tracks(clip, samples)
		times = np.array([s.ms / 1000.0 for s in samples], dtype=np.float32)
		short = np.array([0.0, times[-1]], dtype=np.float32)
		a_time = pk.accessor(times, COMP_FLOAT, "SCALAR", minmax=True)
		a_short = pk.accessor(short, COMP_FLOAT, "SCALAR", minmax=True)
		channels, samplers = [], []
		constant = 0
		for j in range(len(joints)):
			track = rot[j]
			if np.abs(track - track[0]).max() <= CONSTANT_TOL:
				constant += 1
				out = pk.accessor(np.stack([track[0], track[0]]).astype(np.float32), COMP_FLOAT, "VEC4")
				inp = a_short
			else:
				out = pk.accessor(track.astype(np.float32), COMP_FLOAT, "VEC4")
				inp = a_time
			samplers.append({"input": inp, "output": out, "interpolation": "LINEAR"})
			channels.append({"sampler": len(samplers) - 1, "target": {"node": joints[j], "path": "rotation"}})
		out = pk.accessor(hips.astype(np.float32), COMP_FLOAT, "VEC3")
		samplers.append({"input": a_time, "output": out, "interpolation": "LINEAR"})
		channels.append({"sampler": len(samplers) - 1, "target": {"node": base_node, "path": "translation"}})
		key_times = [round(x / 1000.0, 6) for x in clip.t_key[:clip.n]]
		extras = {"loop": clip.loop, "duration_s": round(float(times[-1]), 6), "key_times_s": key_times}
		if "equipped_wrist_rotations" in clip.doc:
			wrists = clip.doc["equipped_wrist_rotations"]
			require(isinstance(wrists, dict) and all(j in ("LeftHand", "RightHand") and j in rig.short_index
				and isinstance(q, list) and len(q) == 4 and all(isinstance(x, (int, float)) and math.isfinite(x) for x in q)
				and abs(sum(x*x for x in q) - 1.0) < 1e-4 for j, q in wrists.items()), "%s: invalid equipped wrist rotation" % action)
			extras["equipped_wrist_rotations"] = wrists
		animations.append({"name": action, "channels": channels, "samplers": samplers, "extras": extras})
		clip_report[action] = {"duration_s": round(float(times[-1]), 6), "loop": clip.loop, "frames": clip.n, "samples": len(samples),
			"constant_joint_tracks": constant, "foot_lock_reach_warning": clip.reach_warned,
			"internal_max_midpoint_error_mm": round(internal * 1000.0, 4), "bake_seconds": round(time.time() - tc, 2)}
		print("  %s %s: %d samples, %.3f s, midpoint error %.3f mm, %.1f s" % (sex, action, len(samples), times[-1], internal * 1000.0, time.time() - tc))
		sys.stdout.flush()

	doc = {
		"asset": {"version": "2.0", "generator": "export_new_player.py", "extras": {"sex": sex, "height_m": height_m, "up": "+Y", "facing": "+Z", "units": "metres", "ground": "y=0 at the lowest vertex", "origin_xz": "hips"}},
		"scene": 0, "scenes": [{"name": "player", "nodes": [0]}], "nodes": nodes,
		"meshes": [{"name": "body", "primitives": [{"attributes": {"POSITION": a_pos, "NORMAL": a_nrm, "TANGENT": a_tan, "TEXCOORD_0": a_uv, "JOINTS_0": a_jnt, "WEIGHTS_0": a_wgt}, "indices": a_idx, "material": 0, "mode": 4}]}],
		"skins": [{"name": "skin", "inverseBindMatrices": a_ibm, "joints": joints, "skeleton": base_node}],
		"materials": [{"name": "skin", "alphaMode": "OPAQUE", "doubleSided": bool(rig.material_src.get("doubleSided", True)),
			"pbrMetallicRoughness": {"baseColorTexture": {"index": 0, "texCoord": 0}, "metallicFactor": 0.0, "roughnessFactor": 0.9},
			"normalTexture": {"index": 1, "texCoord": 0}, "extras": {"tint_mask_texture": 2, "tint_region_mean_rgb": report["tint_region_mean_rgb"]}}],
		"textures": [{"source": 0, "sampler": 0, "name": "base_colour"}, {"source": 1, "sampler": 0, "name": "normal"}, {"source": 2, "sampler": 0, "name": "tint_mask"}],
		"images": [{"name": "base_colour_2048", "bufferView": img_base, "mimeType": "image/jpeg"},
			{"name": "normal_2048", "bufferView": img_norm, "mimeType": "image/png"},
			{"name": "tint_mask_2048", "bufferView": img_tint, "mimeType": "image/png"}],
		"samplers": [{"magFilter": 9729, "minFilter": 9987, "wrapS": 10497, "wrapT": 10497}],
		"animations": animations,
	}
	for sub in ("models", "reports"):
		(OUT / sub).mkdir(parents=True, exist_ok=True)
	for sub in ("game", "source", "animations"):
		if (OUT / sub / sex).exists():
			shutil.rmtree(OUT / sub / sex)             # stale files from an earlier run
		(OUT / sub / sex).mkdir(parents=True)
	path = OUT / "models" / ("player_%s.glb" % sex)
	write_glb(path, doc, pk)
	game = OUT / "game" / sex
	(game / "basecolor.jpg").write_bytes(base_bytes)
	(game / "normal.png").write_bytes(normal_bytes)
	(game / "tint_mask.png").write_bytes(tint_bytes)
	for name, suffix in SOURCE_FILES.items():
		shutil.copyfile(TEXTURES / ("%s_%s" % (info["base"], suffix)), OUT / "source" / sex / name)
	for action in ACTIONS:
		shutil.copyfile(clips_docs[action], OUT / "animations" / sex / ("%s.json" % action))
	report["clips"] = clip_report
	report["glb_bytes"] = path.stat().st_size
	report["bake_seconds"] = round(time.time() - t0, 2)
	(OUT / "reports" / ("player_%s.report.json" % sex)).write_text(json.dumps(report, indent="\t") + "\n", encoding="utf-8")
	print("%s: wrote %s (%.2f MB) in %.1f s" % (sex, path.name, path.stat().st_size / 1e6, time.time() - t0))
	return report


README_TEXT = """# Player models package

Rebuilt by `python src/tools/scripts/player_models/export_new_player.py` (any current directory). Checked by
`python src/tools/scripts/player_models/check_export.py`. Do not edit by hand: the next rebuild replaces everything here.

## Contents

- `models/player_male.glb`, `models/player_female.glb` - the game models: one skinned mesh `body`, one material `skin`,
  53 `mixamorig:` joints, 12 animation clips.
- `game/<sex>/basecolor.jpg` (2048 JPEG quality 90), `normal.png` (2048), `tint_mask.png` (2048 RGB PNG) - the exact
  images embedded in the GLB.
- `source/<sex>/basecolor_master.png`, `skin_mask.png`, `underwear_mask.png`, `uv_wire.png` - the 8192 editing masters
  (byte-identical copies). The UV layout must not change.
- `animations/<sex>/<action>.json` - the 12 authored animations per sex (byte-identical copies).
- `reports/player_<sex>.report.json` - sizes, clip sample counts, bake numbers and the checker's worst errors.

## Axes and units

Metres. +Y up, +Z is the character's front, +X is the character's left. The feet stand on y = 0 (lowest vertex) and the
hips are at x = z = 0 at rest. Male height 1.78 m, female 1.85 m. Hips carry the root motion (translation channel).

## Clips

Every joint has a rotation channel and Hips also has a translation channel. All samplers are LINEAR (quaternions slerp).
Each clip's `extras` holds `loop` (bool), `duration_s` and `key_times_s` (the authored key times in seconds).

LOOP_TABLE

- A loop ends at its full cycle with the end pose equal to key 0: wrap from the last sample to the first.
- A one-shot ends after its last key's hold and keeps that last pose. No return keys are baked: the game blends back.
- The viewer's foot lock (planted feet held between keys) is already baked into the tracks. Play them plainly.

## Material

One material `skin`, OPAQUE. Base colour and normal map use TEXCOORD_0. `materials[0].extras.tint_mask_texture` is the
glTF texture index of the tint mask: R = skin mask, G = underwear mask, B = 0, 8-bit. Skin + underwear never exceeds
255 per texel. A value of 255 means the region recolours fully, 0 leaves the base colour, in between blends partly.

`materials[0].extras.tint_region_mean_rgb` = `{"skin": [r, g, b], "underwear": [r, g, b]}`: the mean colour of each
region in the exported base colour, floats 0-255 in sRGB byte space, weighted by the mask before padding (island texels
only). Use these for a load-time recolour; a mean taken over the padded mask in the file would be wrong.

Mask edge padding: every texel outside the UV islands holds the value of its nearest island texel (both channels
together), and island edges are reduced from island texels only. Mip levels therefore keep edge values: the mean skin
mask at seam vertices is about 0.86 at LOD 0, 0.81 at LOD 3 and 0.81 at LOD 5 (male; female 0.84 / 0.79 / 0.78), where an
unpadded mask falls to about 0.52. Black features inside islands (eyes, lips, brows, nails) stay black at LOD 0.
Sample the mask with mipmaps on; do not clamp to LOD 0.

## Tangents

The mesh primitive has a TANGENT attribute (VEC4, float): xyz is a unit tangent orthogonal to the normal, w is the
handedness (+1 or -1) so that bitangent = cross(normal, tangent.xyz) * w. It is computed from POSITION, NORMAL and
TEXCOORD_0 (tangent = dP/du, bitangent = dP/d(-v), corner-angle weighted per vertex). The normal map is the glTF /
OpenGL kind: green = +Y = up in the image (the direction of decreasing v). Measured on both models: the tangent-space
red and green of the baked map correlate with the face tilt along the tangent and along that bitangent with the same sign
and similar size (male 0.20 and 0.19, female 0.07 and 0.06); the opposite (DirectX) green would give a negative sign.
The client must read the TANGENT attribute and must not generate tangents of its own.

## Animation JSON format (animations/<sex>/<action>.json)

Fields: `action`, `frames` (key count, default 8), `loop` (default true; false = one-shot), `frame_ms` (ms per key),
`key_ms` (optional list: ms from key k to k + 1 in place of `frame_ms`; a one-shot's last entry is its hold),
`height_m`, `keys` (one pose per frame) and sprite / camera fields used only by the authoring viewer.
Each key is `{"root": [x, y, z], "rot": {"<Bone>": [x, y, z]}}`.

- Bone names are Mixamo names without the `mixamorig:` prefix. A bone missing from a key means zero.
- `rot` values are degrees of a delta from the rest (T) pose, about the model axes as the bone sat at rest (X left,
  Y up, Z forward), applied X then Y then Z intrinsic (three.js Euler XYZ), carried along by the parent.
- `root` is metres added to the Hips position in model axes.
- Between keys the curve is Catmull-Rom per channel (wrapped for loops, clamped for one-shots). The GLB holds that curve
  already sampled (120 Hz, denser where needed), so the game never evaluates it.

## Game config

`data/player_models.json` is added by the game integration step. It is not part of this package.

## Rebuild

`python src/tools/scripts/player_models/export_new_player.py [male|female]` then
`python src/tools/scripts/player_models/check_export.py`. Inputs: `working/new_models` (models, textures, animation_work).
"""


def write_readme(reports):
	rows = ["| clip | kind | duration s | keys |", "|---|---|---|---|"]
	first = next(iter(reports.values()))
	for action in ACTIONS:
		c = first["clips"][action]
		rows.append("| %s | %s | %.3f | %d |" % (action, "loop" if c["loop"] else "one-shot", c["duration_s"], c["frames"]))
	OUT.mkdir(parents=True, exist_ok=True)
	(OUT / "README.md").write_text(README_TEXT.replace("LOOP_TABLE", "\n".join(rows)), encoding="utf-8")


def main():
	started = time.time()
	args = sys.argv[1:]
	unknown = [a for a in args if a not in SEXES]
	if unknown:
		print("unknown argument(s): %s (expected %s)" % (", ".join(unknown), " or ".join(SEXES)))
		return 2
	sexes = args or list(SEXES)
	try:
		reports = {sex: build(sex) for sex in sexes}
		if len(sexes) == len(SEXES):
			write_readme(reports)
	except ExportError as e:
		print("export failed: %s" % e)
		return 1
	print("total bake time %.1f s" % (time.time() - started))
	return 0


if __name__ == "__main__":
	sys.exit(main())
