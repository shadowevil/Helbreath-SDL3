"""Verify the package in working/new_models/exported against the contract and against the real viewer.js
(headless Edge, own patched viewer copy under .claude/scratch/pm/model_swap/check_tmp, deleted afterwards).

  python check_export.py          both sexes
  python check_export.py male     one sex

Checks: package files exist, copies hash equal to their sources, game images equal the bytes in the GLBs, the GLB
contract, and joint positions, joint world orientations and skinned vertex positions against viewer.js.
Shares no code with export_new_player.py. Exit code 0 only when every check passes; the viewer numbers are merged into
reports/player_<sex>.report.json under "viewer_check".
"""
import hashlib
import io
import json
import math
import shutil
import socket
import struct
import subprocess
import sys
import threading
import time
import urllib.request
from pathlib import Path

sys.dont_write_bytecode = True

import numpy as np
from PIL import Image

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[3]                 # src/tools/scripts/player_models -> repo root
MODELS = REPO / "working" / "new_models"
ANIM_WORK = MODELS / "animation_work"
TEXTURES = MODELS / "textures"
OUT = MODELS / "exported"
TMP = REPO / ".claude" / "scratch" / "pm" / "model_swap" / "check_tmp"
VC = TMP / "vc"
PROFILE = TMP / "edge_profile"
SOURCE_SUFFIXES = {"basecolor_master.png": "basecolor_master.png", "skin_mask.png": "skin_mask.png",
	"underwear_mask.png": "underwear_mask.png", "uv_wire.png": "uv_wire.png"}
ORIENT_TOL_DEG = 0.5
VERTEX_SAMPLE = 250                # vertices compared per sex (evenly spaced indices)

SEXES = {
	"male": {"glb": "male body 3d model.glb", "base": "male_body_3d_model"},
	"female": {"glb": "female human 3d model.glb", "base": "female_human_3d_model"},
}
ACTIONS = ["stand_peace", "stand_combat", "walk_peace", "walk_combat", "run", "attack_peace", "attack_combat",
	"bow_attack", "spell_charge", "pickup", "hit", "dying"]
PREFIX = "mixamorig:"
BONE_TOL_M = 0.001
IN_BETWEENS = [0.25, 0.5, 0.75]
GRID_HZ = 120.0
TIME_TOL = 1e-6
QUAT_TOL = 1e-5
WEIGHT_TOL = 1e-5
UP_ROUNDING = 0.0012            # viewer reports "up" to 3 decimals and x/y/z to 4
SIM_TOL = 2e-5                   # similarity-fit residual between source and baked vertices (m)
FORBIDDEN = ["FB_ngon_encoding", "KHR_materials_volume"]
DEFAULT_FRAME_MS = 68
START_TIMEOUT_S = 240

results = []


def check(ok, label, detail=""):
	results.append((bool(ok), label, detail))
	print("%s %s%s" % ("PASS" if ok else "FAIL", label, (" - " + detail) if detail else ""))
	sys.stdout.flush()
	return bool(ok)


# ------------------------------------------------------------------ glb reading (own implementation)

def read_glb(path):
	data = Path(path).read_bytes()
	magic, version, length = struct.unpack_from("<III", data, 0)
	check(magic == 0x46546C67 and version == 2 and length == len(data), "%s: glb header (magic, version 2, length)" % Path(path).name)
	off = 12
	doc, binary = None, b""
	while off < len(data):
		size, kind = struct.unpack_from("<II", data, off)
		chunk = data[off + 8:off + 8 + size]
		if kind == 0x4E4F534A:
			doc = json.loads(chunk.decode("utf-8"))
		elif kind == 0x004E4942:
			binary = bytes(chunk)
		check(size % 4 == 0, "%s: chunk 0x%X padded to 4" % (Path(path).name, kind))
		off += 8 + size
	return doc, binary


COMPONENTS = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}
DTYPES = {5126: "<f4", 5123: "<u2", 5125: "<u4", 5121: "u1", 5122: "<i2", 5120: "i1"}


def accessor(doc, binary, i):
	a = doc["accessors"][i]
	bv = doc["bufferViews"][a["bufferView"]]
	comps = COMPONENTS[a["type"]]
	off = bv.get("byteOffset", 0) + a.get("byteOffset", 0)
	return np.frombuffer(binary, dtype=DTYPES[a["componentType"]], count=a["count"] * comps, offset=off).reshape(a["count"], comps), a


def view_bytes(doc, binary, i):
	bv = doc["bufferViews"][i]
	return binary[bv.get("byteOffset", 0):bv.get("byteOffset", 0) + bv["byteLength"]]


# ------------------------------------------------------------------ math (own)

def qmul(a, b):
	return np.array([a[0] * b[3] + a[3] * b[0] + a[1] * b[2] - a[2] * b[1],
		a[1] * b[3] + a[3] * b[1] + a[2] * b[0] - a[0] * b[2],
		a[2] * b[3] + a[3] * b[2] + a[0] * b[1] - a[1] * b[0],
		a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]])


def q2m(q):
	x, y, z, w = q / np.linalg.norm(q)
	return np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
		[2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
		[2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])


def trs(t, q, s):
	m = np.eye(4)
	m[:3, :3] = q2m(np.asarray(q, dtype=np.float64)) * np.asarray(s, dtype=np.float64)
	m[:3, 3] = t
	return m


def slerp(a, b, t):
	d = float(np.dot(a, b))
	if d < 0:
		b, d = -b, -d
	if d > 0.9995:
		r = a + t * (b - a)
		return r / np.linalg.norm(r)
	th = math.acos(min(d, 1.0))
	return (math.sin((1 - t) * th) * a + math.sin(t * th) * b) / math.sin(th)


