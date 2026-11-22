"""Binary glTF (.glb) reading and writing with accessors as numpy arrays. Standard library + numpy, no Blender."""

import json
import struct

import numpy

GLB_MAGIC = 0x46546C67
GLB_VERSION = 2
CHUNK_JSON = 0x4E4F534A
CHUNK_BIN = 0x004E4942
GLB_HEADER_BYTES = 12
CHUNK_HEADER_BYTES = 8
# glTF: every chunk and every vertex attribute element starts on a 4-byte boundary
ALIGN = 4

COMPONENT_DTYPES = {
	5120: numpy.int8, 5121: numpy.uint8, 5122: numpy.int16, 5123: numpy.uint16, 5125: numpy.uint32, 5126: numpy.float32,
}
UNSIGNED_BYTE = 5121
UNSIGNED_SHORT = 5123
UNSIGNED_INT = 5125
FLOAT = 5126
TYPE_WIDTH = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}
WIDTH_TYPE = {width: name for name, width in TYPE_WIDTH.items()}
TARGET_VERTICES = 34962
TARGET_INDICES = 34963


def read_glb(path):
	with open(path, "rb") as stream:
		data = stream.read()
	magic, version, length = struct.unpack_from("<III", data, 0)
	if magic != GLB_MAGIC or version != GLB_VERSION:
		raise ValueError("%s: not a glTF 2.0 binary" % path)
	at = GLB_HEADER_BYTES
	document = None
	binary = b""
	while at < length:
		chunk_length, chunk_type = struct.unpack_from("<II", data, at)
		chunk = data[at + CHUNK_HEADER_BYTES:at + CHUNK_HEADER_BYTES + chunk_length]
		if chunk_type == CHUNK_JSON:
			document = json.loads(chunk.decode("utf-8"))
		elif chunk_type == CHUNK_BIN:
			binary = bytes(chunk)
		at += CHUNK_HEADER_BYTES + chunk_length
	if document is None:
		raise ValueError("%s: no JSON chunk" % path)
	return document, binary


def padded(data, fill):
	return data + fill * ((ALIGN - len(data) % ALIGN) % ALIGN)


def write_glb(path, document, binary):
	text = padded(json.dumps(document, separators=(",", ":")).encode("utf-8"), b" ")
	binary = padded(binary, b"\0")
	length = GLB_HEADER_BYTES + CHUNK_HEADER_BYTES * 2 + len(text) + len(binary)
	out = bytearray(struct.pack("<III", GLB_MAGIC, GLB_VERSION, length))
	out += struct.pack("<II", len(text), CHUNK_JSON) + text
	out += struct.pack("<II", len(binary), CHUNK_BIN) + binary
	with open(path, "wb") as stream:
		stream.write(bytes(out))


def accessor_bytes(document, binary, index):
	"""The accessor's elements exactly as stored (stride removed): one bytes object, count * element size."""
	accessor = document["accessors"][index]
	view = document["bufferViews"][accessor["bufferView"]]
	dtype = numpy.dtype(COMPONENT_DTYPES[accessor["componentType"]])
	element = dtype.itemsize * TYPE_WIDTH[accessor["type"]]
	stride = view.get("byteStride", element)
	base = view.get("byteOffset", 0) + accessor.get("byteOffset", 0)
	if stride == element:
		return binary[base:base + element * accessor["count"]]
	return b"".join(binary[base + i * stride:base + i * stride + element] for i in range(accessor["count"]))


def accessor_array(document, binary, index):
	"""(count, width) array in the stored component type (normalized integers are NOT scaled)."""
	accessor = document["accessors"][index]
	dtype = numpy.dtype(COMPONENT_DTYPES[accessor["componentType"]]).newbyteorder("<")
	width = TYPE_WIDTH[accessor["type"]]
	raw = numpy.frombuffer(accessor_bytes(document, binary, index), dtype=dtype)
	return raw.reshape(accessor["count"], width)


