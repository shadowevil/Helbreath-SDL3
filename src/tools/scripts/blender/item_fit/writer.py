"""An item .glb written directly from the fitted mesh: the body's skeleton nodes and skin copied byte for byte (the
same joints, order and inverse binds, so the client checks it with same_skeleton), one skinned mesh, no clips.

A direct writer rather than Blender's exporter: re-exporting an imported armature reorders nothing but recomputes
the inverse binds in float, and the client needs them bit-exact.
"""

import copy
import os

import bpy
import numpy

from . import glb, scene, zones

MAX_INFLUENCES = 4
# the item texture's longest side (px): reduced with Lanczos (a high-sharpness resample, never linear)
TEXTURE_PX = 1024
TEXTURE_JPEG_QUALITY = 90
TILE_PX = 512                 # a repeating texture's side (a tile repeats, so it needs no atlas resolution)
LANCZOS_LOBES = 3
TINT_MATERIAL = "tint"
CLOTH_ROUGHNESS = 0.9
METAL_ROUGHNESS = 0.6
# a weight below this is dropped before the four kept are normalised
WEIGHT_EPSILON = 1e-4


def lanczos_taps(size_in, size_out):
	"""Per output sample: its source indices and Lanczos weights, (size_out, taps) each (the weights of
	export_player_glb.lanczos_matrix, kept sparse: Blender's numpy has no BLAS, a dense product takes ~45 s)."""
	factor = size_in / size_out
	radius = LANCZOS_LOBES * factor
	width = int(numpy.ceil(2 * radius)) + 1
	index = numpy.zeros((size_out, width), dtype=numpy.int64)
	weight = numpy.zeros((size_out, width), dtype=numpy.float32)
	for i in range(size_out):
		centre = (i + 0.5) * factor - 0.5
		taps = numpy.arange(int(numpy.floor(centre - radius)) + 1, int(numpy.floor(centre + radius)) + 1)
		x = (taps - centre) / factor
		w = numpy.sinc(x) * numpy.sinc(x / LANCZOS_LOBES)
		index[i, :len(taps)] = numpy.clip(taps, 0, size_in - 1)
		weight[i, :len(taps)] = w / w.sum()
	return index, weight


def lanczos_resize(plane, out_h, out_w):
	"""A 2D plane reduced to out_h x out_w: rows then columns, each a weighted sum of its taps."""
	index, weight = lanczos_taps(plane.shape[0], out_h)
	rows = numpy.einsum("ok,okw->ow", weight, plane[index])
	index, weight = lanczos_taps(plane.shape[1], out_w)
	return numpy.einsum("ok,hok->ho", weight, rows[:, index])


def find_image(obj):
	for slot in obj.material_slots:
		material = slot.material
		if material and material.node_tree:
			for node in material.node_tree.nodes:
				if node.type == "TEX_IMAGE" and node.image is not None:
					return node.image
	return None


def texture_jpeg(image, scratch, name):
	"""The item's basecolor as JPEG bytes, its longest side reduced to TEXTURE_PX. Returns (bytes, info)."""
	width, height = image.size
	pixels = numpy.empty(width * height * 4, dtype=numpy.float32)
	image.pixels.foreach_get(pixels)
	rgba = pixels.reshape(height, width, 4)
	scale = min(1.0, TEXTURE_PX / max(width, height))
	out_w, out_h = max(1, int(round(width * scale))), max(1, int(round(height * scale)))
	if scale < 1.0:
		planes = [numpy.clip(lanczos_resize(rgba[..., k], out_h, out_w), 0.0, 1.0) for k in range(3)]
		rgba = numpy.stack(planes + [numpy.ones((out_h, out_w), numpy.float32)], -1)
	rgba[..., 3] = 1.0
	made = bpy.data.images.new(name + "_basecolor", width=out_w, height=out_h, alpha=False)
	made.pixels.foreach_set(numpy.ascontiguousarray(rgba, dtype=numpy.float32).ravel())
	path = os.path.join(scratch, name + "_basecolor.jpg")
	made.filepath_raw = path
	made.file_format = "JPEG"
	made.save(filepath=path, quality=TEXTURE_JPEG_QUALITY)
	bpy.data.images.remove(made)
	with open(path, "rb") as stream:
		data = stream.read()
	os.remove(path)
	return data, {"source_px": [width, height], "px": [out_w, out_h], "jpeg_bytes": len(data)}


