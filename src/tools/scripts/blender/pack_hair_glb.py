"""Packs one sex's per-style hair .glb files into the client's models/hair_<sex>.glb.

Input: <in_dir>/<sex>_<n>.glb, one per hair style n (a style with no file - style 2, bald - has no hair), each
holding the same Mixamo skin as models/player_<sex>.glb and one mesh drawn with material "hair".

Output: <out_dir>/hair_<sex>.glb - the first style's skeleton and skin kept byte for byte, then one mesh node per
style named hair_<n> (mesh hair_<n>, its own material "hair" and strand image), every node bound to skin 0; no
animations. The client (player_model_library) maps a look's hair style to the node hair_<n> and draws that mesh
with the body's joint palette, so every input must carry the body's joints in the body's order with the same
inverse bind matrices: the script refuses any input whose skin differs from the first.

Why a direct glTF merge rather than a Blender re-export: re-importing seven skinned meshes gives seven armatures
to rebind and renames the materials hair.001..hair.006, while the client keys the hair tint on the exact material
name "hair". Merging the documents keeps every vertex, weight and matrix exactly as the fitting pass wrote it.
Standard library only, so it runs under plain Python or Blender 5.2's (blender --background --python
pack_hair_glb.py -- <args>).

Usage: python pack_hair_glb.py --in-dir working/player_renders/hair_glb --out-dir working/player_renders/glb
       [--sex male female]
"""

import argparse
import copy
import json
import math
import pathlib
import struct
import sys

GLB_MAGIC = 0x46546C67
GLB_VERSION = 2
CHUNK_JSON = 0x4E4F534A
CHUNK_BIN = 0x004E4942
GLB_HEADER_BYTES = 12
CHUNK_HEADER_BYTES = 8
CHUNK_ALIGN = 4
MAT4_BYTES = 64
MAT4_FLOATS = 16
# the styles the game's hair roster holds (hb_world hair_styles; appearance_hair_style_count)
HAIR_STYLE_COUNT = 8
HAIR_MATERIAL = "hair"
# inverse bind matrices may differ by float noise only
IBM_TOLERANCE = 1.0e-5


def read_glb(path):
	data = path.read_bytes()
	magic, version, length = struct.unpack_from("<III", data, 0)
	if magic != GLB_MAGIC or version != GLB_VERSION:
		raise ValueError(f"{path}: not a glTF 2.0 binary")
	at = GLB_HEADER_BYTES
	doc = None
	binary = b""
	while at < length:
		chunk_length, chunk_type = struct.unpack_from("<II", data, at)
		body = data[at + CHUNK_HEADER_BYTES:at + CHUNK_HEADER_BYTES + chunk_length]
		if chunk_type == CHUNK_JSON:
			doc = json.loads(body.decode("utf-8"))
		elif chunk_type == CHUNK_BIN:
			binary = bytes(body)
		at += CHUNK_HEADER_BYTES + chunk_length
	if doc is None:
		raise ValueError(f"{path}: no JSON chunk")
	return doc, binary


def padded(data, fill):
	remainder = len(data) % CHUNK_ALIGN
	return data + fill * ((CHUNK_ALIGN - remainder) % CHUNK_ALIGN)


def write_glb(path, doc, binary):
	text = padded(json.dumps(doc, separators=(",", ":")).encode("utf-8"), b" ")
	binary = padded(binary, b"\0")
	length = GLB_HEADER_BYTES + CHUNK_HEADER_BYTES + len(text) + CHUNK_HEADER_BYTES + len(binary)
	out = bytearray(struct.pack("<III", GLB_MAGIC, GLB_VERSION, length))
	out += struct.pack("<II", len(text), CHUNK_JSON) + text
	out += struct.pack("<II", len(binary), CHUNK_BIN) + binary
	path.write_bytes(bytes(out))


def joint_names(doc):
	return [doc["nodes"][joint].get("name", "") for joint in doc["skins"][0]["joints"]]


