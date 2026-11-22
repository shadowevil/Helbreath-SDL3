"""Step 1 of the clean B bake (Blender 5.2, headless): the game body with one-tile UVs, the Tripo body fitted onto it,
and the raw bakes. Deterministic: same inputs, same outputs.

inputs
  working/player_renders/maximo_models/<sex>/<FBX>   the Mixamo source body the exporter decimates
  working/new_models/<TRIPO glb>                      the Tripo body (the muscle sculpt)
outputs (in --out, default ./build)
  <sex>_game_body<tag>.blend      armature + body: decimated to 8000 tris, smooth, unwrapped into one 0..1 tile
  <sex>_tripo_nm_1024.png         tangent-space normal bake (OpenGL/glTF, MikkTSpace) of the fitted Tripo, its own
                                  normal map ON
  <sex>_tripo_geo_1024.png        the same with the Tripo normal map OFF (sculpt geometry only)
  <sex>_tripo_albedo_1024.png     the Tripo base colour on the game UVs (locates the Tripo's sculpted underwear)
  <sex>_texels.npz                per texel at 512 (image rows, row 0 = top): rest position, vertex normal, tangent,
                                  bitangent sign, island id; coverage at 512 and 1024
  <sex>_step1.json                landmarks (FBX rest bone heads), fit distances, counts

usage: blender -b --factory-startup -P step1_bake.py -- <sex> [--out DIR] [--tag T] [--margin M] [--margin-method M]
       [--no-bake]      (--no-bake: only the .blend; used to rebuild old B's unwrap: --margin 0.004 --margin-method SCALED)
"""
import hashlib
import json
import math
import os
import sys
import tempfile

import bpy
import numpy as np
from mathutils import Matrix
from mathutils.bvhtree import BVHTree

HERE = os.path.dirname(os.path.abspath(__file__))


def find_root(start):
	"""the repo root: the first parent holding both src/ and working/"""
	p = start
	while os.path.dirname(p) != p:
		if os.path.isdir(os.path.join(p, "src")) and os.path.isdir(os.path.join(p, "working")):
			return p
		p = os.path.dirname(p)
	raise RuntimeError("no repo root above " + start)


ROOT = find_root(HERE)
FBX_UNIT_FIX = 100.0                         # export_player_glb.py FBX_UNIT_FIX
FBX = {"male": "base.fbx", "female": "stand_peace.fbx"}
TRIPO = {"male": "male body 3d model.glb", "female": "female human 3d model.glb"}
TARGET_TRIS = 8000                           # export_player_glb.py TARGET_TRIS
TRIS_TOLERANCE = 0.05
SMART_ANGLE_DEG = 66.0
MARGIN_PX_512 = 4                            # island gap at 512 (1 px at mip 2); 8 px cost 75% of the coverage (518 islands)
BAKE_RES = 1024                              # baked at 2x, step 3 averages down to the shipped 512
MAP_RES = 512
CAGE_M = 0.03                                # the fitted Tripo sits within 1.2 cm (p50) / 2.5 cm (p90) of the body
MAX_RAY_M = 0.06
BAKE_MARGIN_PX = 4
NEUTRAL_N = (0.5, 0.5, 1.0, 1.0)
MISS_RGB = (1.0, 0.0, 1.0, 1.0)
MAIN_CHILD = {"Hips": "Spine", "Spine2": "Neck", "LeftHand": "LeftHandMiddle1", "RightHand": "RightHandMiddle1",
	"LeftFoot": "LeftToeBase", "RightFoot": "RightToeBase", "Neck": "Head"}
LATERAL = {"Hips": ("LeftUpLeg", "RightUpLeg"), "Spine2": ("LeftShoulder", "RightShoulder")}
PARTS = {"head": lambda b: b.startswith("Head") or b.endswith("Eye"), "hands": lambda b: "Hand" in b,
	"feet": lambda b: b.endswith("Foot") or "Toe" in b}