class Glb:
	def __init__(self, path):
		self.path = Path(path)
		self.doc, self.bin = read_glb(path)
		d = self.doc
		self.nodes = d["nodes"]
		self.parent = {}
		for i, n in enumerate(self.nodes):
			for c in n.get("children", []):
				self.parent[c] = i
		self.skin = d["skins"][0]
		self.joints = self.skin["joints"]
		self.names = {i: n.get("name", "") for i, n in enumerate(self.nodes)}
		self.anims = {a["name"]: a for a in d.get("animations", [])}

	def rest(self, i):
		n = self.nodes[i]
		return (np.array(n.get("translation", [0, 0, 0]), dtype=np.float64), np.array(n.get("rotation", [0, 0, 0, 1]), dtype=np.float64),
			np.array(n.get("scale", [1, 1, 1]), dtype=np.float64))

	def tracks(self, name):
		a = self.anims[name]
		out = {}
		for ch in a["channels"]:
			s = a["samplers"][ch["sampler"]]
			times, _ = accessor(self.doc, self.bin, s["input"])
			vals, _ = accessor(self.doc, self.bin, s["output"])
			out[(ch["target"]["node"], ch["target"]["path"])] = (times.reshape(-1).astype(np.float64), vals.astype(np.float64), s.get("interpolation", "LINEAR"))
		return out

	def pose_matrices(self, tracks, time_s):
		"""World matrix of every joint with the animation sampled at time_s (glTF LINEAR semantics); None = rest pose."""
		local = {}
		for (node, path), (times, vals, _interp) in (tracks or {}).items():
			if time_s <= times[0]:
				v = vals[0]
			elif time_s >= times[-1]:
				v = vals[-1]
			else:
				j = int(np.searchsorted(times, time_s, side="right") - 1)
				u = (time_s - times[j]) / (times[j + 1] - times[j])
				v = slerp(vals[j], vals[j + 1], u) if path == "rotation" else vals[j] + (vals[j + 1] - vals[j]) * u
			local[(node, path)] = v
		cache = {}

		def world(i):
			if i in cache:
				return cache[i]
			t, q, s = self.rest(i)
			t = local.get((i, "translation"), t)
			q = local.get((i, "rotation"), q)
			m = trs(t, q, s)
			cache[i] = m if i not in self.parent else world(self.parent[i]) @ m
			return cache[i]

		return {j: world(j) for j in self.joints}

	def skin_inputs(self):
		"""(inverse binds (J,4,4), vertex joint indices (V,4), weights (V,4)) read from the file."""
		if getattr(self, "_skin", None) is None:
			ibm_raw, _ = accessor(self.doc, self.bin, self.skin["inverseBindMatrices"])
			prim = self.doc["meshes"][0]["primitives"][0]["attributes"]
			self._skin = (ibm_raw.reshape(-1, 4, 4).transpose(0, 2, 1).astype(np.float64), accessor(self.doc, self.bin, prim["JOINTS_0"])[0].astype(np.int64),
				accessor(self.doc, self.bin, prim["WEIGHTS_0"])[0].astype(np.float64), accessor(self.doc, self.bin, prim["POSITION"])[0].astype(np.float64))
		return self._skin

	def skinned_vertices(self, mats, indices):
		ibm, jts, wts, pos = self.skin_inputs()
		skin = [mats[j] @ ibm[k] for k, j in enumerate(self.joints)]
		out = np.zeros((len(indices), 3))
		for row, v in enumerate(indices):
			p = np.append(pos[v], 1.0)
			for slot in range(4):
				if wts[v, slot] > 0:
					out[row] += wts[v, slot] * (skin[jts[v, slot]] @ p)[:3]
		return out

	def world_rest(self):
		cache = {}

		def world(i):
			if i in cache:
				return cache[i]
			t, q, s = self.rest(i)
			m = trs(t, q, s)
			cache[i] = m if i not in self.parent else world(self.parent[i]) @ m
			return cache[i]

		return {i: world(i) for i in range(len(self.nodes))}


# ------------------------------------------------------------------ contract checks

def anim_timing(sex, action):
	a = json.loads((ANIM_WORK / "anims" / ("%s_%s.json" % (sex, action))).read_text(encoding="utf-8"))
	n = a.get("frames", 8)
	fms = a.get("frame_ms") or DEFAULT_FRAME_MS
	km = a.get("key_ms")
	seg = [float(km[k]) if km and km[k] > 0 else float(fms) for k in range(n)]
	keys = [sum(seg[:k]) / 1000.0 for k in range(n)]
	return a, n, a.get("loop") is not False, seg, keys, sum(seg) / 1000.0


def similarity_fit(src, dst):
	"""Umeyama: dst ~ s * R * src + t. Returns s, residual max."""
	mu_s, mu_d = src.mean(0), dst.mean(0)
	s0, d0 = src - mu_s, dst - mu_d
	cov = d0.T @ s0 / len(src)
	u, sig, vt = np.linalg.svd(cov)
	e = np.eye(3)
	if np.linalg.det(u) * np.linalg.det(vt) < 0:
		e[2, 2] = -1
	r = u @ e @ vt
	scale = (sig * np.diag(e)).sum() / s0.var(0).sum()
	fit = scale * (s0 @ r.T) + mu_d
	return scale, float(np.abs(fit - dst).max()), r


MEAN_TOL = 0.5                     # levels (0-255) allowed between the stored and recomputed region means
SEAM_LODS = (0, 3, 5)
SEAM_TARGET = 0.05                 # target drop of the mean seam mask at LOD 3 and 5 against LOD 0 (reported)
SEAM_TOL = 0.07                    # hard limit; the rest of the drop is neighbouring island content, not edge fade (unpadded: 0.3)

TANGENT_UNIT_TOL = 1e-5
TANGENT_ORTHO_TOL = 1e-4
TANGENT_COS_MEAN = 0.95
TANGENT_COS_MIN_SHARE = 0.99
SEAM_REPORT = {}


def tri_uv_tangents(pos, uv, tris):
	"""Per-triangle (T = dP/du, B = dP/d(-v), valid) from the UVs, independent of the exporter."""
	p0, p1, p2 = pos[tris[:, 0]], pos[tris[:, 1]], pos[tris[:, 2]]
	e1, e2 = p1 - p0, p2 - p0
	d1, d2 = uv[tris[:, 1]] - uv[tris[:, 0]], uv[tris[:, 2]] - uv[tris[:, 0]]
	det = d1[:, 0] * d2[:, 1] - d2[:, 0] * d1[:, 1]
	ok = np.abs(det) > 1e-14
	r = np.where(ok, 1.0 / np.where(ok, det, 1.0), 0.0)[:, None]
	t = (e1 * d2[:, 1:2] - e2 * d1[:, 1:2]) * r
	b = -((e2 * d1[:, 0:1] - e1 * d2[:, 0:1]) * r)
	return t, b, ok


def check_tangents(sex, doc, binary, op):
	tag = sex + ": "
	if "TANGENT" not in op["attributes"]:
		check(False, tag + "TANGENT attribute present")
		return
	tan_acc = doc["accessors"][op["attributes"]["TANGENT"]]
	check(tan_acc["type"] == "VEC4" and tan_acc["componentType"] == 5126, tag + "TANGENT is float VEC4")
	tan = accessor(doc, binary, op["attributes"]["TANGENT"])[0].astype(np.float64)
	pos = accessor(doc, binary, op["attributes"]["POSITION"])[0].astype(np.float64)
	nrm = accessor(doc, binary, op["attributes"]["NORMAL"])[0].astype(np.float64)
	uv = accessor(doc, binary, op["attributes"]["TEXCOORD_0"])[0].astype(np.float64)
	tris = accessor(doc, binary, op["indices"])[0].reshape(-1, 3).astype(np.int64)
	check(len(tan) == len(pos), tag + "one tangent per vertex", "%d" % len(tan))
	unit = float(np.abs(np.linalg.norm(tan[:, :3], axis=1) - 1).max())
	check(unit < TANGENT_UNIT_TOL, tag + "tangents are unit length", "max |len-1| %.2e" % unit)
	ortho = float(np.abs(np.sum(tan[:, :3] * nrm, axis=1)).max())
	check(ortho < TANGENT_ORTHO_TOL, tag + "tangents are orthogonal to the normal", "max |T.N| %.2e" % ortho)
	check(bool(np.all(np.abs(tan[:, 3]) == 1.0)), tag + "tangent w is +1 or -1", "w=-1 on %d vertices" % int((tan[:, 3] < 0).sum()))
	t_tri, b_tri, ok = tri_uv_tangents(pos, uv, tris)
	cos_all, hand_all = [], []
	for corner in range(3):
		v = tris[ok, corner]
		n = nrm[v]
		tp = t_tri[ok] - n * np.sum(n * t_tri[ok], axis=1, keepdims=True)
		tp /= np.maximum(np.linalg.norm(tp, axis=1, keepdims=True), 1e-30)
		cos_all.append(np.sum(tp * tan[v, :3], axis=1))
		hand = np.sign(np.sum(np.cross(n, tan[v, :3]) * b_tri[ok], axis=1))
		hand_all.append(hand == tan[v, 3])
	cos = np.concatenate(cos_all)
	share = float((cos > 0.5).mean())
	check(float(cos.mean()) > TANGENT_COS_MEAN and share >= TANGENT_COS_MIN_SHARE, tag + "tangents agree with per-triangle UV tangents",
		"mean cos %.4f, %.2f%% of triangle corners above cos 0.5" % (float(cos.mean()), share * 100))
	hand = float(np.concatenate(hand_all).mean())
	check(hand >= TANGENT_COS_MIN_SHARE, tag + "tangent handedness w agrees with the UV bitangent (green = image up)", "%.2f%% of triangle corners" % (hand * 100))