def inverse_binds(doc, binary):
	accessor = doc["accessors"][doc["skins"][0]["inverseBindMatrices"]]
	view = doc["bufferViews"][accessor["bufferView"]]
	start = view.get("byteOffset", 0) + accessor.get("byteOffset", 0)
	return [struct.unpack_from(f"<{MAT4_FLOATS}f", binary, start + MAT4_BYTES * index)
	        for index in range(accessor["count"])]


def check_style(path, doc, binary, base_names, base_binds):
	if len(doc.get("skins", [])) != 1:
		raise ValueError(f"{path}: {len(doc.get('skins', []))} skins, a hair piece has one")
	if joint_names(doc) != base_names:
		raise ValueError(f"{path}: its joints are not the first style's (names or order differ)")
	worst = max(abs(a - b) for mine, base in zip(inverse_binds(doc, binary), base_binds) for a, b in zip(mine, base))
	if not math.isfinite(worst) or worst > IBM_TOLERANCE:
		raise ValueError(f"{path}: inverse bind matrices differ from the first style's by {worst}")
	if doc.get("animations"):
		raise ValueError(f"{path}: carries animations; a hair piece has none")
	skinned = [node for node in doc["nodes"] if "mesh" in node and node.get("skin") == 0]
	if len(skinned) != 1:
		raise ValueError(f"{path}: {len(skinned)} skinned mesh nodes, a hair piece has one")
	for primitive in doc["meshes"][skinned[0]["mesh"]]["primitives"]:
		material = doc["materials"][primitive["material"]] if "material" in primitive else {}
		if material.get("name") != HAIR_MATERIAL:
			raise ValueError(f"{path}: a primitive's material is {material.get('name')!r}, not {HAIR_MATERIAL!r}")
	return skinned[0]


class merger:
	"""The output document: the first style whole, then each further style's mesh with what it references."""

	def __init__(self, doc, binary):
		self.doc = doc
		self.binary = bytearray(binary)

	def add_view(self, source_doc, source_binary, view_index):
		view = copy.deepcopy(source_doc["bufferViews"][view_index])
		start = view.get("byteOffset", 0)
		chunk = source_binary[start:start + view["byteLength"]]
		self.binary = bytearray(padded(bytes(self.binary), b"\0"))
		view["buffer"] = 0
		view["byteOffset"] = len(self.binary)
		self.binary += chunk
		self.doc["bufferViews"].append(view)
		return len(self.doc["bufferViews"]) - 1

	def add_accessor(self, source_doc, source_binary, accessor_index):
		accessor = copy.deepcopy(source_doc["accessors"][accessor_index])
		if "sparse" in accessor:
			raise ValueError("sparse accessors are not packed")
		if "bufferView" in accessor:
			accessor["bufferView"] = self.add_view(source_doc, source_binary, accessor["bufferView"])
		self.doc["accessors"].append(accessor)
		return len(self.doc["accessors"]) - 1

	def add_texture(self, source_doc, source_binary, texture_index):
		texture = copy.deepcopy(source_doc["textures"][texture_index])
		if "source" in texture:
			image = copy.deepcopy(source_doc["images"][texture["source"]])
			if "uri" in image:
				raise ValueError("an image is external; a .glb carries its images")
			image["bufferView"] = self.add_view(source_doc, source_binary, image["bufferView"])
			self.doc.setdefault("images", []).append(image)
			texture["source"] = len(self.doc["images"]) - 1
		if "sampler" in texture:
			self.doc.setdefault("samplers", []).append(copy.deepcopy(source_doc["samplers"][texture["sampler"]]))
			texture["sampler"] = len(self.doc["samplers"]) - 1
		self.doc.setdefault("textures", []).append(texture)
		return len(self.doc["textures"]) - 1

	def add_material(self, source_doc, source_binary, material_index):
		material = copy.deepcopy(source_doc["materials"][material_index])
		pbr = material.get("pbrMetallicRoughness", {})
		for slot in (pbr.get("baseColorTexture"), pbr.get("metallicRoughnessTexture"), material.get("normalTexture"),
		             material.get("occlusionTexture"), material.get("emissiveTexture")):
			if slot is not None:
				slot["index"] = self.add_texture(source_doc, source_binary, slot["index"])
		self.doc["materials"].append(material)
		return len(self.doc["materials"]) - 1

	def add_mesh(self, source_doc, source_binary, mesh_index, name):
		mesh = copy.deepcopy(source_doc["meshes"][mesh_index])
		mesh["name"] = name
		for primitive in mesh["primitives"]:
			primitive["attributes"] = {semantic: self.add_accessor(source_doc, source_binary, accessor)
			                           for semantic, accessor in primitive["attributes"].items()}
			if "indices" in primitive:
				primitive["indices"] = self.add_accessor(source_doc, source_binary, primitive["indices"])
			if "material" in primitive:
				primitive["material"] = self.add_material(source_doc, source_binary, primitive["material"])
		self.doc["meshes"].append(mesh)
		return len(self.doc["meshes"]) - 1

	def add_node(self, name, mesh_index, parent_index):
		self.doc["nodes"].append({"name": name, "mesh": mesh_index, "skin": 0})
		index = len(self.doc["nodes"]) - 1
		if parent_index is None:
			self.doc["scenes"][self.doc.get("scene", 0)]["nodes"].append(index)
		else:
			self.doc["nodes"][parent_index].setdefault("children", []).append(index)
		return index