def tile_texture_jpeg(image, scratch, name, patch_px):
	"""A seamless repeating texture from one clean square of the item's own texture: patch_px = [x, y, size] in
	image pixels from the top left, mirrored into a 2x2 tile (mirrored edges always meet) and resampled to TILE_PX
	with Lanczos. Returns (bytes, info)."""
	width, height = image.size
	pixels = numpy.empty(width * height * 4, dtype=numpy.float32)
	image.pixels.foreach_get(pixels)
	rgba = pixels.reshape(height, width, 4)
	if len(patch_px) != 3:
		raise ValueError("tile_texture patch_px %s: needs [x, y, size]" % (patch_px,))
	x, y, size = (int(v) for v in patch_px)
	if size <= 0 or x < 0 or y < 0 or x + size > width or y + size > height:
		raise ValueError("tile_texture patch_px %s lies outside the %dx%d texture" % (patch_px, width, height))
	# Blender stores rows bottom up
	patch = rgba[height - y - size:height - y, x:x + size, :3]
	tile = numpy.concatenate([numpy.concatenate([patch, patch[:, ::-1]], 1),
		numpy.concatenate([patch[::-1], patch[::-1, ::-1]], 1)], 0)
	planes = [numpy.clip(lanczos_resize(tile[..., k], TILE_PX, TILE_PX), 0.0, 1.0) for k in range(3)]
	out = numpy.stack(planes + [numpy.ones((TILE_PX, TILE_PX), numpy.float32)], -1)
	made = bpy.data.images.new(name + "_tile", width=TILE_PX, height=TILE_PX, alpha=False)
	made.pixels.foreach_set(numpy.ascontiguousarray(out, dtype=numpy.float32).ravel())
	path = os.path.join(scratch, name + "_tile.jpg")
	made.filepath_raw = path
	made.file_format = "JPEG"
	made.save(filepath=path, quality=TEXTURE_JPEG_QUALITY)
	bpy.data.images.remove(made)
	with open(path, "rb") as stream:
		data = stream.read()
	os.remove(path)
	return data, {"source_px": [width, height], "patch_px": [x, y, size], "px": [TILE_PX, TILE_PX], "jpeg_bytes": len(data)}


