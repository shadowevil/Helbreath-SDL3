"""Convert HBM1 v2 maps to v3 (HB-0757): keep only the blocked and water attribute bits, set version 3, rehash.

The farm (0x02) and no-damage (0x08) bits moved to hb_world.map_tile_flags (world migration 0150 carries the farm
tiles); 0x10 was never a file bit. Dry run by default; --write rewrites each file in place (atomic).

usage: python src/tools/map_footprint_strip/convert_v3.py [--write] [--maps-dir DIR]
"""

import argparse
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import hbm_file  # noqa: E402

DEFAULT_MAPS = os.path.join(HERE, "..", "..", "..", "stage", "shared", "maps")


def convert(entry):
	"""The v3 bytes for a loaded map, and the count of tiles whose bits were cleared."""
	plane = bytearray(entry.attributes())
	cleared = 0
	for index, value in enumerate(plane):
		kept = value & hbm_file.V3_ATTRIBUTE_BITS
		if kept != value:
			plane[index] = kept
			cleared += 1
	data = bytearray(entry.with_attributes(bytes(plane)))
	hbm_file.VERSION_FIELD.pack_into(data, hbm_file.HEADER_VERSION_OFFSET, hbm_file.MAP_FORMAT_VERSION)
	return bytes(data), cleared


def main():
	parser = argparse.ArgumentParser(description="Convert HBM1 v2 maps to v3.")
	parser.add_argument("--write", action="store_true")
	parser.add_argument("--maps-dir", default=DEFAULT_MAPS)
	args = parser.parse_args()
	maps_dir = os.path.abspath(args.maps_dir)
	converted = 0
	for file_name in sorted(os.listdir(maps_dir)):
		if not file_name.endswith(".map"):
			continue
		path = os.path.join(maps_dir, file_name)
		entry = hbm_file.hbm_file.read(path, allow_legacy=True)
		if entry.version == hbm_file.MAP_FORMAT_VERSION:
			print("{}: already v{}".format(file_name, entry.version))
			continue
		data, cleared = convert(entry)
		print("{}: v{} -> v{}, {} tile(s) cleared".format(file_name, entry.version, hbm_file.MAP_FORMAT_VERSION, cleared))
		if args.write:
			hbm_file.write_atomic(path, data)
			check = hbm_file.hbm_file.read(path)
			stray = sum(1 for value in check.attributes() if value & ~hbm_file.V3_ATTRIBUTE_BITS)
			if check.version != hbm_file.MAP_FORMAT_VERSION or stray or check.computed_hash() != check.content_hash:
				raise SystemExit("{}: written file does not verify".format(file_name))
		converted += 1
	print("{} map(s) {}".format(converted, "converted" if args.write else "to convert (dry run)"))
	return 0


if __name__ == "__main__":
	sys.exit(main())