def parent_of(doc, node_index):
	for index, node in enumerate(doc["nodes"]):
		if node_index in node.get("children", []):
			return index
	return None


def pack_sex(in_dir, out_dir, sex):
	styles = [(style, in_dir / f"{sex}_{style}.glb") for style in range(HAIR_STYLE_COUNT)]
	styles = [(style, path) for style, path in styles if path.is_file()]
	if not styles:
		raise ValueError(f"no {sex}_<n>.glb in {in_dir}")
	first_style, first_path = styles[0]
	base_doc, base_binary = read_glb(first_path)
	base_names = joint_names(base_doc)
	base_binds = inverse_binds(base_doc, base_binary)
	base_node = check_style(first_path, base_doc, base_binary, base_names, base_binds)
	out = merger(base_doc, base_binary)
	base_node["name"] = f"hair_{first_style}"
	out.doc["meshes"][base_node["mesh"]]["name"] = f"hair_{first_style}"
	parent = parent_of(out.doc, out.doc["nodes"].index(base_node))
	for style, path in styles[1:]:
		doc, binary = read_glb(path)
		node = check_style(path, doc, binary, base_names, base_binds)
		mesh = out.add_mesh(doc, binary, node["mesh"], f"hair_{style}")
		out.add_node(f"hair_{style}", mesh, parent)
		for extension in doc.get("extensionsUsed", []):
			if extension not in out.doc.setdefault("extensionsUsed", []):
				out.doc["extensionsUsed"].append(extension)
	out.doc["buffers"] = [{"byteLength": len(padded(bytes(out.binary), b"\0"))}]
	out.doc["asset"]["generator"] = "pack_hair_glb.py"
	target = out_dir / f"hair_{sex}.glb"
	write_glb(target, out.doc, bytes(out.binary))
	print(f"{target}: styles {[style for style, _ in styles]}, {len(base_names)} joints, "
	      f"{target.stat().st_size} bytes")


def main():
	argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else sys.argv[1:]
	parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
	parser.add_argument("--in-dir", required=True, type=pathlib.Path)
	parser.add_argument("--out-dir", required=True, type=pathlib.Path)
	parser.add_argument("--sex", nargs="+", default=["male", "female"], choices=["male", "female"])
	args = parser.parse_args(argv)
	args.out_dir.mkdir(parents=True, exist_ok=True)
	for sex in args.sex:
		pack_sex(args.in_dir, args.out_dir, sex)


if __name__ == "__main__":
	main()
