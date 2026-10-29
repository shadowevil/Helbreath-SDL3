"""Self-test of the key-merging export (light_export.py): python src/tools/light_painter/selftest_export.py

Covers: comments and unrelated entries kept in place, duplicate keys refused, an entry missing a required key
refused, removal of an entry the painter no longer authors, CRLF files, the empty array, idempotence, and the
client-rule parse of the result. Exit code 0 = all pass. Console output is ASCII.
"""

import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import light_export as le  # noqa: E402

failures = []


def check(name, condition, detail=""):
	print(("ok    " if condition else "FAIL  ") + name + ("" if condition else "  " + str(detail)))
	if not condition:
		failures.append(name)


def refused(name, fn, needle):
	try:
		fn()
	except le.export_error as error:
		check(name, needle in str(error), str(error))
		return
	check(name, False, "was not refused")


def light(**extra):
	base = {"x": 11, "y": 12, "ambient_x": 11, "ambient_y": 91, "ambient_x_width": 15.0,
		"ambient_y_height": 7.5, "brightness": 1.0}
	base.update(extra)
	return base


BASE = '''// header comment kept as is
{
	"comment": "Light sources, with // slashes in a string",
	"light_emitters": [
		// the glass lamp post
		{
			"object_id": 583,
			"lights": [
				{"x": 11, "y": 12, "ambient_x": 11, "ambient_y": 91, "ambient_x_width": 15.0, "ambient_y_height": 7.5, "brightness": 1.0}
			]
		}, /* trailing note on 583 */
		{
			"object_id": 480,
			"lights": [
				{"x": 28, "y": 15, "ambient_x": 28, "ambient_y": 169, "ambient_x_width": 15.0, "ambient_y_height": 7.5, "brightness": 1.0}
			]
		}
		// footer comment inside the array
	]
}
'''


def entry_text(text, key_fragment):
	"""The element text holding a key fragment such as '"object_id": 583'."""
	found, _a, _b = le.scan(text)
	for item in found:
		if key_fragment.replace(" ", "") in text[item["start"]:item["end"]].replace(" ", "").replace("\n", "").replace("\t", ""):
			return text[item["start"]:item["end"]]
	return None


def blank_lines(text):
	return [i for i, line in enumerate(text.replace("\r\n", "\n").split("\n")[:-1]) if line.strip() == ""]