class builder:
	"""A new binary chunk: views and accessors appended to a document (its old views and accessors are dropped by
	the caller, or kept and re-added through copy_accessor)."""

	def __init__(self, document):
		self.document = document
		self.binary = bytearray()

	def add_view(self, data, target=None, stride=None):
		self.binary += b"\0" * ((ALIGN - len(self.binary) % ALIGN) % ALIGN)
		view = {"buffer": 0, "byteOffset": len(self.binary), "byteLength": len(data)}
		if target is not None:
			view["target"] = target
		if stride is not None:
			view["byteStride"] = stride
		self.binary += data
		self.document["bufferViews"].append(view)
		return len(self.document["bufferViews"]) - 1

	def add_accessor(self, array, component, kind=None, target=TARGET_VERTICES, normalized=False, min_max=False,
		stride=None):
		"""array: (count, width) or (count,). stride pads each element to that many bytes (a u8 scalar attribute takes
		4, the glTF vertex attribute alignment)."""
		values = numpy.asarray(array)
		if values.ndim == 1:
			values = values.reshape(-1, 1)
		count, width = values.shape
		dtype = numpy.dtype(COMPONENT_DTYPES[component]).newbyteorder("<")
		packed = numpy.ascontiguousarray(values.astype(dtype))
		element = dtype.itemsize * width
		if stride is not None and stride != element:
			rows = numpy.zeros((count, stride), dtype=numpy.uint8)
			rows[:, :element] = packed.view(numpy.uint8).reshape(count, element)
			data = rows.tobytes()
		else:
			data = packed.tobytes()
			stride = None
		accessor = {
			"bufferView": self.add_view(data, target, stride),
			"componentType": component,
			"count": int(count),
			"type": kind or WIDTH_TYPE[width],
		}
		if normalized:
			accessor["normalized"] = True
		if min_max:
			accessor["min"] = [float(v) for v in values.min(0)]
			accessor["max"] = [float(v) for v in values.max(0)]
		self.document["accessors"].append(accessor)
		return len(self.document["accessors"]) - 1

	def copy_accessor(self, source_document, source_binary, index, rows=None):
		"""A source accessor re-added with its exact element bytes (rows: an index array that re-orders or repeats
		elements; None keeps them all). min / max / normalized carry over (min / max recomputed when re-ordered)."""
		source = dict(source_document["accessors"][index])
		if "sparse" in source:
			raise ValueError("sparse accessors are not supported")
		array = accessor_array(source_document, source_binary, index)
		if rows is not None:
			array = array[rows]
		view = source_document["bufferViews"][source["bufferView"]]
		element = array.dtype.itemsize * array.shape[1]
		stride = view.get("byteStride")
		data = numpy.ascontiguousarray(array).tobytes()
		if stride is not None and stride != element:
			padded_rows = numpy.zeros((len(array), stride), dtype=numpy.uint8)
			padded_rows[:, :element] = numpy.ascontiguousarray(array).view(numpy.uint8).reshape(len(array), element)
			data = padded_rows.tobytes()
		else:
			stride = None
		source["bufferView"] = self.add_view(data, view.get("target"), stride)
		source.pop("byteOffset", None)
		source["count"] = int(len(array))
		if rows is not None and "min" in source:
			as_float = array.astype(numpy.float64)
			source["min"] = [type(m)(v) for m, v in zip(source["min"], as_float.min(0))]
			source["max"] = [type(m)(v) for m, v in zip(source["max"], as_float.max(0))]
		self.document["accessors"].append(source)
		return len(self.document["accessors"]) - 1

	def add_image(self, data, mime):
		view = self.add_view(data)
		self.document.setdefault("images", []).append({"bufferView": view, "mimeType": mime})
		return len(self.document["images"]) - 1

	def finish(self):
		self.document["buffers"] = [{"byteLength": len(padded(bytes(self.binary), b"\0"))}]
		return bytes(self.binary)


def node_parents(document):
	parents = {}
	for index, node in enumerate(document["nodes"]):
		for child in node.get("children", []):
			parents[child] = index
	return parents


def node_local(node):
	"""4x4 local matrix of a node from its matrix or TRS."""
	if "matrix" in node:
		return numpy.array(node["matrix"], dtype=numpy.float64).reshape(4, 4).T
	t = numpy.array(node.get("translation", [0.0, 0.0, 0.0]), dtype=numpy.float64)
	x, y, z, w = node.get("rotation", [0.0, 0.0, 0.0, 1.0])
	s = numpy.array(node.get("scale", [1.0, 1.0, 1.0]), dtype=numpy.float64)
	rotation = numpy.array([
		[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
		[2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
		[2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)],
	])
	out = numpy.eye(4)
	out[:3, :3] = rotation * s
	out[:3, 3] = t
	return out


def node_globals(document):
	"""Rest-pose global matrix of every node (the node TRS chain)."""
	parents = node_parents(document)
	cache = {}

	def global_of(index):
		if index not in cache:
			local = node_local(document["nodes"][index])
			cache[index] = global_of(parents[index]) @ local if index in parents else local
		return cache[index]

	return [global_of(i) for i in range(len(document["nodes"]))]


def skin_joint_names(document):
	return [document["nodes"][j].get("name", "") for j in document["skins"][0]["joints"]]
