"""HBM1 .map reader / rewriter (shared/game/map_file.h + .cpp, format v2; .claude/design/decisions/map-format.md).

Parses the header, the section table and every section's STORED bytes, decodes a plane on request, recomputes the
header content_hash exactly as compute_map_content_hash, and rebuilds a file with one section replaced. Every byte it
is not asked to change (header fields, other sections' stored bytes, gaps, trailing bytes, unknown sections) is copied
through unchanged; only the replaced section's stored bytes and size, the offsets of the sections physically after it,
and the content_hash move.
"""

import os
import struct
import zlib

MAP_MAGIC = b"HBM1"
MAP_FORMAT_VERSION = 3
# v3 (HB-0757): the attribute plane holds only blocked and water. v2 is read only on request (convert_v3.py), so no
# other tool can rewrite a v2 file the game would refuse.
LEGACY_VERSION = 2
HEADER_VERSION_OFFSET = 4
VERSION_FIELD = struct.Struct("<H")
HEADER = struct.Struct("<4sHH32sHHQH")     # magic, version, flags, name, width, height, content_hash, section count
SECTION = struct.Struct("<HHIII")           # id, flags, offset, stored size, raw size
HEADER_HASH_OFFSET = 4 + 2 + 2 + 32 + 2 + 2  # byte offset of content_hash inside the fixed header
HASH_FIELD = struct.Struct("<Q")

SECTION_TILE_ID = 1
SECTION_ATTRIBUTES = 2
SECTION_PROVENANCE = 3
SECTION_FLAG_DEFLATE = 0x0001

FLAG_BLOCKED = 0x01
FLAG_WATER = 0x04
V3_ATTRIBUTE_BITS = FLAG_BLOCKED | FLAG_WATER  # the only bits a v3 file may carry

# map_file.cpp compute_map_content_hash: util/hash.h FNV-1a 64 with the standard offset basis minus its last digit
# (HB-0201), over the tile_id plane as little-endian u16 bytes, then the attribute plane chained on the running hash.
MAP_HASH_OFFSET_BASIS = 1469598103934665603
FNV1A_64_STANDARD_OFFSET_BASIS = 0xcbf29ce484222325
FNV1A_64_PRIME = 0x00000100000001b3
UINT64_MASK = 0xffffffffffffffff
DEFLATE_LEVEL = 9                           # written once offline; any standard zlib stream inflates in stb


def fnv1a_64(data, basis=FNV1A_64_STANDARD_OFFSET_BASIS):
	value = basis
	prime = FNV1A_64_PRIME
	mask = UINT64_MASK
	for byte in data:
		value = ((value ^ byte) * prime) & mask
	return value


def compute_content_hash(tile_id_raw, attributes_raw):
	"""tile_id_raw is the decoded tile_id section: already the little-endian u16 bytes the C++ hashes."""
	return fnv1a_64(attributes_raw, fnv1a_64(tile_id_raw, MAP_HASH_OFFSET_BASIS))


class hbm_section:
	def __init__(self, index, section_id, flags, offset, stored_size, raw_size, stored):
		self.index = index          # position in the section table
		self.id = section_id
		self.flags = flags
		self.offset = offset
		self.stored_size = stored_size
		self.raw_size = raw_size
		self.stored = stored

	def decode(self):
		if self.flags & SECTION_FLAG_DEFLATE:
			raw = zlib.decompress(self.stored)
		else:
			raw = self.stored
		if len(raw) != self.raw_size:
			raise ValueError("section {} decodes to {} bytes, table says {}".format(self.id, len(raw), self.raw_size))
		return bytes(raw)

	def encode(self, raw):
		"""Stored bytes for new raw content, in this section's own encoding."""
		if self.flags & SECTION_FLAG_DEFLATE:
			return zlib.compress(bytes(raw), DEFLATE_LEVEL)
		return bytes(raw)