def mesh_arrays(obj, arm, joint_names, face_zone):
	"""The bind-pose mesh of a fitted item as glTF vertex arrays. face_zone(centroids in glTF space) -> zone per
	triangle. Vertices split by (vertex, uv, zone)."""
	mesh = obj.data
	mesh.calc_loop_triangles()
	count = len(mesh.vertices)
	co = numpy.empty(count * 3)
	mesh.vertices.foreach_get("co", co)
	co = co.reshape(-1, 3)
	normals = numpy.empty(count * 3)
	mesh.vertex_normals.foreach_get("vector", normals)
	normals = normals.reshape(-1, 3)
	loops = numpy.empty(len(mesh.loop_triangles) * 3, dtype=numpy.int64)
	mesh.loop_triangles.foreach_get("loops", loops)
	loops = loops.reshape(-1, 3)
	loop_vertex = numpy.empty(len(mesh.loops), dtype=numpy.int64)
	mesh.loops.foreach_get("vertex_index", loop_vertex)
	uv_layer = mesh.uv_layers.active
	loop_uv = numpy.zeros((len(mesh.loops), 2))
	if uv_layer is not None:
		flat = numpy.empty(len(mesh.loops) * 2)
		uv_layer.data.foreach_get("uv", flat)
		loop_uv = flat.reshape(-1, 2)
	position_gltf = scene.to_gltf(arm, co)
	normal_gltf = scene.to_gltf_direction(arm, normals)
	triangle_vertices = loop_vertex[loops]
	tri_zone = face_zone(position_gltf[triangle_vertices].mean(1))
	groups = {g.index: g.name for g in obj.vertex_groups}
	joint_of = {name: i for i, name in enumerate(joint_names)}
	stray = sorted(name for name in groups.values() if name not in joint_of)
	if stray:
		raise RuntimeError("%s: vertex groups that are not skeleton joints: %s" % (obj.name, ", ".join(stray)))
	joints = numpy.zeros((count, MAX_INFLUENCES), dtype=numpy.uint8)
	weights = numpy.zeros((count, MAX_INFLUENCES), dtype=numpy.float32)
	worst_dropped = 0.0
	unweighted = [v.index for v in mesh.vertices if not any(e.weight > WEIGHT_EPSILON for e in v.groups)]
	if unweighted:
		# binding them to joint 0 would pin them to the root while the body moves
		raise RuntimeError("%s: %d vertices carry no weight (first %s)" % (obj.name, len(unweighted), unweighted[:8]))
	for vertex in mesh.vertices:
		entries = sorted(((e.weight, joint_of[groups[e.group]]) for e in vertex.groups if e.weight > WEIGHT_EPSILON), reverse=True)
		worst_dropped = max([worst_dropped] + [w for w, _j in entries[MAX_INFLUENCES:]])
		entries = entries[:MAX_INFLUENCES]
		total = sum(w for w, _j in entries)
		for slot, (w, j) in enumerate(entries):
			joints[vertex.index, slot] = j
			weights[vertex.index, slot] = w / total
	# the float32 sum is made exact on the largest weight
	weights[:, 0] += numpy.float32(1.0) - weights.sum(1, dtype=numpy.float32)
	keys = {}
	rows = []
	row_uv = []
	row_zone = []
	triangles = numpy.empty_like(loops)
	for t, corners in enumerate(loops):
		for k, loop in enumerate(corners):
			vertex = int(loop_vertex[loop])
			uv = (float(loop_uv[loop, 0]), float(loop_uv[loop, 1]))
			key = (vertex, uv, int(tri_zone[t]))
			if key not in keys:
				keys[key] = len(rows)
				rows.append(vertex)
				row_uv.append(uv)
				row_zone.append(int(tri_zone[t]))
			triangles[t, k] = keys[key]
	rows = numpy.array(rows)
	uv = numpy.array(row_uv)
	return {
		"positions": position_gltf[rows].astype(numpy.float32),
		"normals": normal_gltf[rows].astype(numpy.float32),
		"uvs": numpy.stack([uv[:, 0], 1.0 - uv[:, 1]], 1).astype(numpy.float32),
		"joints": joints[rows],
		"weights": weights[rows],
		"zones": numpy.array(row_zone, dtype=numpy.uint8),
		"triangles": triangles,
		"source_vertices": rows,
		"worst_dropped_weight": float(worst_dropped),
	}


def skeleton_nodes(document):
	"""The node indices kept for an item: the skin's joints and their ancestors (the body's root)."""
	parents = glb.node_parents(document)
	keep = set()
	for joint in document["skins"][0]["joints"]:
		node = joint
		while node is not None and node not in keep:
			keep.add(node)
			node = parents.get(node)
	return sorted(keep)