def main():
	# --- 1. replace one, add two, keep the rest: comments and the unrelated entry stay in place
	authored = [
		{"object_id": 480, "lights": [light(brightness=1.4), light(x=12, y=36)]},
		{"object_id": 727, "lights": [light(pool_brightness=0.6, pool_rim=False, tint=[255, 176, 105])]},
		{"tile_id": 9476, "lights": [light(depth_row=2)]},
		{"map": "tohlv1", "tile_x": 45, "tile_y": 23, "lights": []},
	]
	merged, report = le.merge(BASE, authored)
	check("replaced, added, kept counted", report["replaced"] == ["object_id:480"] and len(report["added"]) == 3
		and report["kept"] == 1, report)
	check("header comment kept", merged.startswith("// header comment kept as is\n{"))
	check("string with // kept", '"Light sources, with // slashes in a string"' in merged)
	check("comment before 583 kept", "\t\t// the glass lamp post\n\t\t{\n\t\t\t\"object_id\": 583" in merged)
	check("unrelated entry 583 text identical", entry_text(merged, '"object_id":583') == entry_text(BASE, '"object_id":583'))
	check("trailing block comment after 583 kept", "/* trailing note on 583 */" in merged)
	check("footer comment kept", "// footer comment inside the array" in merged)
	parsed = dict(le.client_parse(merged))
	check("result parses by the client's rules, 5 entries", len(parsed) == 5, len(parsed))
	check("480 now has two lights, brightness 1.4", len(parsed[("object_id", 480)]["lights"]) == 2
		and parsed[("object_id", 480)]["lights"][0]["brightness"] == 1.4)
	check("map entry with no lights", parsed[("map", "tohlv1", 45, 23)]["lights"] == [])
	check("no blank lines", blank_lines(merged) == [], blank_lines(merged))
	check("tabs only for indentation", not any(line.startswith(" ") for line in merged.split("\n")))
	check("one line ending", "\r" not in merged)

	# --- 2. idempotent: merging the same set again changes nothing
	again, report2 = le.merge(merged, authored)
	check("second merge is identical", again == merged and not report2["added"])

	# --- 3. removal of an entry the painter exported before
	removed, report3 = le.merge(merged, authored[:2], remove_keys=[("tile_id", 9476), ("map", "tohlv1", 45, 23)])
	keys3 = [k for k, _e in le.client_parse(removed)]
	check("removed keys gone, others kept", ("tile_id", 9476) not in keys3 and ("map", "tohlv1", 45, 23) not in keys3
		and ("object_id", 727) in keys3 and ("object_id", 583) in keys3, keys3)
	check("comments survive a removal", "// footer comment inside the array" in removed and "// the glass lamp post" in removed)
	removed_first, _ = le.merge(BASE, [], remove_keys=[("object_id", 583)])
	check("removing the first entry leaves a valid file", [k for k, _e in le.client_parse(removed_first)] == [("object_id", 480)])
	removed_last, _ = le.merge(BASE, [], remove_keys=[("object_id", 480)])
	check("removing the last entry leaves a valid file", [k for k, _e in le.client_parse(removed_last)] == [("object_id", 583)])
	removed_then_added, _ = le.merge(BASE, [{"object_id": 727, "lights": [light()]}], remove_keys=[("object_id", 480)])
	check("remove the last and append in one pass", [k for k, _e in le.client_parse(removed_then_added)]
		== [("object_id", 583), ("object_id", 727)])

	# --- 4. refusals
	refused("duplicate authored key refused", lambda: le.merge(BASE, [
		{"object_id": 727, "lights": [light()]}, {"object_id": 727, "lights": [light()]}]), "duplicate key")
	dup_base = BASE.replace('"object_id": 480', '"object_id": 583')
	refused("duplicate key already in the base refused", lambda: le.merge(dup_base, []), "duplicate keys")
	no_ambient = light()
	del no_ambient["ambient_x_width"]
	refused("light missing a required key refused", lambda: le.merge(BASE, [{"object_id": 727, "lights": [no_ambient]}]),
		"ambient_x_width")
	refused("entry with no key refused", lambda: le.merge(BASE, [{"lights": [light()]}]), "exactly one of")
	refused("entry with two keys refused", lambda: le.merge(BASE, [{"object_id": 1, "tile_id": 2, "lights": [light()]}]),
		"exactly one of")
	refused("id past uint16 refused", lambda: le.merge(BASE, [{"object_id": 70000, "lights": [light()]}]), "0..65535")
	refused("empty lights on an object refused", lambda: le.merge(BASE, [{"object_id": 9, "lights": []}]), "no lights")
	refused("map entry without tile_x refused", lambda: le.merge(BASE, [{"map": "tohlv1", "tile_y": 3, "lights": []}]), "tile_x")
	refused("non-numeric brightness refused", lambda: le.merge(BASE, [{"object_id": 9, "lights": [light(brightness="hot")]}]),
		"brightness")
	refused("bad tint refused", lambda: le.merge(BASE, [{"object_id": 9, "lights": [light(tint=[1, 2])]}]), "tint")
	refused("a base that is not valid JSON refused", lambda: le.merge(BASE.replace('"brightness": 1.0}', '"brightness": 1.0},}'), []),
		"does not parse")
	refused("a base light missing a key refused (the loader would drop every light)",
		lambda: le.merge(BASE.replace(', "brightness": 1.0}', "}", 1), []), "brightness")

	# --- 5. CRLF base keeps one line ending throughout
	crlf_base = BASE.replace("\n", "\r\n")
	merged_crlf, _ = le.merge(crlf_base, authored)
	check("CRLF base stays CRLF throughout", "\n" not in merged_crlf.replace("\r\n", "") and merged_crlf.count("\r\n") > 10)
	check("CRLF result parses to the same entries", le.client_parse(merged_crlf) == le.client_parse(merged))

	# --- 6. an empty array, and a file with nothing else
	empty = '{\n\t"light_emitters": [\n\t]\n}\n'
	filled, _ = le.merge(empty, [{"object_id": 1, "lights": [light()]}])
	check("append into an empty array", [k for k, _e in le.client_parse(filled)] == [("object_id", 1)])
	check("empty-array result has no blank lines", blank_lines(filled) == [], blank_lines(filled))
	refused("a file with no light_emitters array refused", lambda: le.merge('{"other": []}', []), "light_emitters")

	# --- 7. frames
	framed = [{"object_id": 1038, "lights": [light(frames=[{"frame": 0, "brightness": 0.9}, {"frame": 1, "x": 31}])]}]
	out, _ = le.merge(BASE, framed)
	check("frames survive the round trip", dict(le.client_parse(out))[("object_id", 1038)]["lights"][0]["frames"][1]["x"] == 31)
	refused("a frame listed twice refused", lambda: le.merge(BASE, [{"object_id": 1038, "lights": [
		light(frames=[{"frame": 0}, {"frame": 0}])]}]), "twice")

	# --- 7b. the client loader's rules (light_emitters.cpp): ranges, one key kind, warnings, first-duplicate-wins
	refused("tile_id past uint16 refused", lambda: le.merge(BASE, [{"tile_id": 65536, "lights": [light()]}]), "0..65535")
	refused("negative object_id refused", lambda: le.merge(BASE, [{"object_id": -1, "lights": [light()]}]), "0..65535")
	refused("float id refused (the client wants an integer)", lambda: le.merge(BASE, [{"object_id": 5.0, "lights": [light()]}]), "0..65535")
	refused("map tile_x past 65535 refused", lambda: le.merge(BASE, [{"map": "tohlv1", "tile_x": 70000, "tile_y": 1, "lights": []}]), "0..65535")
	refused("negative tile_y refused", lambda: le.merge(BASE, [{"map": "tohlv1", "tile_x": 1, "tile_y": -2, "lights": []}]), "0..65535")
	refused("map entry with object_id too refused", lambda: le.merge(BASE, [{"map": "tohlv1", "tile_x": 1, "tile_y": 1, "object_id": 3, "lights": []}]), "exactly one of")
	refused("frames[].frame 256 refused", lambda: le.merge(BASE, [{"object_id": 9, "lights": [light(frames=[{"frame": 256}])]}]), "0..255")
	refused("frames[].frame -1 refused", lambda: le.merge(BASE, [{"object_id": 9, "lights": [light(frames=[{"frame": -1}])]}]), "0..255")
	refused("a non-integer depth_row refused", lambda: le.merge(BASE, [{"tile_id": 9, "lights": [light(depth_row=1.5)]}]), "depth_row")
	ok_edge, _ = le.merge(BASE, [{"object_id": 65535, "lights": [light(frames=[{"frame": 255}])]}, {"tile_id": 0, "lights": [light()]},
		{"map": "m", "tile_x": 65535, "tile_y": 0, "lights": []}])
	check("range edges 0 and 65535, frame 255 accepted", len(le.client_parse(ok_edge)) == 5)
	_, warn_report = le.merge(BASE, [{"object_id": 9, "lights": [light(depth_row=3, mystery=1, glow_rows=["0"])]}])
	joined = " | ".join(warn_report["warnings"])
	check("depth_row on an object entry warns", "depth_row applies to tile and map lights only" in joined, joined)
	check("an unknown light key warns", "unknown key 'mystery'" in joined, joined)
	check("glow_rows warns as read-and-ignored", "glow_rows" in joined, joined)
	_, tile_warn = le.merge(BASE, [{"tile_id": 9, "lights": [light(depth_row=3)]}])
	check("depth_row on a tile entry does not warn", not any("depth_row" in w for w in tile_warn["warnings"]), tile_warn["warnings"])
	extra = BASE.replace('"object_id": 480,', '"object_id": 480, "tile_x": 3, "colour": "red",')
	_, entry_warn = le.merge(extra, [])
	check("unknown entry key and stray tile_x warn", any("colour" in w for w in entry_warn["warnings"]) and any("tile_x" in w for w in entry_warn["warnings"]), entry_warn["warnings"])
	_, doc_warn = le.merge(BASE.replace('"comment":', '"surprise": 1, "comment":'), [])
	check("an unknown document key warns", any("document" in w for w in doc_warn["warnings"]), doc_warn["warnings"])
	dup_entries, dup_warnings = le.client_parse_full(dup_base)
	check("client parse reports a duplicate as 'first is kept'", any("keeps the first" in w for w in dup_warnings), dup_warnings)
	refused("export still refuses to write over a duplicate-key base", lambda: le.merge(dup_base, []), "duplicate keys")

	# --- 7c. reverting an edited BASE key must restore the base's entry, never delete it
	base_keys = [k for k, _e in le.client_parse(BASE)]
	edited_keys = [le.entry_key(e) for e in authored[:1]]
	export1, _ = le.merge(BASE, authored[:1], le.keys_to_remove([], edited_keys, base_keys))
	check("export of an edited base key replaces it", entry_text(export1, '"object_id":480') != entry_text(BASE, '"object_id":480'))
	removals = le.keys_to_remove(edited_keys, [], base_keys)
	check("a base key is never listed for removal", removals == [], removals)
	export2, _ = le.merge(BASE, [], removals)
	check("revert then export brings the base entry back byte-identical", export2 == BASE)
	check("a non-base key exported before is still removed", le.keys_to_remove([("object_id", 727)], [], base_keys) == [("object_id", 727)])
	commented = BASE.replace('"object_id": 480,', '"object_id": 480, "comment": "keep me",')
	export3, _ = le.merge(commented, [{"object_id": 480, "lights": [light(brightness=2.0)]}])
	check("an entry-level comment survives a replace", dict(le.client_parse(export3))[("object_id", 480)].get("comment") == "keep me")

	# --- 8. the shipped file, when hbacli and tiles.hba are at hand (read-only)
	try:
		import light_data
		text = light_data.read_archive_text("data/light_emitters.json")
	except Exception as error:  # noqa: BLE001 - the archive is optional for this test
		text = None
		print("skip  shipped file: {}".format(type(error).__name__))
	if text:
		out, rep = le.merge(text, [{"object_id": 727, "lights": [light()]}])
		check("the shipped file merges and keeps 583 and 480 byte-identical",
			entry_text(out, '"object_id":583') == entry_text(text, '"object_id":583')
			and entry_text(out, '"object_id":480') == entry_text(text, '"object_id":480'))
	print("{} failure(s)".format(len(failures)))
	return 1 if failures else 0


if __name__ == "__main__":
	sys.exit(main())