class hbm_file:
	def __init__(self, data, description="map", allow_legacy=False):
		self.data = bytes(data)
		self.description = description
		if len(self.data) < HEADER.size:
			raise ValueError("{}: truncated header".format(description))
		magic, version, self.header_flags, raw_name, self.width, self.height, self.content_hash, count = \
			HEADER.unpack_from(self.data, 0)
		if magic != MAP_MAGIC:
			raise ValueError("{}: not an HBM1 map".format(description))
		if version != MAP_FORMAT_VERSION and not (allow_legacy and version == LEGACY_VERSION):
			raise ValueError("{}: unsupported map version {}".format(description, version))
		self.version = version
		if self.width <= 0 or self.height <= 0:
			raise ValueError("{}: invalid dimensions {}x{}".format(description, self.width, self.height))
		self.name = raw_name.split(b"\0", 1)[0].decode("ascii", "replace")
		self.table_end = HEADER.size + count * SECTION.size
		if self.table_end > len(self.data):
			raise ValueError("{}: section table past end of file".format(description))
		self.sections = []
		for index in range(count):
			section_id, flags, offset, stored_size, raw_size = SECTION.unpack_from(self.data,
				HEADER.size + index * SECTION.size)
			if offset < self.table_end or offset + stored_size > len(self.data):
				raise ValueError("{}: section {} lies outside the file body".format(description, section_id))
			self.sections.append(hbm_section(index, section_id, flags, offset, stored_size, raw_size,
				self.data[offset:offset + stored_size]))
		physical = sorted(self.sections, key=lambda s: (s.offset, s.index))
		for before, after in zip(physical, physical[1:]):
			if before.offset + before.stored_size > after.offset:
				raise ValueError("{}: sections {} and {} overlap".format(description, before.id, after.id))
		self.tile_count = self.width * self.height

	@classmethod
	def read(cls, path, allow_legacy=False):
		with open(path, "rb") as handle:
			return cls(handle.read(), os.path.basename(path), allow_legacy)

	def section(self, section_id):
		found = [s for s in self.sections if s.id == section_id]
		if len(found) != 1:
			raise ValueError("{}: {} section(s) with id {}".format(self.description, len(found), section_id))
		return found[0]

	def tile_id_raw(self):
		raw = self.section(SECTION_TILE_ID).decode()
		if len(raw) != self.tile_count * 2:
			raise ValueError("{}: tile_id section wrong size".format(self.description))
		return raw

	def attributes(self):
		raw = self.section(SECTION_ATTRIBUTES).decode()
		if len(raw) != self.tile_count:
			raise ValueError("{}: attributes section wrong size".format(self.description))
		return raw

	def computed_hash(self, attributes=None):
		return compute_content_hash(self.tile_id_raw(), self.attributes() if attributes is None else attributes)

	def rebuild(self, replacements=None, content_hash=None):
		"""The file bytes with {section_id: (stored, raw_size)} swapped in and the hash set; with neither, the input
		bytes exactly. Gaps between sections and bytes after the last one are copied through."""
		replacements = replacements or {}
		physical = sorted(self.sections, key=lambda s: (s.offset, s.index))
		first = physical[0].offset if physical else len(self.data)
		out = bytearray(self.data[:first])
		new_entries = {}
		cursor = first
		for section in physical:
			out += self.data[cursor:section.offset]  # any gap, verbatim
			stored, raw_size = replacements.get(section.id, (section.stored, section.raw_size))
			new_entries[section.index] = (section.id, section.flags, len(out), len(stored), raw_size)
			out += stored
			cursor = section.offset + section.stored_size
		out += self.data[cursor:]
		for index, entry in new_entries.items():
			SECTION.pack_into(out, HEADER.size + index * SECTION.size, *entry)
		if content_hash is not None:
			HASH_FIELD.pack_into(out, HEADER_HASH_OFFSET, content_hash)
		return bytes(out)

	def with_attributes(self, attributes):
		"""The file with a new attribute plane and its recomputed hash; the input bytes when nothing changed."""
		attributes = bytes(attributes)
		if len(attributes) != self.tile_count:
			raise ValueError("{}: new attribute plane is {} bytes, map is {}".format(self.description, len(attributes),
				self.tile_count))
		if attributes == self.attributes():
			return self.data
		section = self.section(SECTION_ATTRIBUTES)
		stored = section.encode(attributes)
		return self.rebuild({SECTION_ATTRIBUTES: (stored, len(attributes))}, self.computed_hash(attributes))


def read_header_name(path):
	"""The internal name in a .map header, from the first bytes only; magic HBM1 and format version 3 are required."""
	with open(path, "rb") as handle:
		head = handle.read(HEADER.size)
	if len(head) < HEADER.size:
		raise ValueError("{}: truncated header".format(path))
	magic, version, _flags, raw_name = HEADER.unpack_from(head, 0)[:4]
	if magic != MAP_MAGIC:
		raise ValueError("{}: not an HBM1 map".format(path))
	if version != MAP_FORMAT_VERSION:
		raise ValueError("{}: unsupported map version {}".format(path, version))
	return raw_name.split(b"\0", 1)[0].decode("ascii", "replace")


def index_maps(maps_dir):
	"""{internal_name: path} over maps_dir, keyed on the header name as shared/game/map_repository.cpp does (file names
	never matter); a duplicate internal name is an error."""
	found = {}
	for file_name in sorted(os.listdir(maps_dir)):
		if not file_name.endswith(".map"):
			continue
		path = os.path.join(maps_dir, file_name)
		name = read_header_name(path)
		if name in found:
			raise ValueError("duplicate internal map name '{}' ({} and {})".format(name, found[name], path))
		found[name] = path
	return found


def write_atomic(path, data):
	"""Temp file beside the target, flushed and fsynced, then renamed over it."""
	temp_path = path + ".tmp"
	with open(temp_path, "wb") as handle:
		handle.write(data)
		handle.flush()
		os.fsync(handle.fileno())
	os.replace(temp_path, path)
