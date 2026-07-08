#!/usr/bin/env python3
# Collapse the per-item visual list into the deduped item DISPLAY map (the display_id system).
#
# Input  : a per-item views JSON  {"items": [ {id, name, model, color, equip_pos, gender,
#          ground_frame, pack_frame, equip_frame_male, equip_frame_female}, ... ] }  -- the raw the
#          generator (generate_item_recipes.ps1) produces, one row per original item id.
# Output : the display catalog  {"displays": [ {display_id, model, male, female}, ... ]}  -- purely the
#          renderable visuals. The client draws whatever display_id the SERVER hands it at runtime; the
#          item -> display_id link belongs to the (future) server item table, not here, and is anyway
#          re-derivable from the raw sidecar, so no item_to_display map is emitted.
#
# Dedup rule (settled with the user):
#  - The on-character `model` (the pak name) is the visual key; name/color/equip_pos are dropped.
#  - Real gendered armor (gender 1=male / 2=female -- these always carry a model) MERGES its M and F rows
#    into ONE gender-aware display: a `male` view + a `female` view, each {ground_frame, pack_frame,
#    equip_frame}. A gender-locked piece (skirt, tunic) keeps only its one side; the other view is null.
#  - Everything else -- unisex weapons (gender 0, both equip frames), passive equips and consumables
#    (null model, just a bag icon), and the gender-30 "Ware" gems -- dedups by its full visual; both
#    views share the one ground/pack icon and differ only by the weapon's per-sex equip frame.
#  - So same-look color/name variants collapse, but genuinely distinct looks under one model name (e.g.
#    GreatSword vs XelimaBlade) stay separate display_ids. `item_to_display` preserves every item id.
#
# Usage: py dedup_item_displays.py <in_views.json> <out_items.json>

import json
import sys
from collections import defaultdict

GENDER_MALE = 1
GENDER_FEMALE = 2


def view(triple):
	if triple is None:
		return None
	return {"ground_frame": triple[0], "pack_frame": triple[1], "equip_frame": triple[2]}


def main(in_path, out_path):
	data = json.load(open(in_path, encoding="utf-8-sig"))
	items = data["items"]

	# Pre-collect the distinct (ground, pack, equip) view of each gendered model, per sex. Real armor
	# resolves to exactly one male + one female view once color/name variants are folded away.
	gendered = defaultdict(lambda: {"m": set(), "f": set()})
	for it in items:
		if it["gender"] in (GENDER_MALE, GENDER_FEMALE):
			side = "m" if it["gender"] == GENDER_MALE else "f"
			equip = it["equip_frame_male"] if it["gender"] == GENDER_MALE else it["equip_frame_female"]
			gendered[it["model"]][side].add((it["ground_frame"], it["pack_frame"], equip))
	for model, sides in gendered.items():
		if len(sides["m"]) > 1 or len(sides["f"]) > 1:
			print(f"WARNING: gendered model {model!r} has {len(sides['m'])} male / {len(sides['f'])} "
			      f"female distinct views; taking the lowest. (data drift?)", file=sys.stderr)

	displays = []
	key_to_id = {}

	def display_id_for(key, build):
		if key not in key_to_id:
			key_to_id[key] = len(displays) + 1
			entry = {"display_id": key_to_id[key]}
			entry.update(build())
			displays.append(entry)
		return key_to_id[key]

	# Assign ids in original item-id order so regeneration is deterministic.
	for it in sorted(items, key=lambda x: x["id"]):
		if it["gender"] in (GENDER_MALE, GENDER_FEMALE):
			model = it["model"]

			def build(model=model):
				sides = gendered[model]
				male = view(sorted(sides["m"])[0]) if sides["m"] else None
				female = view(sorted(sides["f"])[0]) if sides["f"] else None
				return {"model": model, "male": male, "female": female}

			display_id_for(("G", model), build)
		else:
			key = ("U", it["model"], it["ground_frame"], it["pack_frame"],
			       it["equip_frame_male"], it["equip_frame_female"])

			def build(it=it):
				shared = {"ground_frame": it["ground_frame"], "pack_frame": it["pack_frame"]}
				return {
					"model": it["model"],
					"male": {**shared, "equip_frame": it["equip_frame_male"]},
					"female": {**shared, "equip_frame": it["equip_frame_female"]},
				}

			display_id_for(key, build)

	out = {
		"notes": ("item DISPLAY catalog (the display_id system). one entry per distinct look. `model` names "
		          "the on-character pak (null = no paper-doll, just a bag icon). each entry carries a `male` "
		          "and `female` view {ground_frame, pack_frame, equip_frame}; gendered armor merges its M/F "
		          "items into one gender-aware entry (gender-locked pieces have one view null). ground/pack "
		          "index item_atlases.pak sprites 0/1; equip_frame indexes sprite 2. The server hands the "
		          "client a display_id at runtime; the item->display link lives in the server item table, not "
		          "here. Built by dedup_item_displays.py from the per-item views the generator emits."),
		"displays": displays,
	}
	with open(out_path, "w", encoding="utf-8", newline="\n") as handle:
		json.dump(out, handle, indent=2)
		handle.write("\n")
	print(f"{len(items)} items -> {len(displays)} displays "
	      f"({sum(1 for d in displays if d['model'] is not None)} model, "
	      f"{sum(1 for d in displays if d['model'] is None)} icon-only) -> {out_path}")


if __name__ == "__main__":
	if len(sys.argv) != 3:
		print("usage: dedup_item_displays.py <in_views.json> <out_items.json>", file=sys.stderr)
		sys.exit(2)
	main(sys.argv[1], sys.argv[2])
