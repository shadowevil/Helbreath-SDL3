"""Icon export for the item editor page: one packed sheet of every display's inventory icon plus its index.

READS stage/client/data/items.hba only through hba-lib's hbacli on a COPY in build/item_editor (never the
Workbench). The display registry is data/items.json inside the archive (what client/item_catalog.cpp loads);
the icons are cropped verbatim (no resampling) from the inventory atlas sheet under sprites/item_atlases.

Output: working/.claude-working/pm/item_editor/icons.png + icons.json.
"""

import json
import os
import shutil
import subprocess
import sys

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
ITEMS_HBA = os.path.join(REPO, "stage", "client", "data", "items.hba")
CACHE_DIR = os.path.join(REPO, "build", "item_editor")
OUT_DIR = os.path.join(REPO, "working", ".claude-working", "pm", "item_editor")
HBACLI_ENV = "HBACLI"
HBACLI_DEFAULT = os.path.abspath(os.path.join(REPO, "..", "hba-lib", "build", "bin", "x64", "release", "hbacli.exe"))

REGISTRY_ENTRY = "data/items.json"
ATLAS_GROUP = "sprites/item_atlases/"
# the inventory sheet's name: the named layout first, the old numbered slot (index 1) as the fallback
INVENTORY_SHEET_NAMES = ("inventory", "01")
BYTES_PER_PIXEL = 4          # hbacli extracts a spritesheet as raw 8-bit RGBA
SHEET_WIDTH = 512            # packed sheet width; rows grow downward
CELL_GAP = 1                 # transparent pixel between packed icons
# frame keys: the current archive says inventory_frame, older ones pack_frame
PACK_KEYS = ("inventory_frame", "pack_frame")


def run_hbacli(hbacli, *arguments):
	result = subprocess.run([hbacli] + list(arguments), capture_output=True, text=True)
	if result.returncode != 0:
		raise RuntimeError("hbacli {} failed ({}): {}".format(arguments[0], result.returncode,
			(result.stderr or result.stdout).strip()))
	return result.stdout


def frame_of(view, keys):
	if not view:
		return None
	for key in keys:
		value = view.get(key)
		if isinstance(value, int) and value >= 0:
			return value
	return None


def find_inventory_sheet(hbacli, archive):
	listing = json.loads(run_hbacli(hbacli, "list", archive, "--json"))
	entries = listing.get("entries", listing) if isinstance(listing, dict) else listing
	paths = {entry["path"] if isinstance(entry, dict) else entry for entry in entries}
	for name in INVENTORY_SHEET_NAMES:
		if ATLAS_GROUP + name in paths:
			return ATLAS_GROUP + name
	raise RuntimeError("no inventory sheet under {} (tried {})".format(ATLAS_GROUP, ", ".join(INVENTORY_SHEET_NAMES)))


def load_sheet(hbacli, archive, entry):
	from PIL import Image

	meta = json.loads(run_hbacli(hbacli, "inspect", archive, entry, "--json"))["meta"]
	raw_path = os.path.join(CACHE_DIR, "inventory.rgba")
	run_hbacli(hbacli, "extract", archive, entry, raw_path)
	with open(raw_path, "rb") as handle:
		raw = handle.read()
	os.remove(raw_path)
	size = (meta["sheet_w"], meta["sheet_h"])
	if len(raw) != size[0] * size[1] * BYTES_PER_PIXEL:
		raise RuntimeError("{}: {} bytes for a {}x{} RGBA sheet".format(entry, len(raw), *size))
	return Image.frombytes("RGBA", size, raw), meta["frames"]


def load_registry(hbacli, archive):
	path = os.path.join(CACHE_DIR, "items.json")
	run_hbacli(hbacli, "extract", archive, REGISTRY_ENTRY, path)
	with open(path, "r", encoding="utf-8") as handle:
		document = json.load(handle)
	os.remove(path)
	return document["displays"]


def describe(display):
	male, female = display.get("male"), display.get("female")
	gender = "both" if male and female else ("male" if male else "female")
	views = [v for v in (male, female) if v]
	return {
		"display_id": display["display_id"],
		"model": display.get("model") or "",
		"has_ground": any(frame_of(v, ("ground_frame",)) is not None for v in views),
		"has_equip": any(frame_of(v, ("equip_frame",)) is not None for v in views),
		"gender": gender,
		"pack": frame_of(male, PACK_KEYS) if frame_of(male, PACK_KEYS) is not None else frame_of(female, PACK_KEYS),
	}


def pack(records, frames):
	"""Shelf-pack the icons left to right, SHEET_WIDTH wide; sets x, y, w, h on each record with a frame."""
	x = y = shelf = 0
	for record in records:
		frame = frames[record["pack"]]
		w, h = frame["w"], frame["h"]
		if x + w > SHEET_WIDTH:
			x, y, shelf = 0, y + shelf + CELL_GAP, 0
		record.update(x=x, y=y, w=w, h=h)
		x += w + CELL_GAP
		shelf = max(shelf, h)
	return y + shelf


def build():
	"""Read items.hba (via a copy) and return (PIL image, index list, placed count, missing count, sheet entry)."""
	from PIL import Image

	hbacli = os.environ.get(HBACLI_ENV, HBACLI_DEFAULT)
	if not os.path.isfile(hbacli):
		raise RuntimeError("hbacli not found at {} (set {})".format(hbacli, HBACLI_ENV))
	os.makedirs(CACHE_DIR, exist_ok=True)
	archive = os.path.join(CACHE_DIR, "items.hba")
	shutil.copyfile(ITEMS_HBA, archive)

	displays = load_registry(hbacli, archive)
	entry = find_inventory_sheet(hbacli, archive)
	sheet, frames = load_sheet(hbacli, archive, entry)

	records = [describe(d) for d in sorted(displays, key=lambda d: d["display_id"])]
	missing = [r for r in records if r["pack"] is None or r["pack"] >= len(frames)]
	placed = [r for r in records if r not in missing]
	height = pack(placed, frames)
	out = Image.new("RGBA", (SHEET_WIDTH, max(height, 1)), (0, 0, 0, 0))
	for record in placed:
		frame = frames[record["pack"]]
		out.paste(sheet.crop((frame["x"], frame["y"], frame["x"] + frame["w"], frame["y"] + frame["h"])),
			(record["x"], record["y"]))
	for record in missing:
		record.update(x=0, y=0, w=0, h=0)
	index = [{k: r[k] for k in ("display_id", "x", "y", "w", "h", "model", "has_ground", "has_equip", "gender")}
		for r in records]
	return out, index, len(placed), len(missing), entry


def main():
	out, index, placed, missing, entry = build()
	os.makedirs(OUT_DIR, exist_ok=True)
	png_path = os.path.join(OUT_DIR, "icons.png")
	out.save(png_path, optimize=True)
	with open(os.path.join(OUT_DIR, "icons.json"), "w", encoding="utf-8", newline="\n") as handle:
		json.dump(index, handle, separators=(",", ":"))

	print("registry: {} ({} displays); icons from {}".format(REGISTRY_ENTRY, len(index), entry))
	print("icons: {} placed, {} without an inventory frame".format(placed, missing))
	print("sheet: {}x{} -> {} ({:.1f} KB)".format(out.width, out.height, os.path.relpath(png_path, REPO),
		os.path.getsize(png_path) / 1024))
	return 0


if __name__ == "__main__":
	sys.exit(main())
