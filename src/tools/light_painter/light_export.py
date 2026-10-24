"""Key-merging export of light_emitters.json (HB-0720, plan sect. 4).

The client reads this file with nlohmann::json::parse(..., ignore_comments = true) and then a loader (light_emitters.cpp).
This module does the same in Python (client_parse), and merges the painter's authored entries into the file's TEXT:

  - only entries the painter authored are replaced (by key), or appended; entries it exported before and no longer
    authors are removed; every other entry keeps its text, and the comments between entries stay where they are
  - a duplicate key (in the authored set or already in the base) is refused: the loader's emplace would silently
    keep the first one
  - an entry that lacks a required key, or has none of the three keys, is refused
  - the merged text is parsed with the client's rules before anything is written, and every untouched entry must
    parse to exactly what it did before

An entry is keyed one of three ways: ("object_id", n), ("tile_id", n) or ("map", name, tile_x, tile_y).
Pure Python (no third-party modules) so the self-test runs anywhere.
"""

import json

REQUIRED_LIGHT_KEYS = ("x", "y", "ambient_x", "ambient_y", "ambient_x_width", "ambient_y_height", "brightness")
INT_LIGHT_KEYS = ("x", "y", "ambient_x", "ambient_y")      # the loader reads these with get<int>
ENTRY_KEY_NAMES = ("object_id", "tile_id", "map")
MAX_ID = 65535                                              # object and tile ids are uint16 in the client
MAX_TILE_COORDINATE = 65535                                 # light_emitters.cpp tile_coordinate_max
MAX_FRAME_OVERRIDE = 255                                    # light_emitters.h frame_override_max
# The keys the client knows at each level (light_emitters.cpp:24-34); others are warned about and ignored.
DOCUMENT_KEYS = ("light_emitters", "comment")
ENTRY_KEYS = ("object_id", "tile_id", "map", "tile_x", "tile_y", "lights", "comment")
OPTIONAL_LIGHT_KEYS = ("tint", "flicker", "cone_degrees", "cone_facing_degrees", "cone_softness", "halo_radius", "halo_tint",
	"flicker_sway_degrees", "flicker_seconds", "frames", "casts_shadows", "hidden_by_sprites", "depth_row",
	"pool_brightness", "pool_rim", "glow_rows", "comment")
# The order a light's keys are written in; keys outside the list follow in their own order.
LIGHT_KEY_ORDER = ("x", "y", "ambient_x", "ambient_y", "ambient_x_width", "ambient_y_height", "brightness",
	"pool_brightness", "pool_rim", "tint", "flicker", "flicker_sway_degrees", "flicker_seconds",
	"cone_degrees", "cone_facing_degrees", "cone_softness", "halo_radius", "halo_tint",
	"casts_shadows", "hidden_by_sprites", "depth_row", "frames")
ENTRY_KEY_ORDER = ("object_id", "tile_id", "map", "tile_x", "tile_y", "lights")
DEFAULT_ENTRY_INDENT = "\t\t"


class export_error(Exception):
	"""The export is refused; the message names the entry and the rule."""


# ---------------------------------------------------------------------------------------------------------
# the client's reading rules
# ---------------------------------------------------------------------------------------------------------

def strip_comments(text):
	"""The text with // and /* */ comments removed (strings kept), as nlohmann's ignore_comments reads it."""
	out = []
	i, n = 0, len(text)
	while i < n:
		c = text[i]
		if c == '"':
			start = i
			i += 1
			while i < n and text[i] != '"':
				i += 2 if text[i] == "\\" else 1
			i += 1
			out.append(text[start:i])
		elif c == "/" and i + 1 < n and text[i + 1] == "/":
			while i < n and text[i] not in "\r\n":
				i += 1
		elif c == "/" and i + 1 < n and text[i + 1] == "*":
			end = text.find("*/", i + 2)
			i = n if end < 0 else end + 2
			out.append(" ")
		else:
			out.append(c)
			i += 1
	return "".join(out)


def is_int(value):
	return isinstance(value, int) and not isinstance(value, bool)


def is_number(value):
	return isinstance(value, (int, float)) and not isinstance(value, bool)