def write_item(body_path, out_path, key, arrays, image_bytes, roughness):
	"""One item glb on the body's skeleton: the body's joint nodes and skin (inverse binds byte for byte), one mesh
	node named key with one primitive, material TINT_MATERIAL."""
	body, body_binary = glb.read_glb(body_path)
	keep = skeleton_nodes(body)
	remap = {old: new for new, old in enumerate(keep)}
	document = {"asset": {"version": "2.0", "generator": "export_item_glb.py"}, "scene": 0, "nodes": [],
		"bufferViews": [], "accessors": [], "meshes": [], "materials": [], "skins": []}
	for old in keep:
		node = copy.deepcopy(body["nodes"][old])
		node.pop("mesh", None)
		node.pop("skin", None)
		children = [remap[c] for c in node.get("children", []) if c in remap]
		if children:
			node["children"] = children
		else:
			node.pop("children", None)
		document["nodes"].append(node)
	roots = [remap[n] for n in body["scenes"][body.get("scene", 0)]["nodes"] if n in remap]
	writer = glb.builder(document)
	skin = copy.deepcopy(body["skins"][0])
	skin["joints"] = [remap[j] for j in skin["joints"]]
	skin["inverseBindMatrices"] = writer.copy_accessor(body, body_binary, skin["inverseBindMatrices"])
	document["skins"].append(skin)
	attributes = {
		"POSITION": writer.add_accessor(arrays["positions"], glb.FLOAT, "VEC3", min_max=True),
		"NORMAL": writer.add_accessor(arrays["normals"], glb.FLOAT, "VEC3"),
		"TEXCOORD_0": writer.add_accessor(arrays["uvs"], glb.FLOAT, "VEC2"),
		"JOINTS_0": writer.add_accessor(arrays["joints"], glb.UNSIGNED_BYTE, "VEC4"),
		"WEIGHTS_0": writer.add_accessor(arrays["weights"], glb.FLOAT, "VEC4"),
		zones.ATTRIBUTE: writer.add_accessor(arrays["zones"], glb.UNSIGNED_BYTE, "SCALAR", stride=zones.ATTRIBUTE_STRIDE),
	}
	component = glb.UNSIGNED_SHORT if len(arrays["positions"]) <= 65535 else glb.UNSIGNED_INT
	indices = writer.add_accessor(arrays["triangles"].reshape(-1), component, "SCALAR", target=glb.TARGET_INDICES)
	material = {"name": TINT_MATERIAL, "doubleSided": True,
		"pbrMetallicRoughness": {"metallicFactor": 0.0, "roughnessFactor": roughness}}
	if image_bytes is not None:
		document["images"] = []
		writer.add_image(image_bytes, "image/jpeg")
		document["samplers"] = [{}]
		document["textures"] = [{"sampler": 0, "source": 0}]
		material["pbrMetallicRoughness"]["baseColorTexture"] = {"index": 0}
	document["materials"].append(material)
	document["meshes"].append({"name": key, "primitives": [{"attributes": attributes, "indices": indices, "material": 0}]})
	document["nodes"].append({"name": key, "mesh": 0, "skin": 0})
	mesh_node = len(document["nodes"]) - 1
	if roots:
		document["nodes"][roots[0]].setdefault("children", []).append(mesh_node)
	else:
		roots = [mesh_node]
	document["scenes"] = [{"name": "Scene", "nodes": roots}]
	glb.write_glb(out_path, document, writer.finish())
	return {"bytes": os.path.getsize(out_path), "vertices": int(len(arrays["positions"])),
		"tris": int(len(arrays["triangles"])), "joints": len(skin["joints"])}


def check_skeleton(item_path, body_path):
	"""The item's skin against the body's: same joint names in order, inverse binds byte-equal, no clips."""
	item, item_binary = glb.read_glb(item_path)
	body, body_binary = glb.read_glb(body_path)
	ibm_item = glb.accessor_bytes(item, item_binary, item["skins"][0]["inverseBindMatrices"])
	ibm_body = glb.accessor_bytes(body, body_binary, body["skins"][0]["inverseBindMatrices"])
	joints_item = [item["nodes"][j] for j in item["skins"][0]["joints"]]
	joints_body = [body["nodes"][j] for j in body["skins"][0]["joints"]]
	same_trs = all({k: a.get(k) for k in ("name", "translation", "rotation", "scale")} ==
		{k: b.get(k) for k in ("name", "translation", "rotation", "scale")} for a, b in zip(joints_item, joints_body))
	return {"joint_names_equal": glb.skin_joint_names(item) == glb.skin_joint_names(body),
		"inverse_binds_byte_equal": ibm_item == ibm_body, "joint_rest_equal": same_trs,
		"animations": len(item.get("animations", [])), "joint_count": len(item["skins"][0]["joints"])}
