"""Self-test of the HBM1 writer (map_footprint_strip.py --self-test). Reads maps, writes nothing.

- FNV-1a 64 against the published test vectors.
- Every map's recomputed content_hash equals its header (baked by the C++ converter, refused at boot on mismatch).
- Every map rebuilds byte-identical when nothing is replaced, and with_attributes(unchanged) is the input.
- A one-tile edit changes only that attribute byte, the hash, the attributes' stored bytes and size, and the offsets
  after it; reverting it restores the planes and the original hash.
- A synthetic map (uncompressed attributes, a gap, an unknown section, trailing bytes) keeps every other byte.
- The sealed-region exclusion: a wall between two regions stays blocked, a wall with ground on one side opens,
  a footprint tile never counts as walkable, and a re-run keeps the same tiles (stable).
"""

import os
import struct
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import hbm_file  # noqa: E402
import map_footprint_strip  # noqa: E402

FNV_EMPTY = 0xcbf29ce484222325      # FNV-1a 64 of "" (the standard basis)
FNV_A = 0xaf63dc4c8601ec8c          # FNV-1a 64 of "a"
FNV_FOOBAR = 0x85944171f73967e8     # FNV-1a 64 of "foobar"
SYNTHETIC_WIDTH = 5
SYNTHETIC_HEIGHT = 3
SYNTHETIC_UNKNOWN_ID = 9
SYNTHETIC_GAP = b"\xaa\xbb"
SYNTHETIC_TRAILER = b"TRAILER"
GRID_WIDTH = 5
GRID_HEIGHT = 3
WALL_X = 2


class grid_map:
	"""The slice of loaded_map the region code reads."""

	def __init__(self, blocked_columns):
		self.width = GRID_WIDTH
		self.height = GRID_HEIGHT
		self.attributes = bytearray(hbm_file.FLAG_BLOCKED if x in blocked_columns else 0
			for y in range(GRID_HEIGHT) for x in range(GRID_WIDTH))

	def in_bounds(self, x, y):
		return 0 <= x < self.width and 0 <= y < self.height


class checks:
	def __init__(self):
		self.failures = 0
		self.passes = 0

	def expect(self, condition, what):
		if condition:
			self.passes += 1
		else:
			self.failures += 1
			print("FAIL: {}".format(what), flush=True)


def table(parsed):
	return [(s.id, s.flags, s.offset, s.stored_size, s.raw_size) for s in parsed.sections]


def check_edit(result, parsed):
	"""Flip blocked on the first tile, compare the result byte-for-byte against the input, then revert."""
	attributes = bytearray(parsed.attributes())
	attributes[0] ^= hbm_file.FLAG_BLOCKED
	edited = hbm_file.hbm_file(parsed.with_attributes(attributes), parsed.description + " (edited)")
	label = parsed.description
	result.expect(edited.attributes() == bytes(attributes), "{}: edited plane reads back".format(label))
	result.expect(edited.computed_hash() == edited.content_hash, "{}: edited hash verifies".format(label))
	result.expect(edited.content_hash != parsed.content_hash, "{}: edited hash moved".format(label))
	result.expect(edited.tile_id_raw() == parsed.tile_id_raw(), "{}: tile plane unchanged".format(label))
	hash_end = hbm_file.HEADER_HASH_OFFSET + hbm_file.HASH_FIELD.size
	result.expect(parsed.data[:hbm_file.HEADER_HASH_OFFSET] == edited.data[:hbm_file.HEADER_HASH_OFFSET] and
		parsed.data[hash_end:hbm_file.HEADER.size] == edited.data[hash_end:hbm_file.HEADER.size],
		"{}: header identical bar the hash".format(label))
	attributes_section = parsed.section(hbm_file.SECTION_ATTRIBUTES)
	for old, new in zip(parsed.sections, edited.sections):
		result.expect((old.id, old.flags) == (new.id, new.flags), "{}: section order and flags kept".format(label))
		if old.id != hbm_file.SECTION_ATTRIBUTES:
			result.expect(old.stored == new.stored, "{}: section {} stored bytes identical".format(label, old.id))
			if old.offset < attributes_section.offset:
				result.expect(old.offset == new.offset, "{}: section {} offset kept".format(label, old.id))
			else:
				shift = new.offset - old.offset
				result.expect(shift == len(edited.section(hbm_file.SECTION_ATTRIBUTES).stored) -
					attributes_section.stored_size, "{}: section {} shifted by the size delta".format(label, old.id))
	reverted = hbm_file.hbm_file(edited.with_attributes(parsed.attributes()), label + " (reverted)")
	result.expect(reverted.attributes() == parsed.attributes(), "{}: revert restores the plane".format(label))
	result.expect(reverted.content_hash == parsed.content_hash, "{}: revert restores the hash".format(label))