def entry_key(entry, where="entry"):
	"""The merge key of a parsed entry, or export_error. Mirrors the client: tile_id wins over object_id, and a
	`map` entry needs tile_x and tile_y."""
	if not isinstance(entry, dict):
		raise export_error("{}: not an object".format(where))
	present = [k for k in ENTRY_KEY_NAMES if k in entry]
	if len(present) != 1:
		raise export_error("{}: needs exactly one of object_id, tile_id, map (has {})".format(where, present or "none"))
	name = present[0]
	if name == "map":
		if not isinstance(entry["map"], str) or not entry["map"]:
			raise export_error("{}: map must be a map name".format(where))
		for coordinate in ("tile_x", "tile_y"):
			if not is_int(entry.get(coordinate)) or not 0 <= entry[coordinate] <= MAX_TILE_COORDINATE:
				raise export_error("{}: a map entry needs integer tile_x and tile_y in 0..{}".format(where, MAX_TILE_COORDINATE))
		return ("map", entry["map"], entry["tile_x"], entry["tile_y"])
	value = entry[name]
	if not is_int(value) or not 0 <= value <= MAX_ID:
		raise export_error("{}: {} must be an integer 0..{} (got {!r})".format(where, name, MAX_ID, value))
	return (name, value)


def key_text(key):
	return ":".join(str(k) for k in key)


def check_light(light, where, warnings=None, takes_depth_row=True, frame_item=False):
	"""Refuse what the client would skip the light for; append to `warnings` what it only warns about."""
	if not isinstance(light, dict):
		raise export_error("{}: a light must be an object".format(where))
	for name in REQUIRED_LIGHT_KEYS:
		if name not in light:
			raise export_error("{}: light is missing required key '{}'".format(where, name))
		if not is_number(light[name]):
			raise export_error("{}: '{}' must be a number (got {!r})".format(where, name, light[name]))
	for name in ("tint", "halo_tint"):
		value = light.get(name)
		if value is not None and not (isinstance(value, list) and len(value) == 3
				and all(is_int(c) and 0 <= c <= 255 for c in value)):
			raise export_error("{}: {} must be [r, g, b] with 0..255".format(where, name))
	known = REQUIRED_LIGHT_KEYS + OPTIONAL_LIGHT_KEYS + (("frame",) if frame_item else ())
	if warnings is not None:
		for name in light:
			if name not in known:
				warnings.append("{}: unknown key '{}' is ignored by the client".format(where, name))
		if "depth_row" in light and light["depth_row"] is not None and not takes_depth_row:
			warnings.append("{}: depth_row applies to tile and map lights only; the client ignores it here".format(where))
		if "glow_rows" in light:
			warnings.append("{}: glow_rows is read and ignored by the client (phase 4)".format(where))
	if "depth_row" in light and light["depth_row"] is not None and not is_int(light["depth_row"]):
		raise export_error("{}: depth_row must be an integer".format(where))
	frames = light.get("frames")
	if frames is not None:
		if not isinstance(frames, list) or not all(isinstance(f, dict) and is_int(f.get("frame"))
				and 0 <= f["frame"] <= MAX_FRAME_OVERRIDE for f in frames):
			raise export_error("{}: frames must be a list of objects with an integer 'frame' in 0..{}".format(where, MAX_FRAME_OVERRIDE))
		for item in frames:
			for name, value in item.items():
				if name == "frame":
					continue
				if name == "frames":
					raise export_error("{}: a frames item cannot hold 'frames'".format(where))
				if warnings is not None and name not in known:
					warnings.append("{} frame {}: unknown key '{}' is ignored by the client".format(where, item["frame"], name))
		seen = [f["frame"] for f in frames]
		if len(seen) != len(set(seen)):
			raise export_error("{}: frames lists a frame twice".format(where))