def keep_temp_local(out):
	tmp = os.path.join(out, "tmp")
	os.makedirs(tmp, exist_ok=True)
	os.environ["TEMP"] = tmp
	os.environ["TMP"] = tmp
	tempfile.tempdir = tmp
	bpy.context.preferences.filepaths.temporary_directory = tmp


def tris(mesh):
	return sum(len(p.vertices) - 2 for p in mesh.polygons)


def make_active(objs):
	bpy.ops.object.select_all(action="DESELECT")
	for o in objs:
		o.select_set(True)
	bpy.context.view_layer.objects.active = objs[-1]


def base(name):
	return name.split("mixamorig")[-1].lstrip(":_") if "mixamorig" in name else name


def decimate(body):
	"""export_player_glb.decimate_body's collapse: COLLAPSE to TARGET_TRIS with X symmetry, one corrective retry"""
	ratio = TARGET_TRIS / tris(body.data)
	original = body.data.copy()
	for attempt in range(2):
		if attempt:
			body.data = original.copy()
		m = body.modifiers.new("decimate", "DECIMATE")
		m.decimate_type = "COLLAPSE"
		m.ratio = ratio
		m.use_symmetry = True
		m.symmetry_axis = "X"
		make_active([body])
		bpy.ops.object.modifier_move_to_index(modifier=m.name, index=0)
		bpy.ops.object.modifier_apply(modifier=m.name)
		t = tris(body.data)
		if abs(t - TARGET_TRIS) <= TARGET_TRIS * TRIS_TOLERANCE:
			break
		ratio *= TARGET_TRIS / t


def build_game_body(sex, margin, margin_method):
	before = set(bpy.data.objects)
	bpy.ops.import_scene.fbx(filepath=os.path.join(ROOT, "working", "player_renders", "maximo_models", sex, FBX[sex]),
		global_scale=FBX_UNIT_FIX, use_anim=False)
	objs = [o for o in bpy.data.objects if o not in before]
	arm = next(o for o in objs if o.type == "ARMATURE")
	hi = next(o for o in objs if o.type == "MESH" and o.name.endswith("_Body"))
	for o in objs:
		if o not in (arm, hi):
			bpy.data.objects.remove(o, do_unlink=True)
	for m in list(bpy.data.materials):
		bpy.data.materials.remove(m)
	make_active([arm, hi])
	bpy.ops.object.transform_apply(location=False, rotation=True, scale=True)
	arm.data.pose_position = "REST"
	arm.name = "player_" + sex
	body = hi
	body.name = "body"
	body.data.name = "body"
	# the source UVs are multi-tile (UDIM-style): dropped before the decimate, exactly as the export does
	while body.data.uv_layers:
		body.data.uv_layers.remove(body.data.uv_layers[0])
	decimate(body)
	make_active([body])
	bpy.ops.object.shade_smooth()
	body.data.uv_layers.new(name="UVMap")
	bpy.ops.object.mode_set(mode="EDIT")
	bpy.ops.mesh.select_all(action="SELECT")
	bpy.ops.uv.smart_project(angle_limit=math.radians(SMART_ANGLE_DEG), island_margin=margin, margin_method=margin_method)
	bpy.ops.object.mode_set(mode="OBJECT")
	mat = bpy.data.materials.new("skin")
	body.data.materials.clear()
	body.data.materials.append(mat)
	return arm, body


def main_child(bone):
	kids = {base(c.name): c for c in bone.children}
	want = MAIN_CHILD.get(base(bone.name))
	if want in kids:
		return kids[want]
	return bone.children[0] if len(bone.children) == 1 else None


def frame3(primary, lateral):
	a = primary.normalized()
	b = (lateral - a * lateral.dot(a)).normalized()
	return Matrix((a, b, a.cross(b))).transposed()


