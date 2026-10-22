"""Merge the painter's work into a water tile table (data/water_tiles.json) for general.hba.

    python src/tools/water_painter/export.py --table <water_tiles.json in> --out <water_tiles.json out>

- every painted tile goes on "painted" and comes off "full" and "masked" (the client ignores a painting of a
  listed tile, so the list must give way);
- a painted tile's optional layers are written as "shore" (water / shore / solid: foam only on shore) and
  "front" (in front of the water: no foam on it, the water carries on behind it);
- a no_foam designation of true adds the tile to "no_foam", false takes it off;
- collision designations are not part of the water table and are only counted here.
The table's whole-line // comments are kept; lists are written sorted, one line each.
"""

import argparse
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import painter_data as pd  # noqa: E402 - the sibling module, found through the path above

LIST_KEYS = ("full", "masked", "no_foam")


def main():
	parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
	parser.add_argument("--table", required=True)
	parser.add_argument("--out", required=True)
	args = parser.parse_args()
	with open(args.table, encoding="utf-8") as handle:
		text = handle.read()
	comments = [l for l in text.splitlines() if l.lstrip().startswith("//")]  # the header comments; kept on top
	table = pd.read_jsonc(text)
	unknown = sorted(set(table) - set(LIST_KEYS) - {"painted"})
	if unknown:
		raise SystemExit("unknown keys in the table, not exported: %s" % unknown)
	with open(pd.PAINTED_PATH, encoding="utf-8") as handle:
		work = json.load(handle)

	painted = {int(e["id"]): e["rows"] for e in work.get("painted", [])}
	layers = {key: {int(e["id"]): e[key] for e in work.get("painted", []) if e.get(key) is not None} for key in pd.LAYER_KEYS}
	for rows in list(painted.values()) + [r for layer in layers.values() for r in layer.values()]:
		pd.rows_to_mask(rows)  # refuse to export a corrupt painting
	lists = {key: set(table.get(key, [])) for key in LIST_KEYS}
	moved = {key: sorted(lists[key] & set(painted)) for key in ("full", "masked")}
	lists["full"] -= set(painted)
	lists["masked"] -= set(painted)
	for entry in work.get("no_foam", []):
		if entry["value"]:
			lists["no_foam"].add(int(entry["id"]))
		else:
			lists["no_foam"].discard(int(entry["id"]))

	lines = comments + ["{"]
	for key in LIST_KEYS:
		lines.append('\t"%s": [%s],' % (key, ", ".join(str(t) for t in sorted(lists[key]))))
	def hex_list(rows):
		return ", ".join('"%s"' % r.lower() for r in rows)
	# a layer only where the user painted one: no shore = every non-water pixel is shore, no front = none
	entries = ['\t\t{"id": %d, "rows": [%s]%s}' % (t, hex_list(painted[t]),
		"".join(', "%s": [%s]' % (key, hex_list(layers[key][t])) for key in pd.LAYER_KEYS if t in layers[key]))
		for t in sorted(painted)]
	if entries:
		# one list item per entry, so the CRLF join below covers every line
		lines.append('\t"painted": [')
		lines.extend(e + ("," if i + 1 < len(entries) else "") for i, e in enumerate(entries))
		lines.append("\t]")
	else:
		lines.append('\t"painted": []')
	lines.append("}")
	out_text = "\r\n".join(lines) + "\r\n"
	pd.read_jsonc(out_text)  # the result must parse
	with open(args.out, "w", encoding="utf-8", newline="") as handle:
		handle.write(out_text)
	print("full %d, masked %d, no_foam %d, painted %d" % (len(lists["full"]), len(lists["masked"]),
		len(lists["no_foam"]), len(painted)))
	print("moved to painted: from full %s, from masked %s" % (moved["full"], moved["masked"]))
	print("collision designations (not in the water table): %d" % len(work.get("collision", [])))


if __name__ == "__main__":
	main()