def client_parse_full(text):
	"""Parse light_emitters.json text the way the client's loader does (light_emitters.cpp). Returns
	([(key, entry_dict)] in file order, [warning text]). Raises export_error for what the client skips or fails on:
	a missing required key, not exactly one of object_id / tile_id / map, an id or tile x/y outside 0..65535, a frame
	outside 0..255. Warnings are what it only logs: unknown keys, depth_row on an object entry, glow_rows, tile_x/tile_y
	on an id entry, and a duplicate key (the client keeps the FIRST entry; the exporter refuses to write one)."""
	try:
		document = json.loads(strip_comments(text))
	except ValueError as error:
		raise export_error("does not parse as the client reads it: {}".format(error))
	if not isinstance(document, dict) or not isinstance(document.get("light_emitters"), list):
		raise export_error("no top-level 'light_emitters' array")
	warnings = ["document: unknown key '{}' is ignored by the client".format(k) for k in document if k not in DOCUMENT_KEYS]
	entries = []
	seen = set()
	for index, entry in enumerate(document["light_emitters"]):
		where = "light_emitters[{}]".format(index)
		key = entry_key(entry, where)
		label = "{} ({})".format(where, key_text(key))
		warnings += ["{}: unknown key '{}' is ignored by the client".format(label, k) for k in entry if k not in ENTRY_KEYS]
		if key[0] != "map" and ("tile_x" in entry or "tile_y" in entry):
			warnings.append("{}: tile_x / tile_y belong to map entries; the client ignores them here".format(label))
		lights = entry.get("lights")
		if not isinstance(lights, list):
			raise export_error("{}: 'lights' must be an array".format(where))
		for light_index, light in enumerate(lights):
			check_light(light, "{} lights[{}]".format(label, light_index), warnings, takes_depth_row=key[0] != "object_id")
		if key in seen:
			warnings.append("{}: duplicate key - the client keeps the first entry".format(label))
		seen.add(key)
		entries.append((key, entry))
	return entries, warnings


def client_parse(text):
	"""client_parse_full without the warnings."""
	return client_parse_full(text)[0]


# ---------------------------------------------------------------------------------------------------------
# element spans in the text
# ---------------------------------------------------------------------------------------------------------

def scan(text):
	"""Elements with their parsed entry and key: [{start, end, key, entry}], plus the array bracket indexes."""
	elements, array_open, array_close = locate_array(text)
	found = []
	for start, end in elements:
		try:
			entry = json.loads(strip_comments(text[start:end]))
		except ValueError as error:
			raise export_error("an existing entry does not parse: {}".format(error))
		found.append({"start": start, "end": end, "entry": entry, "key": entry_key(entry, "existing entry")})
	return found, array_open, array_close


def locate_array(text):
	"""Find the top-level "light_emitters" array and the spans of its object elements."""
	stack = []
	array_open = array_close = -1
	elements = []
	element_start = -1
	pending_key = None
	token_start = -1
	i = 0
	n = len(text)
	while i < n:
		c = text[i]
		if c == '"':
			j = i + 1
			while j < n and text[j] != '"':
				j += 2 if text[j] == "\\" else 1
			literal = text[i + 1:j]
			if len(stack) == 1 and stack[-1] == "{":
				pending_key = literal
			i = j + 1
			continue
		if c == "/" and i + 1 < n and text[i + 1] == "/":
			while i < n and text[i] not in "\r\n":
				i += 1
			continue
		if c == "/" and i + 1 < n and text[i + 1] == "*":
			end = text.find("*/", i + 2)
			i = n if end < 0 else end + 2
			continue
		if c == "{" or c == "[":
			stack.append(c)
			if c == "[" and len(stack) == 2 and pending_key == "light_emitters" and array_open < 0:
				array_open = i
			elif c == "{" and array_open >= 0 and array_close < 0 and len(stack) == 3:
				element_start = i
		elif c == "}" or c == "]":
			if not stack:
				raise export_error("unbalanced brackets in the file")
			stack.pop()
			if c == "}" and array_open >= 0 and array_close < 0 and len(stack) == 2 and element_start >= 0:
				elements.append((element_start, i + 1))
				element_start = -1
			elif c == "]" and array_open >= 0 and array_close < 0 and len(stack) == 1:
				array_close = i
		i += 1
	if array_open < 0 or array_close < 0:
		raise export_error("no top-level 'light_emitters' array in the base file")
	return elements, array_open, array_close


# ---------------------------------------------------------------------------------------------------------
# rendering
# ---------------------------------------------------------------------------------------------------------

def tidy_light(light):
	"""A light in canonical key order, with the loader's int fields as ints."""
	out = {}
	for name in LIGHT_KEY_ORDER:
		if name in light and light[name] is not None:
			out[name] = light[name]
	for name, value in light.items():
		if name not in out and value is not None:
			out[name] = value
	for name in INT_LIGHT_KEYS:
		if name in out:
			out[name] = int(round(out[name]))
	for name, value in list(out.items()):
		if isinstance(value, float):
			out[name] = round(value, 4)
	return out