def fit_tripo(sex, farm, body):
	"""import the Tripo, scale it to the body's height, Hips on Hips, aim every bone at the FBX rest bone (parents
	first; Hips and Spine2 also match the leg / shoulder axis), apply the pose: a static fitted copy"""
	before = set(bpy.data.objects)
	bpy.ops.import_scene.gltf(filepath=os.path.join(ROOT, "working", "new_models", TRIPO[sex]))
	objs = [o for o in bpy.data.objects if o not in before]
	tarm = next(o for o in objs if o.type == "ARMATURE")
	tmesh = max((o for o in objs if o.type == "MESH"), key=lambda o: len(o.data.polygons))
	for o in objs:
		if o not in (tarm, tmesh):
			bpy.data.objects.remove(o, do_unlink=True)
	tarm.animation_data_clear()
	tmesh.animation_data_clear()
	tarm.data.pose_position = "POSE"
	for pb in tarm.pose.bones:
		pb.matrix_basis = Matrix.Identity(4)
	bpy.context.view_layer.update()
	tz = [(tmesh.matrix_world @ v.co).z for v in tmesh.data.vertices]
	bz = [(body.matrix_world @ v.co).z for v in body.data.vertices]
	scale = (max(bz) - min(bz)) / (max(tz) - min(tz))
	tarm.scale = tarm.scale * scale
	bpy.context.view_layer.update()
	fb = {base(b.name): b for b in farm.data.bones}
	tb = {base(b.name): b for b in tarm.data.bones}
	tarm.location = tarm.location + (farm.matrix_world @ fb["Hips"].head_local) - (tarm.matrix_world @ tarm.pose.bones[tb["Hips"].name].head)
	bpy.context.view_layer.update()
	order = []
	queue = [b for b in tarm.data.bones if b.parent is None]
	while queue:
		b = queue.pop(0)
		order.append(b)
		queue.extend(sorted(b.children, key=lambda c: c.name))
	rot_w = tarm.matrix_world.to_quaternion()
	posed = 0
	for b in order:
		name = base(b.name)
		c = main_child(b)
		if c is None or name not in fb or base(c.name) not in fb:
			continue
		pb, pc = tarm.pose.bones[b.name], tarm.pose.bones[c.name]
		t_dir = (tarm.matrix_world @ pc.head) - (tarm.matrix_world @ pb.head)
		f_dir = (farm.matrix_world @ fb[base(c.name)].head_local) - (farm.matrix_world @ fb[name].head_local)
		if t_dir.length < 1e-6 or f_dir.length < 1e-6:
			continue
		q = t_dir.rotation_difference(f_dir)
		if name in LATERAL and all(x in fb and x in tb for x in LATERAL[name]):
			l, r = LATERAL[name]
			t_lat = (tarm.matrix_world @ tarm.pose.bones[tb[l].name].head) - (tarm.matrix_world @ tarm.pose.bones[tb[r].name].head)
			f_lat = (farm.matrix_world @ fb[l].head_local) - (farm.matrix_world @ fb[r].head_local)
			q = (frame3(f_dir, f_lat) @ frame3(t_dir, t_lat).transposed()).to_quaternion()
		q_arm = rot_w.inverted() @ q @ rot_w
		h = pb.head.copy()
		pb.matrix = Matrix.Translation(h) @ q_arm.to_matrix().to_4x4() @ Matrix.Translation(-h) @ pb.matrix
		bpy.context.view_layer.update()
		posed += 1
	dg = bpy.context.evaluated_depsgraph_get()
	mesh = bpy.data.meshes.new_from_object(tmesh.evaluated_get(dg), preserve_all_data_layers=True, depsgraph=dg)
	fitted = bpy.data.objects.new("tripo_fitted", mesh)
	fitted.matrix_world = tmesh.matrix_world.copy()
	bpy.context.collection.objects.link(fitted)
	bpy.data.objects.remove(tmesh, do_unlink=True)
	bpy.data.objects.remove(tarm, do_unlink=True)
	bpy.context.view_layer.update()
	return fitted, posed, scale


