"""Bake an NPC recipe into creature-format sheets.

  python bake.py <recipe.json> [--out DIR] [--refresh-db]

Writes, per creature action (stand, walk, attack, hit, dying; entity pak sheets 00..04):
  NN_<action>.png          one RGBA sheet, direction-major (a row per direction)
  NN_<action>.frames.json  the frame table in the HBA Workbench's import_frames_json shape
plus doll.png (the Character-window paper doll, for portraits), <name>.recipe.json (the validated recipe), bake_report.json and README.txt (the import steps).
A derived bake reports its cost (project rule): time, archive reads, frames and bytes, printed and saved.
"""

import argparse
import json
import os
import time

import numpy as np
from PIL import Image

import archive_store
import catalog as catalog_module
import compositor as compositor_module
import npc_config as cfg
import recipe as recipe_module

README_TEXT = """Importing '{name}' into entities.hba (HBA Workbench MCP, one archive open at a time)

1. Backup first: python src/tools/scripts/backup.py save --label npc_{name} --files stage/client/data/entities.hba
2. open_archive stage/client/data/entities.hba
3. For each creature action N = 00 stand, 01 walk, 02 attack, 03 hit, 04 dying (files NN_<action>.png here):
     add_file      entryPath=sprites/entities/{name}/NN   sourceFilePath=<this dir>/NN_<action>.png
     select_entry  sprites/entities/{name}/NN
     import_frames_json  path=sprites/entities/{name}/NN  sourceFilePath=<this dir>/NN_<action>.frames.json
   (add_file decodes the PNG to RGBA; the frames json carries x, y, w, h, pivotX, pivotY per frame, list index =
   direction * frames_per_direction + step, the creature sheet layout.)
4. Register the new entity in data/entity_registry.json (set_entry_text) with the next free display_id.
5. save_archive archive=entities.hba, then reload_archive and read a frame count back from disk.
6. Frame counts per direction: {counts}. A creature's timing takes its frame count from the art (frames / 8).
"""



def workbench_frame(frame):
	"""The Workbench's import_frames_json reads camelCase pivots; snake_case pivots silently import as 0."""
	return {"x": frame["x"], "y": frame["y"], "w": frame["w"], "h": frame["h"],
		"pivotX": frame["pivot_x"], "pivotY": frame["pivot_y"]}

def build_context(refresh_db=False):
	store = archive_store.archive_store()
	catalog = catalog_module.catalog(store, refresh_db)
	return store, catalog, compositor_module.compositor(store, catalog)


def save_png(sheet, path):
	Image.fromarray(np.ascontiguousarray(sheet), "RGBA").save(path, "PNG", optimize=True)


def bake(recipe, out_dir, comp, store):
	os.makedirs(out_dir, exist_ok=True)
	started = time.perf_counter()
	reads_before = store.extracted_sheets, store.extracted_bytes
	report = {"name": recipe["name"], "actions": [], "pixels_composited": 0}
	counts = []
	for number, creature_action in enumerate(cfg.CREATURE_ACTIONS):
		sheet, frames, info = comp.render_action(recipe, creature_action)
		stem = "{:02d}_{}".format(number, creature_action)
		png_path = os.path.join(out_dir, stem + ".png")
		save_png(sheet, png_path)
		with open(os.path.join(out_dir, stem + ".frames.json"), "w", encoding="utf-8", newline="\n") as handle:
			json.dump([workbench_frame(f) for f in frames], handle, indent="\t")
		info["png_bytes"] = os.path.getsize(png_path)
		report["actions"].append(info)
		report["pixels_composited"] += sum(f["w"] * f["h"] for f in frames)
		counts.append("{} {}".format(creature_action, info["frames_per_direction"]))
	doll_started = time.perf_counter()
	doll, pivot_x, pivot_y, doll_info = comp.compose_doll(recipe)
	doll_path = os.path.join(out_dir, "doll.png")
	save_png(doll, doll_path)
	doll_info.update(png_bytes=os.path.getsize(doll_path), seconds=round(time.perf_counter() - doll_started, 3))
	report["doll"] = doll_info
	with open(os.path.join(out_dir, recipe["name"] + ".recipe.json"), "w", encoding="utf-8", newline="\n") as handle:
		json.dump(recipe, handle, indent="\t")
	with open(os.path.join(out_dir, "README.txt"), "w", encoding="utf-8", newline="\n") as handle:
		handle.write(README_TEXT.format(name=recipe["name"], counts=", ".join(counts)))
	report["notes"] = sorted(comp.notes)
	report["cost"] = {"seconds": round(time.perf_counter() - started, 2),
		"archive_sheets_read": store.extracted_sheets - reads_before[0],
		"archive_bytes_read": store.extracted_bytes - reads_before[1],
		"frames_out": sum(a["frame_count"] for a in report["actions"]),
		"png_bytes_out": sum(a["png_bytes"] for a in report["actions"]) + doll_info["png_bytes"],
		"doll_seconds": doll_info["seconds"]}
	with open(os.path.join(out_dir, "bake_report.json"), "w", encoding="utf-8", newline="\n") as handle:
		json.dump(report, handle, indent="\t")
	return report


def main():
	parser = argparse.ArgumentParser(description="Bake an NPC recipe into creature-format sheets.")
	parser.add_argument("recipe")
	parser.add_argument("--out", help="output directory (default working/npc_builds/<name>)")
	parser.add_argument("--refresh-db", action="store_true", help="re-read items and palette from hb_world")
	args = parser.parse_args()

	store, catalog, comp = build_context(args.refresh_db)
	recipe = recipe_module.load_recipe(args.recipe, catalog)
	out_dir = os.path.abspath(args.out or os.path.join(cfg.OUTPUT_ROOT, recipe["name"]))
	report = bake(recipe, out_dir, comp, store)
	for action in report["actions"]:
		cfg.log_line("{:7s} <- {:14s} {} frames/dir, {} frames, sheet {}x{}, {:.1f} KB".format(
			action["creature_action"], action["player_action"], action["frames_per_direction"],
			action["frame_count"], action["sheet_w"], action["sheet_h"], action["png_bytes"] / 1024.0))
	for note in report["notes"]:
		cfg.log_line("note: " + note)
	cfg.log_line("doll.png {}x{}, {:.1f} KB".format(report["doll"]["width"], report["doll"]["height"],
		report["doll"]["png_bytes"] / 1024.0))
	cost = report["cost"]
	cfg.log_line("bake cost: {} s, {} archive sheets ({:.1f} MB) read, {} frames, {:.1f} KB of PNG -> {}".format(
		cost["seconds"], cost["archive_sheets_read"], cost["archive_bytes_read"] / 1048576.0, cost["frames_out"],
		cost["png_bytes_out"] / 1024.0, out_dir))


if __name__ == "__main__":
	main()