def mip_levels(img, top):
	levels = [img]
	for _ in range(top):
		a = levels[-1]
		levels.append(a.reshape(a.shape[0] // 2, 2, a.shape[1] // 2, 2).mean(axis=(1, 3)))
	return levels


def sample_bilinear(img, uv):
	h, w = img.shape
	x = np.clip(uv[:, 0] * w - 0.5, 0, w - 1)
	y = np.clip(uv[:, 1] * h - 0.5, 0, h - 1)
	x0, y0 = np.floor(x).astype(int), np.floor(y).astype(int)
	x1, y1 = np.minimum(x0 + 1, w - 1), np.minimum(y0 + 1, h - 1)
	fx, fy = x - x0, y - y0
	return (img[y0, x0] * (1 - fx) * (1 - fy) + img[y0, x1] * fx * (1 - fy) + img[y1, x0] * (1 - fx) * fy + img[y1, x1] * fx * fy)


def check_seams(sex, glb, ta, plain):
	"""Mean mask at seam vertices (same position, different UV) through the mip chain, padded vs plain reduction."""
	tag = sex + ": "
	attrs = glb.doc["meshes"][0]["primitives"][0]["attributes"]
	pos = accessor(glb.doc, glb.bin, attrs["POSITION"])[0]
	uv = accessor(glb.doc, glb.bin, attrs["TEXCOORD_0"])[0].astype(np.float64)
	groups = {}
	for i, p in enumerate(map(tuple, np.round(pos.astype(np.float64) / 1e-5).astype(np.int64))):
		groups.setdefault(p, []).append(i)
	seam = sorted(i for g in groups.values() if len(g) > 1 and len({tuple(np.round(uv[j] * 1e6)) for j in g}) > 1 for i in g)
	check(len(seam) > 100, tag + "seam vertices found", "%d vertices" % len(seam))
	report = {"seam_vertices": len(seam)}
	for ch, name in ((0, "skin"), (1, "underwear")):
		for label, image in (("padded", ta[..., ch].astype(np.float64) / 255.0), ("unpadded_reference", plain[ch].astype(np.float64) / 255.0)):
			levels = mip_levels(image, max(SEAM_LODS))
			report["%s_%s" % (name, label)] = {"lod%d" % lod: round(float(sample_bilinear(levels[lod], uv[seam]).mean()), 4) for lod in SEAM_LODS}
	for name in ("skin", "underwear"):
		print("     %s seam mean %s: padded %s | unpadded reference %s" % (tag, name, report[name + "_padded"], report[name + "_unpadded_reference"]))
	skin = report["skin_padded"]
	check(all(abs(skin["lod%d" % lod] - skin["lod0"]) <= SEAM_TOL for lod in SEAM_LODS), tag + "mean skin mask at seam vertices stays within %.2f of LOD 0 at LOD 3 and 5 (target %.2f)" % (SEAM_TOL, SEAM_TARGET),
		"LOD0 %.3f LOD3 %.3f LOD5 %.3f, drops %.3f / %.3f%s" % (skin["lod0"], skin["lod3"], skin["lod5"], skin["lod0"] - skin["lod3"], skin["lod0"] - skin["lod5"],
			"" if all(skin["lod0"] - skin["lod%d" % l] <= SEAM_TARGET for l in (3, 5)) else " (target missed)"))
	SEAM_REPORT[sex] = report


def check_contract(sex, glb):
	info = SEXES[sex]
	doc, binary = glb.doc, glb.bin
	tag = sex + ": "
	src_doc, src_bin = read_glb(MODELS / info["glb"])
	# 1 geometry
	check(len(doc["meshes"]) == 1 and doc["meshes"][0]["name"] == "body" and len(doc["meshes"][0]["primitives"]) == 1, tag + "one mesh named body, one primitive")
	body_nodes = [n for n in doc["nodes"] if "mesh" in n]
	check(len(body_nodes) == 1 and body_nodes[0].get("name") == "body", tag + "one mesh node named body")
	text = json.dumps(doc)
	check(not any(f in text for f in FORBIDDEN), tag + "no FB_ngon_encoding / KHR_materials_volume anywhere in the json")
	check(not doc.get("extensionsUsed") and not doc.get("extensionsRequired"), tag + "extensionsUsed / extensionsRequired empty")
	sp = src_doc["meshes"][0]["primitives"][0]
	op = doc["meshes"][0]["primitives"][0]
	src = {k: accessor(src_doc, src_bin, sp["attributes"][k])[0] for k in ("POSITION", "NORMAL", "TEXCOORD_0", "JOINTS_0", "WEIGHTS_0")}
	out = {k: accessor(doc, binary, op["attributes"][k])[0] for k in ("POSITION", "NORMAL", "TEXCOORD_0", "JOINTS_0", "WEIGHTS_0")}
	check(set(op["attributes"]) == {"POSITION", "NORMAL", "TANGENT", "TEXCOORD_0", "JOINTS_0", "WEIGHTS_0"}, tag + "primitive attributes exactly POSITION NORMAL TANGENT TEXCOORD_0 JOINTS_0 WEIGHTS_0")
	check_tangents(sex, doc, binary, op)
	check(len(src["POSITION"]) == len(out["POSITION"]), tag + "vertex count equal", "%d" % len(out["POSITION"]))
	idx_s = accessor(src_doc, src_bin, sp["indices"])[0].reshape(-1)
	idx_o = accessor(doc, binary, op["indices"])[0].reshape(-1)
	check(np.array_equal(idx_s, idx_o), tag + "triangle indices identical", "%d triangles" % (len(idx_o) // 3))
	check(np.array_equal(src["TEXCOORD_0"], out["TEXCOORD_0"]), tag + "UVs identical")
	check(np.array_equal(src["JOINTS_0"], out["JOINTS_0"]), tag + "JOINTS_0 identical")
	dw = float(np.abs(src["WEIGHTS_0"].astype(np.float64) - out["WEIGHTS_0"]).max())
	sums = out["WEIGHTS_0"].astype(np.float64).sum(axis=1)
	check(dw < 0.0042 and np.abs(sums - 1).max() < WEIGHT_TOL, tag + "weights match source (renormalised) and sum to 1", "max change %.5f, sum err %.2e" % (dw, np.abs(sums - 1).max()))
	src_names = [src_doc["nodes"][j]["name"] for j in src_doc["skins"][0]["joints"]]
	out_names = [glb.names[j] for j in glb.joints]
	check(src_names == out_names, tag + "joint order identical to source", "%d joints" % len(out_names))
	scale, resid, _r = similarity_fit(src["POSITION"].astype(np.float64), out["POSITION"].astype(np.float64))
	check(resid < SIM_TOL, tag + "vertices equal the source up to one rotation + uniform scale + shift", "scale %.5f residual %.2e m" % (scale, resid))
	pos = out["POSITION"].astype(np.float64)
	height = pos[:, 1].max() - pos[:, 1].min()
	anim_doc = json.loads((ANIM_WORK / "anims" / ("%s_stand_peace.json" % sex)).read_text(encoding="utf-8"))
	check(abs(height - anim_doc["height_m"]) < 1e-4, tag + "height equals anim height_m", "%.5f vs %.3f" % (height, anim_doc["height_m"]))
	check(abs(pos[:, 1].min()) < 1e-4, tag + "feet on the ground (min y = 0)", "min y %.6f" % pos[:, 1].min())
	# rest skinning reproduces the stored vertices (inverse binds consistent with the node rest pose)
	ibm_raw, _ = accessor(doc, binary, glb.skin["inverseBindMatrices"])
	ibm = ibm_raw.reshape(-1, 4, 4).transpose(0, 2, 1).astype(np.float64)
	wr = glb.world_rest()
	probe = sorted({int(round(x)) for x in np.linspace(0, len(pos) - 1, 400)})
	rest_skin = glb.skinned_vertices({j: wr[j] for j in glb.joints}, probe)
	rest_dev = float(np.linalg.norm(rest_skin - pos[probe], axis=1).max())
	check(rest_dev < BONE_TOL_M, tag + "rest-pose skinning reproduces the stored vertices (inverse binds consistent)", "max dev %.4f mm over %d vertices" % (rest_dev * 1000, len(probe)))
	# convention: up +Y, facing +Z, metres, same as the reference glb (measured)
	ref = Glb(REPO / "working" / "player_renders" / "glb" / ("player_%s.glb" % sex))
	rw = ref.world_rest()
	def toe_dir(model, worlds):
		by_name = {n.get("name"): i for i, n in enumerate(model.nodes)}
		total = np.zeros(3)
		for side in ("Left", "Right"):
			total += worlds[by_name[PREFIX + side + "ToeBase"]][:3, 3] - worlds[by_name[PREFIX + side + "Foot"]][:3, 3]
		return total

	fwd_ref, fwd_out = toe_dir(ref, rw), toe_dir(glb, wr)
	ref_pos = accessor(ref.doc, ref.bin, ref.doc["meshes"][0]["primitives"][0]["attributes"]["POSITION"])[0]
	check(fwd_ref[2] > 0 and abs(fwd_out[2]) > 0.8 * np.linalg.norm(fwd_out) and np.sign(fwd_out[2]) == np.sign(fwd_ref[2]),
		tag + "facing matches the reference glb", "reference toe-foot %s, output %s" % (np.round(fwd_ref, 3).tolist(), np.round(fwd_out, 3).tolist()))
	check(abs(ref_pos[:, 1].min()) < 1e-3 and abs(pos[:, 1].min()) < 1e-3, tag + "ground plane y=0 as in the reference glb",
		"reference min y %.5f, height %.3f m" % (ref_pos[:, 1].min(), ref_pos[:, 1].max() - ref_pos[:, 1].min()))
	# 3 material
	mats = doc["materials"]
	check(len(mats) == 1 and mats[0].get("name") == "skin" and mats[0].get("alphaMode", "OPAQUE") == "OPAQUE", tag + "exactly one material named skin, OPAQUE")
	check(op.get("material") == 0, tag + "primitive uses material 0")
	pbr = mats[0]["pbrMetallicRoughness"]
	base_tex = pbr["baseColorTexture"]
	norm_tex = mats[0]["normalTexture"]
	check(base_tex.get("texCoord", 0) == 0 and norm_tex.get("texCoord", 0) == 0, tag + "base colour and normal map on TEXCOORD_0")
	img_base = doc["images"][doc["textures"][base_tex["index"]]["source"]]
	img_norm = doc["images"][doc["textures"][norm_tex["index"]]["source"]]
	tint_index = mats[0].get("extras", {}).get("tint_mask_texture")
	check(isinstance(tint_index, int) and 0 <= tint_index < len(doc["textures"]), tag + "extras.tint_mask_texture points at a textures entry", str(tint_index))
	img_tint = doc["images"][doc["textures"][tint_index]["source"]]
	for im in (img_base, img_norm, img_tint):
		check("bufferView" in im and "uri" not in im, tag + "image %s embedded" % im.get("name"))
	base_bytes, norm_bytes, tint_bytes = (view_bytes(doc, binary, im["bufferView"]) for im in (img_base, img_norm, img_tint))
	b = Image.open(io.BytesIO(base_bytes))
	check(b.format == "JPEG" and b.size == (2048, 2048), tag + "base colour is a 2048 JPEG", "%s %s" % (b.format, b.size))
	ref_q = io.BytesIO()
	Image.new("RGB", (16, 16)).save(ref_q, format="JPEG", quality=90)
	check(b.quantization == Image.open(io.BytesIO(ref_q.getvalue())).quantization, tag + "base colour JPEG quality 90 (quantisation tables)")
	src_img = src_doc["images"][src_doc["textures"][src_doc["materials"][0]["pbrMetallicRoughness"]["baseColorTexture"]["index"]]["source"]]
	big = Image.open(io.BytesIO(view_bytes(src_doc, src_bin, src_img["bufferView"]))).convert("RGB")
	want = np.asarray(big.resize((2048, 2048), Image.Resampling.LANCZOS), dtype=np.float64)
	got = np.asarray(b.convert("RGB"), dtype=np.float64)
	mad = float(np.abs(want - got).mean())
	check(mad < 2.0, tag + "base colour is the Lanczos reduction of the embedded 8192 image", "mean abs diff %.3f levels" % mad)
	del big
	src_norm = view_bytes(src_doc, src_bin, src_doc["images"][src_doc["textures"][src_doc["materials"][0]["normalTexture"]["index"]]["source"]]["bufferView"])
	check(norm_bytes == src_norm and Image.open(io.BytesIO(norm_bytes)).size == (2048, 2048), tag + "normal map is the embedded 2048 image, byte-identical")
	t = Image.open(io.BytesIO(tint_bytes))
	check(t.format == "PNG" and t.mode == "RGB" and t.size == (2048, 2048), tag + "tint mask is a 2048 8-bit RGB PNG", "%s %s %s" % (t.format, t.mode, t.size))
	ta = np.asarray(t, dtype=np.int32)
	check(int(ta[..., 2].max()) == 0, tag + "tint mask B = 0")
	check(int((ta[..., 0] + ta[..., 1]).max()) <= 255, tag + "tint mask skin + underwear <= 255 per texel", "max %d" % int((ta[..., 0] + ta[..., 1]).max()))
	alpha = np.asarray(Image.open(OUT / "source" / sex / "basecolor_master.png").getchannel("A")) > 0
	cover = np.asarray(Image.fromarray(alpha.astype(np.uint8) * 255).resize((2048, 2048), Image.Resampling.LANCZOS), dtype=np.float64) / 255.0
	interior = cover > 0.999
	plain = {}
	for ch, kind in ((0, "skin"), (1, "underwear")):
		m = Image.open(MODELS / "textures" / ("%s_%s_mask.png" % (info["base"], kind))).convert("L")
		plain[ch] = np.asarray(m.resize((2048, 2048), Image.Resampling.LANCZOS), dtype=np.int32)
		diff = np.abs(plain[ch] - ta[..., ch])[interior]
		check(float((diff > 4).mean()) < 0.001, tag + "tint mask %s channel equals the Lanczos reduction of the %s mask inside the islands" % ("RG"[ch], kind),
			"%d of %d interior texels differ by >4 (max %d)" % (int((diff > 4).sum()), diff.size, int(diff.max())))
		raw = np.asarray(m)
		dark = (raw.reshape(2048, 4, 2048, 4).max(axis=(1, 3)) == 0) & alpha.reshape(2048, 4, 2048, 4).all(axis=(1, 3))
		leak = int(ta[..., ch][dark].max()) if dark.any() else 0
		own = int(plain[ch][dark].max()) if dark.any() else 0          # the plain Lanczos reduction's own ringing there
		check(leak <= own + 2, tag + "black %s features inside islands stay black at LOD 0 (no more bleed than the plain reduction)" % kind,
			"%d fully black 4x4 blocks, max value %d, plain reduction %d" % (int(dark.sum()), leak, own))
		del raw
	check_seams(sex, glb, ta, plain)
	# region means: recomputed from the embedded JPEG and the island texels of the embedded mask
	pixels = np.asarray(b.convert("RGB"), dtype=np.float64)
	stored = mats[0].get("extras", {}).get("tint_region_mean_rgb", {})
	worst = 0.0
	for ch, kind in ((0, "skin"), (1, "underwear")):
		weight = np.where(cover >= 0.5, ta[..., ch], 0).astype(np.float64)
		want = [float((pixels[..., c] * weight).sum() / weight.sum()) for c in range(3)]
		got = stored.get(kind)
		worst = max(worst, max(abs(w - g) for w, g in zip(want, got))) if got and len(got) == 3 else 999.0
		print("     %s tint_region_mean_rgb %s: stored %s recomputed %s" % (tag, kind, got, [round(x, 3) for x in want]))
	check(worst <= MEAN_TOL, tag + "tint_region_mean_rgb equals an independent recomputation (unpadded mask, exported base colour)", "max diff %.4f levels" % worst)
	# structure
	for i, a in enumerate(doc["accessors"]):
		bv = doc["bufferViews"][a["bufferView"]]
		size = {5126: 4, 5123: 2, 5125: 4, 5121: 1}[a["componentType"]] * COMPONENTS[a["type"]] * a["count"]
		if a.get("byteOffset", 0) % 4 or bv.get("byteOffset", 0) % 4 or a.get("byteOffset", 0) + size > bv["byteLength"] or bv.get("byteOffset", 0) + bv["byteLength"] > doc["buffers"][0]["byteLength"]:
			check(False, tag + "accessor %d aligned and inside its bufferView / buffer" % i)
			break
	else:
		check(True, tag + "all %d accessors 4-byte aligned and inside their bufferViews / buffer" % len(doc["accessors"]))
	bad = [i for i, a in enumerate(doc["accessors"]) if a["type"] in ("SCALAR", "VEC3") and a["componentType"] == 5126 and "min" in a and not
		(np.allclose(accessor(doc, binary, i)[0].min(0), a["min"], atol=1e-6) and np.allclose(accessor(doc, binary, i)[0].max(0), a["max"], atol=1e-6))]
	check(not bad, tag + "accessor min / max correct where present", str(bad))
	need = [i for i, a in enumerate(doc["accessors"]) if a["type"] == "SCALAR" and a["componentType"] == 5126 and "min" not in a]
	check(not need, tag + "animation time and POSITION accessors carry min / max", str(need))
	check(doc["asset"]["version"] == "2.0", tag + "glTF 2.0")
	refs_ok = all(0 <= c < len(doc["nodes"]) for n in doc["nodes"] for c in n.get("children", [])) and all(0 <= j < len(doc["nodes"]) for j in glb.joints)
	check(refs_ok, tag + "node and joint references in range")
	return src_doc


def check_animations(sex, glb):
	tag = sex + ": "
	check(len(glb.anims) == len(ACTIONS) and list(glb.anims) == ACTIONS, tag + "exactly the 12 clips, named by action", ",".join(glb.anims))
	hips = [i for i, n in enumerate(glb.nodes) if n.get("name") == PREFIX + "Hips"][0]
	info = {}
	for action in ACTIONS:
		a = glb.anims.get(action)
		if not a:
			continue
		_doc, n, loop, seg, keys, total = anim_timing(sex, action)
		tr = glb.tracks(action)
		rot_nodes = {node for (node, path) in tr if path == "rotation"}
		ok = rot_nodes == set(glb.joints) and (hips, "translation") in tr and len(tr) == len(glb.joints) + 1
		check(ok, tag + "%s: rotation channel for every joint + Hips translation" % action, "%d channels" % len(tr))
		check(all(s.get("interpolation") == "LINEAR" for s in a["samplers"]), tag + "%s: LINEAR samplers" % action)
		end = total if loop else sum(seg[:n - 1]) / 1000.0 + seg[n - 1] / 1000.0
		full = tr[(hips, "translation")][0]
		check(abs(full[-1] - end) < TIME_TOL, tag + "%s: ends at %s" % (action, "the full cycle" if loop else "last key + its hold"), "%.6f vs %.6f s" % (full[-1], end))
		check(full[0] == 0.0, tag + "%s: starts at 0" % action)
		miss = [k for k in range(n) if np.abs(full - keys[k]).min() > TIME_TOL]
		check(not miss, tag + "%s: every authored key time is an exact sample" % action, str(miss))
		gaps = np.diff(full)
		moving = gaps if loop else gaps[:-1]                  # a one-shot's last gap is the constant hold
		check(gaps.min() > 0 and moving.max() <= 1.0 / GRID_HZ + 1e-5, tag + "%s: strictly increasing, no gap above 1/120 s while moving" % action, "max gap %.4f ms, %d samples" % (moving.max() * 1000, len(full)))
		worst_q, worst_dot, seq = 0.0, 1.0, True
		for (node, path), (times, vals, _i) in tr.items():
			if path == "rotation":
				worst_q = max(worst_q, float(np.abs(np.linalg.norm(vals, axis=1) - 1).max()))
				if len(vals) > 1:
					worst_dot = min(worst_dot, float((vals[:-1] * vals[1:]).sum(axis=1).min()))
			seq = seq and bool(np.all(np.diff(times) > 0)) and times[0] == 0.0 and abs(times[-1] - full[-1]) < TIME_TOL
		check(worst_q < QUAT_TOL, tag + "%s: quaternions normalised" % action, "max |norm-1| %.2e" % worst_q)
		check(worst_dot >= 0, tag + "%s: quaternion sign continuity" % action, "min dot %.4f" % worst_dot)
		check(seq, tag + "%s: every sampler starts at 0 and ends with the clip, increasing" % action)
		end_dev = 0.0
		for (node, path), (times, vals, _i) in tr.items():
			first, last = vals[0], vals[-1]
			if loop:
				ref = first
			else:
				k = int(np.argmin(np.abs(times - keys[n - 1]))) if len(times) > 2 else len(times) - 1
				ref = vals[k]
			dev = min(np.abs(last - ref).max(), np.abs(last + ref).max()) if path == "rotation" else np.abs(last - ref).max()
			end_dev = max(end_dev, float(dev))
		check(end_dev < 1e-6, tag + "%s: %s" % (action, "end pose equals key 0 (loop)" if loop else "end pose equals the last key (one-shot hold)"), "max dev %.2e" % end_dev)
		ex = a.get("extras", {})
		check(ex.get("loop") == loop, tag + "%s: extras.loop = %s" % (action, loop))
		info[action] = {"n": n, "loop": loop, "seg": seg, "keys": keys, "duration": float(full[-1]), "samples": int(len(full))}
	return info


# ------------------------------------------------------------------ the real viewer (own copy, own Edge)

def free_port():
	s = socket.socket()
	s.bind(("127.0.0.1", 0))
	p = s.getsockname()[1]
	s.close()
	return p


def http(port, method, route, payload=None, timeout=420):
	body = None if payload is None else json.dumps(payload).encode("utf-8")
	req = urllib.request.Request("http://127.0.0.1:%d%s" % (port, route), data=body, method=method, headers={"Content-Type": "application/json"})
	with urllib.request.urlopen(req, timeout=timeout) as r:
		return json.loads(r.read().decode("utf-8"))


class Truth:
	"""Own viewer copy (serve.py on a free port) + capture_server.mjs driving headless Edge; both are our own children."""

	def __enter__(self):
		VC.mkdir(parents=True, exist_ok=True)
		for sub in ("viewer", "anims"):
			dst = VC / sub
			if dst.exists():
				shutil.rmtree(dst)
		shutil.copytree(ANIM_WORK / "viewer", VC / "viewer")
		shutil.copytree(ANIM_WORK / "anims", VC / "anims")
		patch_viewer_copy(VC / "viewer" / "viewer.js")
		import os
		env = dict(os.environ, ANIM_MODELS_DIR=str(MODELS))
		self.vport = free_port()
		self.viewer = subprocess.Popen([sys.executable, "-u", str(VC / "viewer" / "serve.py"), "--port", str(self.vport)], env=env,
			stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
		deadline = time.time() + 30
		while time.time() < deadline:
			try:
				http(self.vport, "GET", "/api/anims", timeout=3)
				break
			except Exception:
				time.sleep(0.3)
		else:
			raise RuntimeError("own viewer copy did not start")
		PROFILE.mkdir(parents=True, exist_ok=True)
		self.cap = subprocess.Popen(["node", str(ANIM_WORK / "scripts" / "capture_server.mjs"), "--port", "0", "--viewer", "http://127.0.0.1:%d/" % self.vport,
			"--profile", str(PROFILE)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding="utf-8", errors="replace")
		lines = []
		threading.Thread(target=lambda: [lines.append(l) for l in self.cap.stdout], daemon=True).start()
		deadline = time.time() + 30
		self.port = None
		while time.time() < deadline and self.port is None:
			for l in list(lines):
				try:
					info = json.loads(l)
					if isinstance(info, dict) and "port" in info:
						self.port = info["port"]
				except ValueError:
					pass
			time.sleep(0.2)
		if self.port is None:
			raise RuntimeError("capture server printed no port: %s" % lines)
		deadline = time.time() + START_TIMEOUT_S
		while time.time() < deadline:
			try:
				if http(self.port, "GET", "/health", timeout=3).get("ready"):
					return self
			except Exception:
				pass
			time.sleep(0.5)
		raise RuntimeError("capture server not ready: %s" % lines[-5:])

	def evaluate(self, anim, times, joints, vertices):
		data = http(self.port, "POST", "/eval", {"anim": anim, "times": times, "dirs": ["S"], "scale": 1, "joints": joints, "footlock": True, "png": False,
			"vertices": vertices, "rest": True})
		if "error" in data:
			raise RuntimeError(data["error"])
		return data

	def __exit__(self, *exc):
		try:
			http(self.port, "POST", "/quit", {}, timeout=10)
		except Exception:
			pass
		for p in (self.cap, self.viewer):
			try:
				if p.stdin:
					p.stdin.close()
			except Exception:
				pass
			try:
				p.wait(timeout=10)
			except subprocess.TimeoutExpired:
				subprocess.run(["taskkill", "/T", "/F", "/PID", str(p.pid)], capture_output=True)


def viewer_times(n, loop):
	segs = n if loop else n - 1
	times = []
	for k in range(segs):
		times.append(float(k))
		times.extend(k + u for u in IN_BETWEENS)
	if not loop:
		times.append(float(n - 1))
	return times


def patch_viewer_copy(path):
	"""The own viewer copy reports full-precision joint positions, joint world quaternions and skinned vertices."""
	text = Path(path).read_bytes().decode("utf-8").replace("\r\n", "\n")
	edits = [
		("out[name] = { x: +p.x.toFixed(4), y: +p.y.toFixed(4), z: +p.z.toFixed(4), up: +(p.y - ground).toFixed(3) };",
			"const wq = slot.model.bones.get(name).bone.getWorldQuaternion(new THREE.Quaternion());\n"
			"\t\tout[name] = { x: p.x, y: p.y, z: p.z, up: +(p.y - ground).toFixed(3), q: [wq.x, wq.y, wq.z, wq.w] };"),
		("\treturn out;\n}\n\n// the grid's render and scoring",
			"\tif (window.__verts) out.__verts = vertexReport(slot);\n\treturn out;\n}\n\n"
			"function vertexReport(slot) {\n\tlet mesh = null;\n\tslot.model.holder.traverse(o => { if (o.isSkinnedMesh) mesh = o; });\n"
			"\tscene.updateMatrixWorld(true);\n\tconst v = new THREE.Vector3();\n\treturn window.__verts.map(i => {\n"
			"\t\tmesh.getVertexPosition(i, v);\n\t\tv.applyMatrix4(mesh.matrixWorld);\n\t\treturn [v.x, v.y, v.z];\n\t});\n}\n\n// the grid's render and scoring"),
		("\tconst res = gridPass(slot, times, rows, { draw: wantPng, s: st.scale.grid, look: st.look, joints });",
			"\twindow.__verts = req.vertices || null;\n\tlet restReport = null;\n"
			"\tif (req.rest) {\n\t\tslot.model.poseOwner = null;\n\t\tuseSlot(slot);\n\t\trestReport = jointsReport(slot, joints);\n\t}\n"
			"\tconst res = gridPass(slot, times, rows, { draw: wantPng, s: st.scale.grid, look: st.look, joints });"),
		("warnings: slot.problems };\n\tif (wantPng)", "warnings: slot.problems, rest: restReport };\n\tif (wantPng)"),
	]
	for old, new in edits:
		if old not in text:
			raise RuntimeError("viewer.js copy: patch anchor not found: %s" % old[:60])
		text = text.replace(old, new, 1)
	Path(path).write_bytes(text.encode("utf-8"))


def source_hips_height(sex):
	"""Rest hips height above the lowest vertex in the SOURCE model (the viewer's hipsHeight), source units."""
	doc, binary = read_glb(MODELS / SEXES[sex]["glb"])
	nodes = doc["nodes"]
	parent = {c: i for i, n in enumerate(nodes) for c in n.get("children", [])}
	cache = {}

	def world(i):
		if i not in cache:
			n = nodes[i]
			if "matrix" in n:
				m = np.array(n["matrix"], dtype=np.float64).reshape(4, 4).T
			else:
				m = trs(n.get("translation", [0, 0, 0]), n.get("rotation", [0, 0, 0, 1]), n.get("scale", [1, 1, 1]))
			cache[i] = m if i not in parent else world(parent[i]) @ m
		return cache[i]

	mesh_node = [i for i, n in enumerate(nodes) if "mesh" in n][0]
	hips = [i for i, n in enumerate(nodes) if n.get("name") == PREFIX + "Hips"][0]
	pos = accessor(doc, binary, doc["meshes"][0]["primitives"][0]["attributes"]["POSITION"])[0].astype(np.float64)
	ys = (world(mesh_node) @ np.c_[pos, np.ones(len(pos))].T)[1]
	return float(world(hips)[1, 3] - ys.min()), float(ys.max() - ys.min())


def mat_to_quat(m):
	r = m[:3, :3] / np.linalg.norm(m[:3, :3], axis=0)
	tr = r[0, 0] + r[1, 1] + r[2, 2]
	if tr > 0:
		s = 0.5 / math.sqrt(tr + 1.0)
		q = [(r[2, 1] - r[1, 2]) * s, (r[0, 2] - r[2, 0]) * s, (r[1, 0] - r[0, 1]) * s, 0.25 / s]
	elif r[0, 0] > r[1, 1] and r[0, 0] > r[2, 2]:
		s = 2.0 * math.sqrt(1.0 + r[0, 0] - r[1, 1] - r[2, 2])
		q = [0.25 * s, (r[0, 1] + r[1, 0]) / s, (r[0, 2] + r[2, 0]) / s, (r[2, 1] - r[1, 2]) / s]
	elif r[1, 1] > r[2, 2]:
		s = 2.0 * math.sqrt(1.0 + r[1, 1] - r[0, 0] - r[2, 2])
		q = [(r[0, 1] + r[1, 0]) / s, 0.25 * s, (r[1, 2] + r[2, 1]) / s, (r[0, 2] - r[2, 0]) / s]
	else:
		s = 2.0 * math.sqrt(1.0 + r[2, 2] - r[0, 0] - r[1, 1])
		q = [(r[0, 2] + r[2, 0]) / s, (r[1, 2] + r[2, 1]) / s, 0.25 * s, (r[1, 0] - r[0, 1]) / s]
	q = np.array(q)
	return q / np.linalg.norm(q)


def angle_deg(a, b):
	rel = qmul(a, b * np.array([-1.0, -1.0, -1.0, 1.0]))
	return 2.0 * math.degrees(math.atan2(np.linalg.norm(rel[:3]), abs(rel[3])))


class Worst:
	"""Largest value seen with a label."""

	def __init__(self):
		self.value, self.label = 0.0, ""

	def add(self, value, label):
		if value > self.value:
			self.value, self.label = value, label


def compare_viewer(sex, glb, info, server, report):
	tag = sex + ": "
	names = [glb.names[j][len(PREFIX):] for j in glb.joints]
	hips_height_src = source_hips_height(sex)
	n_vertices = len(glb.skin_inputs()[3])
	vertices = sorted({int(round(x)) for x in np.linspace(0, n_vertices - 1, VERTEX_SAMPLE)})
	worst_pos, worst_ori, worst_vert = Worst(), Worst(), Worst()
	per_action = {}
	counts = {"joint_samples": 0, "vertex_samples": 0}
	rest_done = False

	def compare_pose(mats, data, offset, label, worst_p, worst_o, worst_v, with_vertices):
		verts = data.get("__verts")
		for j in glb.joints:
			name = glb.names[j][len(PREFIX):]
			p = data[name]
			want = np.array([p["x"], p["y"] + offset, p["z"]])
			err = float(np.linalg.norm(mats[j][:3, 3] - want))
			worst_p.add(err, "%s / %s" % (name, label))
			worst_o.add(angle_deg(mat_to_quat(mats[j]), np.array(p["q"])), "%s / %s" % (name, label))
			counts["joint_samples"] += 1
		if with_vertices and verts is not None:
			got = glb.skinned_vertices(mats, vertices)
			want = np.array(verts) + np.array([0.0, offset, 0.0])
			errs = np.linalg.norm(got - want, axis=1)
			worst_v.add(float(errs.max()), "vertex %d / %s" % (vertices[int(errs.argmax())], label))
			counts["vertex_samples"] += len(vertices)

	for action in ACTIONS:
		meta = info[action]
		tr = glb.tracks(action)
		times = viewer_times(meta["n"], meta["loop"])
		data = server.evaluate("%s_%s.json" % (sex, action), times, names, vertices)
		adoc = json.loads((ANIM_WORK / "anims" / ("%s_%s.json" % (sex, action))).read_text(encoding="utf-8"))
		anchor = adoc["camera"].get("anchor_height")
		hips_h, src_h = hips_height_src
		offset = float(anchor if anchor is not None else hips_h * adoc["height_m"] / src_h)      # viewer anchorHeight, from the source model
		diffs = [p["up"] - p["y"] for joints in data["joints"].values() for nm, p in joints.items() if nm != "__verts"]
		measured = float(np.mean(diffs))
		check(max(diffs) - min(diffs) < UP_ROUNDING and abs(measured - offset) < 0.0006, tag + "%s: viewer ground offset (anchor height) = analytic value" % action,
			"analytic %.5f m, viewer up-y mean %.5f, spread %.5f" % (offset, measured, max(diffs) - min(diffs)))
		if not rest_done:
			rest_done = True
			compare_pose(glb.pose_matrices(None, 0.0), data["rest"], offset, "rest", worst_pos, worst_ori, worst_vert, True)
		a_pos, a_ori = Worst(), Worst()
		for t in times:
			k = int(math.floor(t + 1e-9))
			u = t - k
			time_s = (sum(meta["seg"][:k]) + u * meta["seg"][k]) / 1000.0
			joints = data["joints"].get("%g" % t) or data["joints"][str(t)]
			mats = glb.pose_matrices(tr, time_s)
			label = "%s / %.4f s" % (action, time_s)
			compare_pose(mats, joints, offset, label, a_pos, a_ori, worst_vert, u == 0.0)
		worst_pos.add(a_pos.value, a_pos.label)
		worst_ori.add(a_ori.value, a_ori.label)
		per_action[action] = {"position_mm": round(a_pos.value * 1000, 4), "orientation_deg": round(a_ori.value, 5)}
	check(worst_pos.value <= BONE_TOL_M, tag + "joint world positions match viewer.js (every key + 3 in-betweens per segment, 12 actions + rest)",
		"max %.4f mm at %s over %d joint samples" % (worst_pos.value * 1000, worst_pos.label, counts["joint_samples"]))
	check(worst_ori.value <= ORIENT_TOL_DEG, tag + "joint world orientations match viewer.js (same times)", "max %.5f deg at %s" % (worst_ori.value, worst_ori.label))
	check(worst_vert.value <= BONE_TOL_M, tag + "skinned vertices match viewer.js (%d vertices, rest + every action key)" % len(vertices),
		"max %.4f mm at %s over %d vertex samples" % (worst_vert.value * 1000, worst_vert.label, counts["vertex_samples"]))
	report["viewer_check"] = {"max_joint_position_error_mm": round(worst_pos.value * 1000, 4), "position_at": worst_pos.label,
		"max_joint_orientation_error_deg": round(worst_ori.value, 5), "orientation_at": worst_ori.label,
		"max_vertex_error_mm": round(worst_vert.value * 1000, 4), "vertex_at": worst_vert.label,
		"joint_samples": counts["joint_samples"], "vertex_samples": counts["vertex_samples"], "vertices_compared": len(vertices),
		"position_tolerance_mm": BONE_TOL_M * 1000, "orientation_tolerance_deg": ORIENT_TOL_DEG, "per_action_max": per_action,
		"method": "viewer.js in headless Edge (own patched copy), footlock on, rest + keys + u=0.25/0.5/0.75 per segment, linear glTF playback"}


def sha(path):
	return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def check_package(sex):
	tag = sex + ": "
	info = SEXES[sex]
	glb_path = OUT / "models" / ("player_%s.glb" % sex)
	glb = Glb(glb_path)
	doc, binary = glb.doc, glb.bin
	tint_index = doc["materials"][0]["extras"]["tint_mask_texture"]
	embedded = {
		"basecolor.jpg": view_bytes(doc, binary, doc["images"][doc["textures"][doc["materials"][0]["pbrMetallicRoughness"]["baseColorTexture"]["index"]]["source"]]["bufferView"]),
		"normal.png": view_bytes(doc, binary, doc["images"][doc["textures"][doc["materials"][0]["normalTexture"]["index"]]["source"]]["bufferView"]),
		"tint_mask.png": view_bytes(doc, binary, doc["images"][doc["textures"][tint_index]["source"]]["bufferView"]),
	}
	for name, blob in embedded.items():
		path = OUT / "game" / sex / name
		check(path.is_file() and path.read_bytes() == blob, tag + "game/%s/%s equals the bytes embedded in the GLB" % (sex, name))
	for name, suffix in SOURCE_SUFFIXES.items():
		src = TEXTURES / ("%s_%s" % (info["base"], suffix))
		dst = OUT / "source" / sex / name
		check(dst.is_file() and src.is_file() and sha(dst) == sha(src), tag + "source/%s/%s is a byte-identical copy" % (sex, name))
	for action in ACTIONS:
		src = ANIM_WORK / "anims" / ("%s_%s.json" % (sex, action))
		dst = OUT / "animations" / sex / ("%s.json" % action)
		check(dst.is_file() and sha(dst) == sha(src), tag + "animations/%s/%s.json is a byte-identical copy" % (sex, action))
	check((OUT / "reports" / ("player_%s.report.json" % sex)).is_file(), tag + "reports/player_%s.report.json exists" % sex)
	expected = {p.relative_to(OUT).as_posix() for p in (OUT / "game" / sex).glob("*")} | {p.relative_to(OUT).as_posix() for p in (OUT / "source" / sex).glob("*")} | \
		{p.relative_to(OUT).as_posix() for p in (OUT / "animations" / sex).glob("*")}
	check(len(expected) == 3 + len(SOURCE_SUFFIXES) + len(ACTIONS), tag + "no stray files in game / source / animations", "%d files" % len(expected))


def main():
	args = sys.argv[1:]
	unknown = [a for a in args if a not in SEXES]
	if unknown:
		print("unknown argument(s): %s (expected %s)" % (", ".join(unknown), " or ".join(SEXES)))
		return 2
	sexes = args or list(SEXES)
	t0 = time.time()
	loaded, infos = {}, {}
	check((OUT / "README.md").is_file(), "README.md exists")
	for sex in sexes:
		path = OUT / "models" / ("player_%s.glb" % sex)
		if not check(path.exists(), "%s exists" % path.name):
			continue
		glb = Glb(path)
		loaded[sex] = glb
		check_package(sex)
		check_contract(sex, glb)
		infos[sex] = check_animations(sex, glb)
	reports = {sex: json.loads((OUT / "reports" / ("player_%s.report.json" % sex)).read_text(encoding="utf-8")) for sex in loaded}
	server = None
	try:
		if loaded:
			server = Truth().__enter__()
			for sex, glb in loaded.items():
				compare_viewer(sex, glb, infos[sex], server, reports[sex])
				reports[sex]["tint_mask_seam_check"] = SEAM_REPORT.get(sex)
				(OUT / "reports" / ("player_%s.report.json" % sex)).write_text(json.dumps(reports[sex], indent="\t") + "\n", encoding="utf-8")
	finally:
		if server is not None:
			server.__exit__(None, None, None)
		if TMP.exists():
			shutil.rmtree(TMP)
	failed = [r for r in results if not r[0]]
	print("checks: %d passed, %d failed, %.1f s" % (len(results) - len(failed), len(failed), time.time() - t0))
	for r in failed:
		print("FAILED: %s %s" % (r[1], r[2]))
	return 1 if failed else 0


if __name__ == "__main__":
	sys.exit(main())