def fit_distances(body, other):
	ov = [other.matrix_world @ v.co for v in other.data.vertices]
	other.data.calc_loop_triangles()
	bvh = BVHTree.FromPolygons(ov, [tuple(t.vertices) for t in other.data.loop_triangles])
	d = sorted(bvh.find_nearest(body.matrix_world @ v.co)[3] for v in body.data.vertices)
	n = len(d)
	return {"p50": round(d[n // 2], 4), "p90": round(d[int(n * 0.9)], 4), "p99": round(d[int(n * 0.99)], 4), "max": round(d[-1], 4)}


def mesh_arrays(obj):
	mesh = obj.data
	mesh.calc_loop_triangles()
	mesh.calc_tangents(uvmap="UVMap")
	nl = len(mesh.loops)
	uv = np.empty(nl * 2, np.float64)
	mesh.uv_layers["UVMap"].data.foreach_get("uv", uv)
	lt = np.empty(len(mesh.loop_triangles) * 3, np.int64)
	mesh.loop_triangles.foreach_get("loops", lt)
	vi = np.empty(nl, np.int64)
	mesh.loops.foreach_get("vertex_index", vi)
	co = np.empty(len(mesh.vertices) * 3, np.float64)
	mesh.vertices.foreach_get("co", co)
	tan = np.empty(nl * 3, np.float64)
	mesh.loops.foreach_get("tangent", tan)
	sgn = np.empty(nl, np.float64)
	mesh.loops.foreach_get("bitangent_sign", sgn)
	cn = np.empty(nl * 3, np.float64)
	mesh.corner_normals.foreach_get("vector", cn)
	m = np.array(obj.matrix_world)
	co = co.reshape(-1, 3) @ m[:3, :3].T + m[:3, 3]
	rot = m[:3, :3]
	# body parts from the skin weights: the share of each vertex bound to the head, hand or foot bones
	group_part = {}
	for g in obj.vertex_groups:
		b = base(g.name)
		part = next((p for p, test in PARTS.items() if test(b)), None)
		if part:
			group_part[g.index] = part
	parts = {p: np.zeros(len(mesh.vertices)) for p in PARTS}
	for v in mesh.vertices:
		total = sum(e.weight for e in v.groups) or 1.0
		for e in v.groups:
			if e.group in group_part:
				parts[group_part[e.group]][v.index] += e.weight / total
	return {"uv": uv.reshape(-1, 2), "tri": lt.reshape(-1, 3), "vi": vi, "co": co, "tan": tan.reshape(-1, 3) @ rot.T,
		"sgn": sgn, "nrm": cn.reshape(-1, 3) @ rot.T, "parts": parts}


def uv_hash(uv):
	return hashlib.sha256(np.round(uv, 5).astype(np.float32).tobytes()).hexdigest()


def islands(a):
	"""union-find over triangles that share a UV edge (both corners: same vertex, same UV)"""
	tri = a["tri"]
	parent = list(range(len(tri)))

	def find(x):
		while parent[x] != x:
			parent[x] = parent[parent[x]]
			x = parent[x]
		return x
	key = lambda l: (int(a["vi"][l]), round(float(a["uv"][l, 0]), 6), round(float(a["uv"][l, 1]), 6))
	edges = {}
	for t, loops in enumerate(tri):
		k = [key(l) for l in loops]
		for i in range(3):
			e = tuple(sorted((k[i], k[(i + 1) % 3])))
			if e in edges:
				ra, rb = find(t), find(edges[e])
				if ra != rb:
					parent[max(ra, rb)] = min(ra, rb)
			else:
				edges[e] = t
	roots = sorted({find(t) for t in range(len(tri))})
	index = {r: i for i, r in enumerate(roots)}
	return np.array([index[find(t)] for t in range(len(tri))], np.int32)


def raster(a, res, island_of=None, attrs=True):
	"""per texel (image rows: row 0 = top = v 1): coverage and, with attrs, the barycentric rest position, vertex
	normal, tangent, bitangent sign and island id of the triangle under the texel centre"""
	cover = np.zeros((res, res), bool)
	out = {}
	if attrs:
		out = {"pos": np.zeros((res, res, 3), np.float32), "nrm": np.zeros((res, res, 3), np.float32),
			"tan": np.zeros((res, res, 3), np.float32), "sgn": np.ones((res, res), np.float32), "island": np.full((res, res), -1, np.int32)}
		for p in PARTS:
			out["part_" + p] = np.zeros((res, res), np.float32)
	for t, loops in enumerate(a["tri"]):
		p = a["uv"][loops] * res
		x0, x1 = max(0, int(math.floor(p[:, 0].min() - 0.5))), min(res - 1, int(math.ceil(p[:, 0].max() - 0.5)))
		y0, y1 = max(0, int(math.floor(p[:, 1].min() - 0.5))), min(res - 1, int(math.ceil(p[:, 1].max() - 0.5)))
		if x1 < x0 or y1 < y0:
			continue
		xs, ys = np.meshgrid(np.arange(x0, x1 + 1) + 0.5, np.arange(y0, y1 + 1) + 0.5)
		(ax, ay), (bx, by), (cx, cy) = p
		den = (by - cy) * (ax - cx) + (cx - bx) * (ay - cy)
		if abs(den) < 1e-12:
			continue
		w0 = ((by - cy) * (xs - cx) + (cx - bx) * (ys - cy)) / den
		w1 = ((cy - ay) * (xs - cx) + (ax - cx) * (ys - cy)) / den
		w2 = 1.0 - w0 - w1
		inside = (w0 >= -1e-9) & (w1 >= -1e-9) & (w2 >= -1e-9)
		if not inside.any():
			continue
		cols = (xs[inside] - 0.5).astype(np.int64)
		rows = res - 1 - (ys[inside] - 0.5).astype(np.int64)
		cover[rows, cols] = True
		if not attrs:
			continue
		w = np.stack([w0[inside], w1[inside], w2[inside]], -1)
		v = a["vi"][loops]
		out["pos"][rows, cols] = w @ a["co"][v]
		out["nrm"][rows, cols] = w @ a["nrm"][loops]
		out["tan"][rows, cols] = w @ a["tan"][loops]
		out["sgn"][rows, cols] = a["sgn"][loops[0]]
		out["island"][rows, cols] = island_of[t]
		for p in PARTS:
			out["part_" + p][rows, cols] = w @ a["parts"][p][v]
	if attrs:
		n = out["nrm"]
		out["nrm"] = n / np.maximum(np.linalg.norm(n, axis=-1, keepdims=True), 1e-9)
	out["cover"] = cover
	return out


def bake_target(body, name, non_color, fill):
	img = bpy.data.images.new(name, BAKE_RES, BAKE_RES, alpha=False, float_buffer=False)
	img.colorspace_settings.name = "Non-Color" if non_color else "sRGB"
	img.pixels.foreach_set(np.tile(np.array(fill, np.float32), BAKE_RES * BAKE_RES))
	nodes = body.data.materials[0].node_tree.nodes
	for n in nodes:
		n.select = False
	tex = nodes.new("ShaderNodeTexImage")
	tex.image = img
	tex.select = True
	nodes.active = tex
	return img


def save_image(img, path):
	img.filepath_raw = path
	img.file_format = "PNG"
	img.save()


def tripo_normal_links(obj):
	"""the links from a Normal Map node into a BSDF Normal input, over the Tripo's materials"""
	found = []
	for slot in obj.material_slots:
		if slot.material is None or slot.material.node_tree is None:
			continue
		tree = slot.material.node_tree
		for link in tree.links:
			if link.to_socket.name == "Normal" and link.to_node.type == "BSDF_PRINCIPLED":
				found.append((tree, link))
	return found


def main():
	args = sys.argv[sys.argv.index("--") + 1:]
	sex = args[0]
	opt = lambda k, d: args[args.index(k) + 1] if k in args else d
	out = os.path.abspath(opt("--out", os.path.join(ROOT, ".claude", "scratch", "body_normal", "build")))
	tag = opt("--tag", "")
	margin = float(opt("--margin", MARGIN_PX_512 / MAP_RES))
	margin_method = opt("--margin-method", "FRACTION")
	os.makedirs(out, exist_ok=True)
	keep_temp_local(out)
	bpy.ops.wm.read_factory_settings(use_empty=True)
	keep_temp_local(out)
	arm, body = build_game_body(sex, margin, margin_method)
	report = {"sex": sex, "tag": tag, "angle_deg": SMART_ANGLE_DEG, "margin": margin, "margin_method": margin_method, "tris": tris(body.data),
		"verts": len(body.data.vertices)}
	a = mesh_arrays(body)
	# the exporter re-runs the same unwrap and must get these UVs exactly: sha256 of the per-loop UVs at 1e-5
	report["uv_sha256"] = uv_hash(a["uv"])
	if "--no-bake" not in args:
		fitted, posed, scale = fit_tripo(sex, arm, body)
		report.update({"bones_posed": posed, "tripo_scale": round(scale, 5), "fit_m": fit_distances(body, fitted)})
		scene = bpy.context.scene
		scene.render.engine = "CYCLES"
		scene.cycles.device = "CPU"
		scene.cycles.samples = 1
		bk = scene.render.bake
		bk.use_selected_to_active = True
		bk.cage_extrusion = CAGE_M
		bk.max_ray_distance = MAX_RAY_M
		bk.margin = BAKE_MARGIN_PX
		bk.use_clear = False
		nkw = dict(type="NORMAL", normal_space="TANGENT", normal_r="POS_X", normal_g="POS_Y", normal_b="POS_Z")
		body.data.materials[0].use_nodes = True
		img = bake_target(body, "nm", True, NEUTRAL_N)
		make_active([fitted, body])
		bpy.ops.object.bake(**nkw)
		save_image(img, os.path.join(out, "%s_tripo_nm_%d.png" % (sex, BAKE_RES)))
		img = bake_target(body, "albedo", False, MISS_RGB)
		make_active([fitted, body])
		bpy.ops.object.bake(type="DIFFUSE", pass_filter={"COLOR"})
		save_image(img, os.path.join(out, "%s_tripo_albedo_%d.png" % (sex, BAKE_RES)))
		links = tripo_normal_links(fitted)
		report["tripo_normal_map_links"] = len(links)
		for tree, link in links:
			tree.links.remove(link)
		img = bake_target(body, "geo", True, NEUTRAL_N)
		make_active([fitted, body])
		bpy.ops.object.bake(**nkw)
		save_image(img, os.path.join(out, "%s_tripo_geo_%d.png" % (sex, BAKE_RES)))
		bpy.data.objects.remove(fitted, do_unlink=True)
		island_of = islands(a)
		t512 = raster(a, MAP_RES, island_of)
		c1024 = raster(a, BAKE_RES, attrs=False)["cover"]
		np.savez_compressed(os.path.join(out, "%s_texels.npz" % sex), pos=t512["pos"], nrm=t512["nrm"], tan=t512["tan"],
			sgn=t512["sgn"], island=t512["island"], cover=t512["cover"], cover1024=c1024,
			**{"part_" + p: t512["part_" + p] for p in PARTS})
		report["islands"] = int(island_of.max()) + 1
		report["cover_fraction_512"] = round(float(t512["cover"].mean()), 4)
		report["landmarks"] = {base(b.name): [round(x, 5) for x in (arm.matrix_world @ b.head_local)] for b in arm.data.bones}
	# the .blend step 4 exports from: armature + body, the bake nodes removed
	mat = body.data.materials[0]
	if mat.node_tree is not None:
		for n in [n for n in mat.node_tree.nodes if n.type == "TEX_IMAGE"]:
			mat.node_tree.nodes.remove(n)
	for img in list(bpy.data.images):
		bpy.data.images.remove(img)
	bpy.ops.wm.save_as_mainfile(filepath=os.path.join(out, "%s_game_body%s.blend" % (sex, tag)), compress=True)
	with open(os.path.join(out, "%s_step1%s.json" % (sex, tag)), "w", encoding="utf-8") as f:
		json.dump(report, f, indent="\t")
	print("step1", sex, json.dumps({k: v for k, v in report.items() if k != "landmarks"}))


if __name__ == "__main__":
	main()