def synthetic_map():
	tile_count = SYNTHETIC_WIDTH * SYNTHETIC_HEIGHT
	tile_raw = b"".join(struct.pack("<H", i + 1) for i in range(tile_count))
	tile_stored = zlib.compress(tile_raw)
	attributes = bytes([hbm_file.FLAG_BLOCKED if i % 2 else 0 for i in range(tile_count)])
	unknown = b"opaque-unknown-section"
	header_end = hbm_file.HEADER.size + 3 * hbm_file.SECTION.size
	tile_offset = header_end
	attributes_offset = tile_offset + len(tile_stored) + len(SYNTHETIC_GAP)
	unknown_offset = attributes_offset + len(attributes)
	data = bytearray(hbm_file.HEADER.pack(hbm_file.MAP_MAGIC, hbm_file.MAP_FORMAT_VERSION, 0, b"synthetic",
		SYNTHETIC_WIDTH, SYNTHETIC_HEIGHT, hbm_file.compute_content_hash(tile_raw, attributes), 3))
	data += hbm_file.SECTION.pack(hbm_file.SECTION_TILE_ID, hbm_file.SECTION_FLAG_DEFLATE, tile_offset,
		len(tile_stored), len(tile_raw))
	data += hbm_file.SECTION.pack(SYNTHETIC_UNKNOWN_ID, 0, unknown_offset, len(unknown), len(unknown))
	data += hbm_file.SECTION.pack(hbm_file.SECTION_ATTRIBUTES, 0, attributes_offset, len(attributes), len(attributes))
	data += tile_stored + SYNTHETIC_GAP + attributes + unknown + SYNTHETIC_TRAILER
	return bytes(data)


def check_synthetic(result):
	parsed = hbm_file.hbm_file(synthetic_map(), "synthetic")
	result.expect(parsed.rebuild() == parsed.data, "synthetic: rebuild is byte-identical")
	result.expect(parsed.computed_hash() == parsed.content_hash, "synthetic: hash verifies")
	attributes = bytearray(parsed.attributes())
	attributes[1] &= ~hbm_file.FLAG_BLOCKED & 0xff
	edited_data = parsed.with_attributes(attributes)
	result.expect(len(edited_data) == len(parsed.data), "synthetic: uncompressed edit keeps the size")
	differing = [i for i in range(len(edited_data)) if edited_data[i] != parsed.data[i]]
	hash_range = range(hbm_file.HEADER_HASH_OFFSET, hbm_file.HEADER_HASH_OFFSET + hbm_file.HASH_FIELD.size)
	attribute_byte = parsed.section(hbm_file.SECTION_ATTRIBUTES).offset + 1
	result.expect(all(i in hash_range or i == attribute_byte for i in differing),
		"synthetic: only the hash and the one attribute byte differ")
	edited = hbm_file.hbm_file(edited_data, "synthetic (edited)")
	result.expect(edited.computed_hash() == edited.content_hash, "synthetic: edited hash verifies")
	result.expect(edited_data.endswith(SYNTHETIC_TRAILER), "synthetic: trailing bytes kept")


def check_regions(result):
	wall = [(WALL_X, y) for y in range(GRID_HEIGHT)]
	split = grid_map({WALL_X})
	kept, _ = map_footprint_strip.keep_regions_apart(split, set(), wall)
	result.expect(len(kept) == GRID_HEIGHT, "regions: a wall between two regions stays blocked")
	one_sided = grid_map({WALL_X, WALL_X + 1, WALL_X + 2})
	kept, _ = map_footprint_strip.keep_regions_apart(one_sided, set(), wall)
	result.expect(not kept, "regions: a wall with ground on one side opens")
	# the right column is a footprint (object_blocked): it is not ground, so the wall joins nothing
	kept, _ = map_footprint_strip.keep_regions_apart(grid_map({WALL_X}), {(x, y) for x in range(WALL_X + 1,
		GRID_WIDTH) for y in range(GRID_HEIGHT)}, wall)
	result.expect(not kept, "regions: footprint tiles are not walkable ground")
	# open the middle wall tile only on a map whose wall is already open elsewhere: nothing new to keep apart
	partly_open = grid_map({WALL_X})
	partly_open.attributes[WALL_X] = 0
	kept, _ = map_footprint_strip.keep_regions_apart(partly_open, set(), wall[1:])
	result.expect(not kept, "regions: tiles inside one region (already joined today) open")
	# stability: a re-run over the kept wall keeps all of it again
	kept, _ = map_footprint_strip.keep_regions_apart(split, set(), list(map_footprint_strip.keep_regions_apart(
		split, set(), wall)[0]))
	result.expect(len(kept) == GRID_HEIGHT, "regions: a re-run keeps the same tiles")


def run(maps_dir):
	result = checks()
	result.expect(hbm_file.fnv1a_64(b"") == FNV_EMPTY, "fnv1a_64('')")
	result.expect(hbm_file.fnv1a_64(b"a") == FNV_A, "fnv1a_64('a')")
	result.expect(hbm_file.fnv1a_64(b"foobar") == FNV_FOOBAR, "fnv1a_64('foobar')")
	check_synthetic(result)
	check_regions(result)

	names = sorted(n for n in os.listdir(maps_dir) if n.endswith(".map"))
	for index, name in enumerate(names):
		parsed = hbm_file.hbm_file.read(os.path.join(maps_dir, name))
		result.expect(parsed.computed_hash() == parsed.content_hash,
			"{}: recomputed hash {:016x} matches header {:016x}".format(name, parsed.computed_hash(),
			parsed.content_hash))
		result.expect(parsed.rebuild() == parsed.data, "{}: unmodified rebuild is byte-identical".format(name))
		result.expect(parsed.with_attributes(parsed.attributes()) is parsed.data,
			"{}: an unchanged plane returns the input bytes".format(name))
		if index == 0:
			check_edit(result, parsed)
	print("self-test: {} map(s), {} check(s) passed, {} failed".format(len(names), result.passes, result.failures),
		flush=True)
	return result.failures == 0


if __name__ == "__main__":
	sys.exit(0 if run(sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "..", "..", "..", "stage", "shared",
		"maps")) else 1)