def tidy_entry(entry):
	out = {}
	for name in ENTRY_KEY_ORDER:
		if name in entry and name != "lights":
			out[name] = entry[name]
	out["lights"] = [tidy_light(light) for light in entry.get("lights", [])]
	if "comment" in entry:
		out["comment"] = entry["comment"]
	return out


def render_entry(entry, indent):
	"""Entry text, tab-indented with no empty lines, its continuation lines starting with `indent`."""
	body = json.dumps(tidy_entry(entry), indent="\t", ensure_ascii=True)
	lines = body.split("\n")
	return "\n".join([lines[0]] + [indent + line for line in lines[1:]])


def detect_eol(text):
	crlf = text.count("\r\n")
	lf = text.count("\n") - crlf
	return "\r\n" if crlf > lf else "\n"


def line_indent(text, position):
	"""The leading whitespace of the line holding `position`, when only whitespace precedes it there."""
	line_start = max(text.rfind("\n", 0, position), text.rfind("\r", 0, position)) + 1
	before = text[line_start:position]
	return before if before.strip() == "" else None


# ---------------------------------------------------------------------------------------------------------
# the merge
# ---------------------------------------------------------------------------------------------------------

def validate_authored(entries):
	"""Check the painter's own entries: keys, duplicates, required light keys. Returns {key: entry}."""
	seen = {}
	for index, entry in enumerate(entries):
		where = "authored entry {}".format(index)
		key = entry_key(entry, where)
		where = "authored entry {}".format(key_text(key))
		if key in seen:
			raise export_error("{}: duplicate key (the loader would silently keep the first)".format(where))
		lights = entry.get("lights")
		if not isinstance(lights, list):
			raise export_error("{}: 'lights' must be an array".format(where))
		if not lights and key[0] != "map":
			raise export_error("{}: has no lights (only a 'map' entry may be empty: it switches a spot off)".format(where))
		for light_index, light in enumerate(lights):
			check_light(light, "{} lights[{}]".format(where, light_index))
		seen[key] = entry
	return seen


def keys_to_remove(exported, current, base_keys):
	"""The keys an export takes out of the base text: ones exported before and no longer authored, but never a key the
	base itself holds (reverting such an entry means 'back to the game's version', not 'delete the game's lamp').
	Once an export is baked into tiles.hba its entries ARE base entries, so the painter reverts them to the archive version
	rather than removing them."""
	current = set(tuple(k) for k in current)
	base_keys = set(tuple(k) for k in base_keys)
	return [k for k in (tuple(e) for e in exported) if k not in current and k not in base_keys]


def merge(base_text, authored, remove_keys=()):
	"""Merge `authored` entries into base_text by key. Returns (new_text, report). Raises export_error."""
	wanted = validate_authored(authored)
	removing = set(tuple(k) for k in remove_keys) - set(wanted)
	base_before = client_parse(base_text)               # the base must parse as the client reads it
	found, array_open, array_close = scan(base_text)
	counts = {}
	for item in found:
		counts[item["key"]] = counts.get(item["key"], 0) + 1
	duplicates = sorted(key_text(k) for k, c in counts.items() if c > 1)
	if duplicates:
		raise export_error("the base file already has duplicate keys: {} (fix them first; the loader keeps the first)"
			.format(", ".join(duplicates)))
	eol = detect_eol(base_text)
	text = base_text.replace("\r\n", "\n")
	report = {"replaced": [], "added": [], "removed": [], "kept": 0}
	found, array_open, array_close = scan(text)
	first_indent = DEFAULT_ENTRY_INDENT
	if found:
		first_indent = line_indent(text, found[0]["start"]) or DEFAULT_ENTRY_INDENT
	present = {item["key"] for item in found}
	# one edit at a time, re-scanned between, so two neighbouring removals never share a comma
	for key in [k for k in present if k in wanted or k in removing]:
		found, array_open, array_close = scan(text)
		item = next(i for i in found if i["key"] == key)
		if key in wanted:
			indent = line_indent(text, item["start"]) or first_indent
			if "comment" in item["entry"] and "comment" not in wanted[key]:
				wanted[key] = dict(wanted[key], comment=item["entry"]["comment"])   # the base entry's own note stays
			text = text[:item["start"]] + render_entry(wanted[key], indent) + text[item["end"]:]
			report["replaced"].append(key_text(key))
		else:
			start, end = removal_span(text, item["start"], item["end"], found, item)
			text = text[:start] + text[end:]
			report["removed"].append(key_text(key))
	report["kept"] = len(present) - len(report["replaced"]) - len(report["removed"])
	new_entries = [wanted[k] for k in wanted if k not in present]
	if new_entries:
		found, array_open, array_close = scan(text)
		start, end, replacement = append_edit(text, found, array_open, array_close, new_entries, first_indent)
		text = text[:start] + replacement + text[end:]
		report["added"] = [key_text(entry_key(e)) for e in new_entries]
	result = text.replace("\n", eol)
	# the check: the result parses by the client's rules, and every entry we did not touch is unchanged
	after, warnings = client_parse_full(result)
	report["warnings"] = warnings
	after_map = {key: entry for key, entry in after}
	untouched = {key: entry for key, entry in base_before if key not in wanted and key not in removing}
	for key, entry in untouched.items():
		if after_map.get(key) != entry:
			raise export_error("internal check failed: untouched entry {} changed".format(key_text(key)))
	for key, entry in wanted.items():
		if after_map.get(key) != json.loads(json.dumps(tidy_entry(entry))):
			raise export_error("internal check failed: authored entry {} did not round-trip".format(key_text(key)))
	for key in removing:
		if key in after_map:
			raise export_error("internal check failed: removed entry {} is still there".format(key_text(key)))
	if len(after) != len(base_before) + len(new_entries) - len(report["removed"]):
		raise export_error("internal check failed: entry count")
	return result, report


