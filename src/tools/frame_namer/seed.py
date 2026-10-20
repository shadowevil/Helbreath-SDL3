"""Seeds manifests from the enumerators in src/client/asset_ids.h, mapped to their sheets.

Reads the header as text: strips comments, tracks `namespace` and `enum`, takes `name = <integer>` members.
Aliases (`content_box = ui_kit`) are not frames and are skipped. The enum -> sheet table below is the one place the
mapping lives; a new enum in the header that is missing here is reported as unmapped, never guessed.
"""

import re

import frame_config as cfg

# 'namespace.enum' -> (sheet group, member of that namespace's `index` enum) or (group, None, fixed sheet number)
ENUM_SHEETS = {
	"ui_screens.menu_backdrop_frame": ("ui_screens", "menu_backdrop"),
	"ui_screens.quit_frame": ("ui_screens", "quit"),
	"ui_widgets.interaction_indicator_frame": ("ui_widgets", "interaction_indicator"),
	"ui_widgets.inventory_frame": ("ui_widgets", "inventory"),
	"ui_widgets.bigmap_frame": ("ui_widgets", "bigmap"),
	"ui_widgets.stepper_frame": ("ui_widgets", "ui_kit"),
	"ui_widgets.select_glow_frame": ("ui_widgets", "ui_kit"),
	"ui_widgets.hud_frame": ("ui_widgets", "hud_set"),
	"ui_widgets.tab_frame": ("ui_widgets", "ui_kit"),
	"ui_widgets.scrollbar_frame": ("ui_widgets", "ui_kit"),
	"ui_widgets.label_frame": ("ui_widgets", "ui_kit"),
	"ui_widgets.content_box_frame": ("ui_widgets", "ui_kit"),
	"ui_widgets.loading_bar_frame": ("ui_widgets", "loading_bar"),
	"ui_widgets.button_frame": ("ui_widgets", "ui_kit"),
	"mastery_icons.frame": ("mastery_icons", None, 0),
	"status_icons.frame": ("status_icons", None, 0),
}
INDEX_ENUM = "index"                    # the sheet-number enum inside ui_screens and ui_widgets
NINE_SLICE = cfg.ORDER_PRESETS["nine_slice"]
NINE_SLICE_SUFFIXES = ["_" + label for label in NINE_SLICE]

_comment_line = re.compile(r"//[^\n]*")
_comment_block = re.compile(r"/\*.*?\*/", re.S)
_namespace = re.compile(r"\bnamespace\s+([\w:]+)\s*\{")
_enum = re.compile(r"\benum\s+(\w+)\s*:\s*[\w:]+\s*\{([^}]*)\}")
_member = re.compile(r"^\s*(\w+)\s*(?:=\s*(\w+))?\s*$")


def parse_header(path=None):
	"""{'namespace.enum': [(name, value), ...]} for every enum in the header (last namespace component)."""
	with open(path or cfg.ASSET_IDS_HEADER, "r", encoding="utf-8") as handle:
		text = handle.read()
	text = _comment_block.sub("", _comment_line.sub("", text))
	enums = {}
	namespace = ""
	events = sorted([(m.start(), "ns", m) for m in _namespace.finditer(text)]
		+ [(m.start(), "enum", m) for m in _enum.finditer(text)], key=lambda event: event[0])
	for _, kind, match in events:
		if kind == "ns":
			namespace = match.group(1).split("::")[-1]
			continue
		members = []
		counter = 0
		for part in match.group(2).split(","):
			if not part.strip():
				continue
			found = _member.match(part)
			if not found:
				continue
			value = counter
			if found.group(2) is not None:
				if not found.group(2).isdigit():
					continue                       # an alias of another member, not a frame
				value = int(found.group(2))
			members.append((found.group(1), value))
			counter = value + 1
		enums["{}.{}".format(namespace, match.group(1))] = members
	return enums


def sheet_of(key, enums):
	"""The sheet path an enum maps to, or None when the table does not know it."""
	target = ENUM_SHEETS.get(key)
	if target is None:
		return None
	group = target[0]
	if len(target) == 3:
		number = target[2]
	else:
		number = dict(enums.get("{}.{}".format(group, INDEX_ENUM), [])).get(target[1])
	if number is None:
		return None
	return "sprites/{}/{:02d}".format(group, number)


def suggest_ranges(members):
	"""Runs of nine consecutive members named <prefix>_tl .. <prefix>_br: a suggested 9-slice range each."""
	suggestions = []
	width = len(NINE_SLICE)
	for position in range(len(members) - width + 1):
		window = members[position:position + width]
		if not window[0][0].endswith(NINE_SLICE_SUFFIXES[0]):
			continue
		prefix = window[0][0][:-len(NINE_SLICE_SUFFIXES[0])]
		matches = all(name == prefix + suffix and value == window[0][1] + offset
			for offset, ((name, value), suffix) in enumerate(zip(window, NINE_SLICE_SUFFIXES)))
		if matches and prefix:
			suggestions.append({"name": prefix, "start": window[0][1], "count": width, "order": list(NINE_SLICE)})
	return suggestions


def seed_all(path=None):
	"""{'sheets': {sheet: {frames, suggested_ranges, enums}}, 'unmapped': [...], 'notes': [...]}.

	Two enumerators sharing a name on one sheet keep the first; the duplicate is listed in 'notes'.
	"""
	enums = parse_header(path)
	sheets = {}
	unmapped = []
	notes = []
	for key, members in enums.items():
		if key.split(".")[1] == INDEX_ENUM:
			continue
		sheet = sheet_of(key, enums)
		if sheet is None:
			unmapped.append(key)
			continue
		entry = sheets.setdefault(sheet, {"frames": {}, "suggested_ranges": [], "enums": []})
		entry["enums"].append(key)
		for name, value in members:
			if name in entry["frames"]:
				notes.append("{}: duplicate name {} ({})".format(sheet, name, key))
				continue
			entry["frames"][name] = value
		entry["suggested_ranges"].extend(suggest_ranges(members))
	return {"sheets": sheets, "unmapped": unmapped, "notes": notes}


def seed_for(sheet, path=None):
	"""The seeded manifest body for one sheet (empty when the header names nothing on it)."""
	found = seed_all(path)["sheets"].get(sheet, {"frames": {}, "suggested_ranges": [], "enums": []})
	return {"sheet": sheet, "frames": dict(found["frames"]), "ranges": {},
		"suggested_ranges": found["suggested_ranges"]}