def next_code_char(text, position, limit):
	"""Index of the first character at or after `position` (before `limit`) that is neither whitespace nor part of a
	comment, or -1."""
	i = position
	while i < limit:
		c = text[i]
		if c in " \t\r\n":
			i += 1
		elif text.startswith("//", i):
			while i < limit and text[i] != "\n":
				i += 1
		elif text.startswith("/*", i):
			end = text.find("*/", i + 2)
			i = limit if end < 0 else end + 2
		else:
			return i
	return -1


def removal_span(text, start, end, found, item):
	"""The text to cut when an element goes: the element, its following comma (or, for the last element, the comma
	before it), and its line when it stood alone."""
	following = next_code_char(text, end, len(text))
	has_comma = following >= 0 and text[following] == ","
	cut_start, cut_end = start, (following + 1 if has_comma else end)
	if not has_comma:
		index = found.index(item)
		prev_end = found[index - 1]["end"] if index > 0 else -1
		if prev_end >= 0:
			comma = next_code_char(text, prev_end, start)
			if comma >= 0 and text[comma] == ",":
				cut_start = comma
	line_start = text.rfind("\n", 0, cut_start) + 1
	if text[line_start:cut_start].strip() == "" and cut_start == start:
		rest_end = text.find("\n", cut_end)
		rest_end = len(text) if rest_end < 0 else rest_end
		if text[cut_end:rest_end].strip() == "":
			return line_start, min(len(text), rest_end + 1)
	return cut_start, cut_end


def append_edit(text, found, array_open, array_close, new_entries, first_indent):
	"""One edit appending the new entries after the last element (or inside an empty array)."""
	if found:
		last_end = found[-1]["end"]
		line_end = text.find("\n", last_end)
		line_end = len(text) if line_end < 0 else line_end
		rest = text[last_end:line_end]
		stripped = rest.strip()
		if stripped and not stripped.startswith(("//", "/*")):
			# something other than a comment shares the line (the closing bracket): break the line first
			rendered = ",\n" + ",\n".join(first_indent + render_entry(e, first_indent) for e in new_entries)
			return (last_end, last_end, rendered)
		pieces = ",\n".join(first_indent + render_entry(e, first_indent) for e in new_entries)
		return (last_end, line_end, "," + rest + "\n" + pieces)
	pieces = ",\n".join(first_indent + render_entry(e, first_indent) for e in new_entries)
	closing_indent = line_indent(text, array_close) or ""
	return (array_open + 1, array_close, "\n" + pieces + "\n" + closing_indent)


def format_json_file(data):
	"""A painter-owned JSON file: tabs, no empty lines, LF line ends, newline at the end."""
	return json.dumps(data, indent="\t", ensure_ascii=True) + "\n"
