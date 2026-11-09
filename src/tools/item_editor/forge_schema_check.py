"""Forge lookup-table drift check: every table the Forge pages carry against its source of truth.

The Forge pages (working/forge/{item,shop,recipe}_forge/index.html) hold their own copies of the game's enums and
id lists. This checks each copy and reports every missing, extra, duplicate or renamed value, so a new enum value or
column cannot reach the game without reaching the Forge:

	python src/tools/item_editor/forge_schema_check.py

Truth sources:
	item_type, item_sub_type, equip_position, material_type, bind_type, sex_restriction, effect.kind,
	effect.trigger, station, usage      -> the enums in src/shared/game/item.h, gameobject.h, appearance.h
	faction_restriction                 -> enum faction (aresden, elvine) + the items CHECK
	is_dyable / is_unique / is_sellable -> the items CHECK constraints
	ammo_type                           -> items.ammo_sub_type values (an item_sub_type code) in hb_world
	profession_id, mastery_id           -> hb_world professions / masteries rows
	appearance colors, status effects   -> hb_world appearance_colors / status_effects rows
	named effect columns                -> struct effect_named_values, effect_wire_values() (item.h) and the live
	                                       item_effects columns; they must match the page's per-kind field map and
	                                       cleanup list, forge_drift.NAMED_EFFECT_COLUMNS and LEGACY_NAMED_BY_KIND
	shop type names, recipe lists       -> the same enums / rows

Exit codes: 0 = no drift; 1 = drift (including a C++ source or DB query that no longer parses or exists);
2 = the database could not be reached at all (the DB-backed tables are then unverified).
A missing working/forge (gitignored) or an absent optional page is a printed skip, not a failure.
Reads only; never writes. All output is ASCII.
"""

import os
import re
import sys

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
GAME_DIR = os.path.join(REPO, "src", "shared", "game")
# A worktree has no gitignored working/forge; HB_FORGE_DIR points the check at the main checkout's pages.
FORGE_DIR = os.environ.get("HB_FORGE_DIR") or os.path.join(REPO, "working", "forge")
ITEM_PAGE = os.path.join(FORGE_DIR, "item_forge", "index.html")
SHOP_PAGE = os.path.join(FORGE_DIR, "shop_forge", "index.html")
RECIPE_PAGE = os.path.join(FORGE_DIR, "recipe_forge", "index.html")
WORLD_SCHEMA = "hb_world"
PROBE_SCHEMA = "information_schema"
EXIT_DRIFT = 1
EXIT_UNVERIFIED = 2
# item_effects columns that are not named per-kind columns.
EFFECT_BASE_COLUMNS = {"id", "effect_name", "kind", "trigger_type", "value_min", "value_max", "cooldown_ms", "mana_cost",
	"proc_chance",  # proc_chance is a decimal fraction, tracked by forge_drift.EFFECT_DECIMAL_COLUMNS
	"unique_group_id"}  # HB-0843: a row link, not a per-kind named value
EXTRA_NAMED_FLAG = "EXTRA_NAMED"
# Page labels that legitimately differ from the enum name: (table, code) -> accepted normalized labels.
ALIASES = {
	("item_sub_type", 4): {"retired"},
	("mastery_id", -1): {"n_a"},
	("faction_restriction", 0): {"anyone"},
}
ENTRY = re.compile(r'\[\s*(-?\d+|null)\s*,\s*"((?:[^"\\]|\\.)*)"')


class SourceError(Exception):
	"""A truth source (C++ header or page) no longer has the shape the checker reads: reported as drift."""


def safe(text):
	"""ASCII-only text for the console: page labels and DB errors may carry anything."""
	return str(text).encode("ascii", "backslashreplace").decode("ascii")


def first_line(error):
	text = str(error).strip()
	return text.splitlines()[0] if text else type(error).__name__


class Report:
	def __init__(self):
		self.findings = []
		self.unverified = []
		self.skipped = []

	def add(self, where, text):
		self.findings.append(safe("{}: {}".format(where, text)))

	def unverified_note(self, text):
		self.unverified.append(safe(text))

	def skip(self, text):
		self.skipped.append(safe(text))


def guarded(report, where, function, *args):
	"""Run one check; a parse failure or crash in it becomes a finding and the other checks still run."""
	try:
		function(*args)
	except SourceError as error:
		report.add(where, "source not readable: " + str(error))
	except Exception as error:  # a checker bug must not hide the other checks
		report.add(where, "check crashed: {}: {}".format(type(error).__name__, first_line(error)))


def read_text(path):
	with open(path, encoding="utf-8") as handle:
		return handle.read()


def norm(label):
	label = re.sub(r"\s*\(.*?\)", "", str(label)).lower()
	return re.sub(r"[^a-z0-9]+", "_", label).strip("_")


# ---- truth: C++ ----

def cpp_enum(header, name):
	"""{code: name} of `enum class name` in src/shared/game/<header>, with implicit increments."""
	text = read_text(os.path.join(GAME_DIR, header))
	match = re.search(r"enum\s+class\s+" + name + r"\s*:[^{]*\{(.*?)\n\s*\};", text, re.S)
	if not match:
		raise SourceError("enum {} not found in {}".format(name, header))
	body = re.sub(r"/\*.*?\*/", "", match.group(1), flags=re.S)
	body = "\n".join(line.split("//")[0] for line in body.splitlines())
	values, nxt = {}, 0
	for part in body.split(","):
		part = part.strip()
		if not part:
			continue
		ident, _, number = part.partition("=")
		try:
			code = int(number.strip(), 0) if number.strip() else nxt
		except ValueError:
			raise SourceError("enum {} in {}: cannot evaluate {!r} (only plain integers are read)".format(name, header, number.strip()))
		values[code] = ident.strip()
		nxt = code + 1
	return values


def cpp_named_struct_fields():
	text = read_text(os.path.join(GAME_DIR, "item.h"))
	match = re.search(r"struct\s+effect_named_values\s*\{(.*?)\n\s*\};", text, re.S)
	if not match:
		raise SourceError("struct effect_named_values not found in item.h")
	fields = re.findall(r"\bint\s+(\w+)\s*=\s*0\s*;", match.group(1))
	if not fields:
		raise SourceError("struct effect_named_values in item.h has no 'int name = 0;' fields")
	return fields


def cpp_named_by_kind():
	"""{kind code: (named fields)} read from the switch in effect_wire_values()."""
	kinds = {v: k for k, v in cpp_enum("item.h", "item_effect").items()}
	text = read_text(os.path.join(GAME_DIR, "item.h"))
	start = text.find("effect_wire_values(")
	end = text.find("default:", start) if start >= 0 else -1
	if start < 0 or end < 0:
		raise SourceError("effect_wire_values() switch not found in item.h")
	result, pending = {}, []
	for line in text[start:end].splitlines():
		case = re.search(r"case\s+item_effect::(\w+)\s*:", line)
		if case:
			if case.group(1) not in kinds:
				raise SourceError("effect_wire_values() names unknown kind {}".format(case.group(1)))
			pending.append(kinds[case.group(1)])
			continue
		ret = re.search(r"return\s*\{([^}]*)\}", line)
		if ret and pending:
			fields = []
			for field in re.findall(r"named\.(\w+)", ret.group(1)):
				if field not in fields:
					fields.append(field)
			for kind in pending:
				result[kind] = tuple(fields)
			pending = []
	if not result:
		raise SourceError("effect_wire_values() has no case/return pairs in item.h")
	return result


def cpp_constant(header, name):
	text = read_text(os.path.join(GAME_DIR, header))
	match = re.search(r"\b" + name + r"\s*=\s*(\d+)", text)
	if not match:
		raise SourceError("constant {} not found in {}".format(name, header))
	return int(match.group(1))


# ---- truth: DB ----

class World:
	"""The hb_world tables the checks read. A query that fails (a renamed table or column) is drift: it becomes a
	finding and that attribute stays None, so the checks that need it are skipped."""

	def __init__(self, connection, report):
		def load(label, sql, build):
			try:
				return build(connection.query(sql, WORLD_SCHEMA))
			except Exception as error:
				report.add("hb_world " + label, "query failed, schema changed? " + first_line(error))
				return None
		pairs = lambda rows: {int(r[0]): r[1] for r in rows}
		self.professions = load("professions", "SELECT id, internal_name FROM professions", pairs)
		self.masteries = load("masteries", "SELECT id, internal_name FROM masteries", pairs)
		self.status_effects = load("status_effects", "SELECT id, internal_name FROM status_effects", pairs)
		self.colors = load("appearance_colors", "SELECT `usage`, id, blend_mode, red, green, blue FROM appearance_colors",
			lambda rows: sorted(tuple(int(v) for v in r) for r in rows))
		self.ammo = load("items.ammo_sub_type", "SELECT DISTINCT ammo_sub_type FROM items", lambda rows: {int(r[0]) for r in rows})
		self.effect_columns = load("item_effects columns",
			"SELECT COLUMN_NAME FROM information_schema.COLUMNS WHERE TABLE_SCHEMA='{}' AND TABLE_NAME='item_effects' "
			"ORDER BY ORDINAL_POSITION".format(WORLD_SCHEMA), lambda rows: [r[0] for r in rows] or None)

		def checks(rows):
			grouped = {}
			for table, clause in rows:
				grouped.setdefault(table, []).append(clause)
			return grouped
		self.checks = load("CHECK constraints",
			"SELECT tc.table_name, cc.check_clause FROM information_schema.CHECK_CONSTRAINTS cc "
			"JOIN information_schema.TABLE_CONSTRAINTS tc USING (constraint_schema, constraint_name) "
			"WHERE cc.constraint_schema='{}' AND tc.table_name IN ('items','item_effects','recipes')".format(WORLD_SCHEMA), checks)

	def between(self, table, column):
		# The column's own range CHECK is the clause holding nothing else; a compound rule that also names the
		# column (an ability-kind group rule, say) must not stand in for it.
		pattern = r"`" + column + r"` between (\d+) and (\d+)"
		ranges = []
		for clause in (self.checks or {}).get(table, []):
			match = re.search(pattern, clause)
			if match and "not between" not in clause:
				bounds = (int(match.group(1)), int(match.group(2)))
				if re.fullmatch(r"\(*" + pattern + r"\)*", clause.strip()):
					return bounds
				ranges.append(bounds)
		return max(ranges, key=lambda bounds: bounds[1] - bounds[0]) if ranges else None

	def in_set(self, table, column):
		for clause in (self.checks or {}).get(table, []):
			match = re.search(r"`" + column + r"` in \(([\d,\s]+)\)", clause)
			if match:
				return {int(v) for v in match.group(1).split(",")}
		return None


# ---- page parsing ----

class Table(dict):
	"""{code: label} from a page table, with the codes it listed more than once."""

	def __init__(self):
		super().__init__()
		self.dups = []


def balanced(text, start):
	"""The bracketed text from text[start] == '[' to its matching ']', skipping strings and // comments."""
	depth, i, in_string = 0, start, False
	while i < len(text):
		ch = text[i]
		if in_string:
			if ch == "\\":
				i += 1
			elif ch == '"':
				in_string = False
		elif ch == '"':
			in_string = True
		elif ch == "/" and text[i + 1:i + 2] == "/":
			i = text.find("\n", i)
			if i < 0:
				return None
		elif ch == "[":
			depth += 1
		elif ch == "]":
			depth -= 1
			if depth == 0:
				return text[start:i + 1]
		i += 1
	return None


def array_block(text, head_pattern):
	"""The whole (possibly multi-line) [[...], ...] that follows head_pattern; None when absent."""
	match = re.search(head_pattern + r"(?=\[\s*\[)", text, re.M)
	return balanced(text, match.end()) if match else None


def table_of(block):
	if block is None:
		return None
	table = Table()
	for code, label in ENTRY.findall(block):
		key = None if code == "null" else int(code)
		if key in table:
			table.dups.append(key)
		table[key] = label
	return table


def lookup(text, key):
	return table_of(array_block(text, r'^\s*(?:"' + re.escape(key) + r'"|' + re.escape(key) + r'):\s*'))


def const_array(text, name):
	return table_of(array_block(text, r"^\s*const " + re.escape(name) + r"\s*=\s*"))


def compare_table(report, where, page, truth, table=None, check_names=True):
	"""Missing / extra / duplicate / renamed codes of a page table against {code: name} truth."""
	if page is None:
		report.add(where, "table not found in the page")
		return
	for code in sorted(set(page.dups), key=lambda c: (c is None, c)):
		report.add(where, "code {} is listed more than once".format(code))
	page = {k: v for k, v in page.items() if k is not None}
	for code in sorted(truth):
		if code not in page:
			report.add(where, "missing code {} ({})".format(code, truth[code]))
		elif check_names and truth[code] is not None:
			accepted = {norm(truth[code])} | ALIASES.get((table, code), set())
			if norm(page[code]) not in accepted:
				report.add(where, "code {} is {} in the page, {} in the source".format(code, ascii(page[code]), ascii(truth[code])))
	for code in sorted(page):
		if code not in truth:
			report.add(where, "extra code {} ({}) not in the source".format(code, ascii(page[code])))


def item_page_effect_fields(text):
	match = re.search(r"const EFFECT_FIELDS = \{(.*?)\};", text, re.S)
	if not match:
		return None, []
	fields, dups = {}, []
	for kind, body in re.findall(r"(\d+):\s*\[((?:\[[^\]]*\]\s*,?\s*)+)\]", match.group(1)):
		if int(kind) in fields:
			dups.append(int(kind))
		fields[int(kind)] = tuple(re.findall(r'\["(\w+)"', body))
	return fields, dups


def item_page_cleanup(text):
	match = re.search(r"function normalizeEffect.*?\[((?:\s*\"\w+\"\s*,?)+)\]\.forEach", text, re.S)
	return set(re.findall(r'"(\w+)"', match.group(1))) if match else None


# ---- the checks ----

def check_item_enums(report, text, world):
	where = "item_forge"
	item_h = {name: cpp_enum("item.h", name) for name in (
		"item_type", "item_sub_type", "equip_position", "material_type", "item_bind", "sex_requirement",
		"item_effect", "effect_trigger")}
	for key, enum in (("item_type", "item_type"), ("item_sub_type", "item_sub_type"), ("equip_position", "equip_position"),
			("material_type", "material_type"), ("bind_type", "item_bind"), ("sex_restriction", "sex_requirement"),
			("effect.kind", "item_effect"), ("effect.trigger", "effect_trigger")):
		compare_table(report, "{} ENUMS.{} vs enum {}".format(where, key, enum), lookup(text, key), item_h[enum], key)
	usage = cpp_enum("appearance.h", "appearance_usage")
	compare_table(report, where + " USAGES vs enum appearance_usage", const_array(text, "USAGES"), usage, "usage")
	if world is None:
		return
	if world.checks is not None:
		for label, table, column, enum in (("item_effects.kind", "item_effects", "kind", "item_effect"),
				("item_effects.trigger_type", "item_effects", "trigger_type", "effect_trigger"),
				("items.bind_type", "items", "bind_type", "item_bind")):
			first = 0 if column == "bind_type" else 1
			if world.between(table, column) != (first, max(item_h[enum])):
				report.add("{} {} CHECK".format(where, label), "range {} but the enum's last value is {}".format(
					world.between(table, column), max(item_h[enum])))
	# faction: 0 = anyone plus the player factions the items CHECK allows
	allowed = world.in_set("items", "faction_restriction") if world.checks is not None else None
	if allowed is None:
		report.unverified_note("faction_restriction ids not verified (items CHECK not readable)")
	else:
		faction = cpp_enum("entity.h", "faction")
		compare_table(report, where + " ENUMS.faction_restriction vs enum faction + items CHECK", lookup(text, "faction_restriction"),
			{code: (faction.get(code) if code else "anyone") for code in sorted(allowed)}, "faction_restriction")
		for key in ("is_dyable", "is_unique", "is_sellable"):
			flag = world.in_set("items", key)
			page = lookup(text, key)
			if flag is None or page is None:
				report.add(where + " ENUMS." + key, "table or items CHECK not found")
			else:
				compare_table(report, "{} ENUMS.{} vs items CHECK".format(where, key), page, {c: None for c in flag}, key, False)
	if world.professions is not None:
		profession = lookup(text, "profession_id")
		compare_table(report, where + " ENUMS.profession_id vs hb_world professions", profession, world.professions, "profession_id")
		if profession is not None and None not in profession:
			report.add(where + " ENUMS.profession_id", "no null (none) entry")
	if world.masteries is not None:
		compare_table(report, where + " ENUMS.mastery_id vs hb_world masteries", lookup(text, "mastery_id"), world.masteries, "mastery_id")
	if world.ammo is not None:
		ammo_truth = {code: (item_h["item_sub_type"].get(code) or "unknown sub type") for code in world.ammo | {0}}
		ammo_truth[0] = "none"
		compare_table(report, where + " ENUMS.ammo_type vs items.ammo_sub_type", lookup(text, "ammo_type"), ammo_truth, "ammo_type")
	if world.colors is not None:
		block = array_block(text, r"^\s*const APPEARANCE_COLORS = ")
		page_colors = sorted(tuple(int(v) for v in m) for m in re.findall(
			r"\[\s*(-?\d+)\s*,\s*(-?\d+)\s*,\s*(-?\d+)\s*,\s*(-?\d+)\s*,\s*(-?\d+)\s*,\s*(-?\d+)\s*\]", block)) if block else None
		if page_colors is None:
			report.add(where + " APPEARANCE_COLORS", "table not found in the page")
		elif page_colors != world.colors:
			missing = [c for c in world.colors if c not in page_colors]
			extra = [c for c in page_colors if c not in world.colors]
			duplicate = sorted({c for c in page_colors if page_colors.count(c) > 1})
			report.add(where + " APPEARANCE_COLORS vs hb_world appearance_colors",
				"{} missing {}, {} extra {}, {} duplicate {}".format(len(missing), missing[:3], len(extra), extra[:3], len(duplicate), duplicate[:3]))
	if world.status_effects is not None:
		compare_table(report, where + " STATUS_EFFECTS vs hb_world status_effects", const_array(text, "STATUS_EFFECTS"),
			world.status_effects, "status")


def check_named_columns(report, text, world):
	"""The struct, the wire switch, the DB, the page and forge_drift must all agree on the named effect columns."""
	where = "item_forge"
	kind_names = cpp_enum("item.h", "item_effect")
	struct_fields = cpp_named_struct_fields()
	by_kind = cpp_named_by_kind()
	if world is not None and world.effect_columns is not None:
		db_named = [c for c in world.effect_columns if c not in EFFECT_BASE_COLUMNS]
		for column in sorted(set(struct_fields) ^ set(db_named)):
			report.add("named effect columns", "{} is in {} only (struct effect_named_values vs item_effects columns)".format(
				column, "the struct" if column in struct_fields else "the database"))
	page_fields, dup_kinds = item_page_effect_fields(text)
	if page_fields is None:
		report.add(where + " EFFECT_FIELDS", "per-kind field map not found in the page")
	else:
		for kind in sorted(set(dup_kinds)):
			report.add(where + " EFFECT_FIELDS", "kind {} is listed more than once".format(kind))
		for kind in sorted(set(by_kind) | set(page_fields)):
			if tuple(by_kind.get(kind, ())) != tuple(page_fields.get(kind, ())):
				report.add(where + " EFFECT_FIELDS[{}] ({})".format(kind, kind_names.get(kind, "?")),
					"page lists {} but effect_wire_values uses {}".format(page_fields.get(kind, ()), by_kind.get(kind, ())))
	cleanup = item_page_cleanup(text)
	if cleanup is None:
		report.add(where + " normalizeEffect", "cleanup list not found in the page")
	elif cleanup != set(struct_fields):
		report.add(where + " normalizeEffect cleanup list", "missing {} extra {}".format(
			sorted(set(struct_fields) - cleanup), sorted(cleanup - set(struct_fields))))
	import forge_drift
	if world is not None and world.effect_columns is not None:
		for column in forge_drift.EFFECT_DECIMAL_COLUMNS:
			if column not in world.effect_columns:
				report.add("forge_drift.EFFECT_DECIMAL_COLUMNS", "{} is not an item_effects column".format(column))
	extra = re.search(r"const " + EXTRA_NAMED_FLAG + r" = \{(.*?)\};", text, re.S)
	if extra is None:
		report.add(where + " " + EXTRA_NAMED_FLAG, "per-kind extra named field map not found in the page")
	else:
		for field in sorted(set(re.findall(r'\["(\w+)"', extra.group(1))) - set(struct_fields)):
			report.add(where + " " + EXTRA_NAMED_FLAG, "{} is not a field of struct effect_named_values".format(field))
	if set(forge_drift.NAMED_EFFECT_COLUMNS) != set(struct_fields):
		report.add("forge_drift.NAMED_EFFECT_COLUMNS", "missing {} extra {}".format(
			sorted(set(struct_fields) - set(forge_drift.NAMED_EFFECT_COLUMNS)),
			sorted(set(forge_drift.NAMED_EFFECT_COLUMNS) - set(struct_fields))))
	legacy = {k: tuple(v) for k, v in forge_drift.LEGACY_NAMED_BY_KIND.items()}
	for kind in sorted(set(by_kind) | set(legacy)):
		if set(by_kind.get(kind, ())) != set(legacy.get(kind, ())):
			report.add("forge_drift.LEGACY_NAMED_BY_KIND[{}]".format(kind), "has {} but effect_wire_values uses {}".format(
				legacy.get(kind, ()), by_kind.get(kind, ())))


def check_shop_page(report):
	text = read_text(SHOP_PAGE)
	match = re.search(r"const TYPE_NAMES = \{(.*?)\};", text, re.S)
	page = None
	if match:
		page = Table()
		for code, label in re.findall(r'(\d+):\s*"([^"]*)"', match.group(1)):
			if int(code) in page:
				page.dups.append(int(code))
			page[int(code)] = label
	compare_table(report, "shop_forge TYPE_NAMES vs enum item_type", page, cpp_enum("item.h", "item_type"), "shop_type")


def check_recipe_page(report, world):
	text = read_text(RECIPE_PAGE)
	stations = cpp_enum("gameobject.h", "station_type")
	compare_table(report, "recipe_forge STATIONS vs enum station_type", const_array(text, "STATIONS"), stations, "station")
	limits = re.search(r"const LIMITS = \{(.*?)\};", text, re.S)
	page_limits = {k: (int(a), int(b)) for k, a, b in re.findall(r"(\w+):\s*\[(-?\d+),\s*(-?\d+)\]", limits.group(1))} if limits else {}
	cook = (cpp_constant("profession.h", "recipe_cook_ms_min"), cpp_constant("profession.h", "recipe_cook_ms_max"))
	if page_limits.get("cook_ms") != cook:
		report.add("recipe_forge LIMITS.cook_ms", "page {} but profession.h {}".format(page_limits.get("cook_ms"), cook))
	if world is None:
		return
	if world.professions is not None:
		compare_table(report, "recipe_forge PROFESSIONS vs hb_world professions", const_array(text, "PROFESSIONS"),
			world.professions, "profession_id")
	if world.checks is not None:
		for column in ("cook_ms", "skill_gain_percent"):
			if world.between("recipes", column) != page_limits.get(column):
				report.add("recipe_forge LIMITS." + column, "page {} but recipes CHECK {}".format(page_limits.get(column), world.between("recipes", column)))
		if world.between("recipes", "station_type") != (1, max(stations)):
			report.add("recipes.station_type CHECK", "range {} but the enum's last station is {}".format(
				world.between("recipes", "station_type"), max(stations)))


def connect(report, connection):
	"""The hb_world reader, or None (noted as unverified) when the database cannot be reached at all."""
	try:
		if connection is None:
			sys.path.insert(0, os.path.join(REPO, "src", "tools", "agent_mcp"))
			from hb_driver import player_db
			connection = player_db.db_connection()
		connection.query("SELECT 1", PROBE_SCHEMA)  # reachability only; a missing hb_world table is drift, not this
	except Exception as error:
		report.unverified_note("database unreachable, its tables not checked ({})".format(first_line(error)))
		return None
	return World(connection, report)


def run_checks(connection=None):
	"""(findings, unverified notes, skip notes). Never raises: a missing forge folder is a skip, an unreachable
	database is unverified, and a changed source or schema is a finding."""
	report = Report()
	if not os.path.isfile(ITEM_PAGE):
		report.skip("working/forge is absent (gitignored); nothing to check")
		return report.findings, report.unverified, report.skipped
	world = connect(report, connection)
	text = read_text(ITEM_PAGE)
	guarded(report, "item_forge enums", check_item_enums, report, text, world)
	guarded(report, "named effect columns", check_named_columns, report, text, world)
	for label, path, check, args in (("shop_forge", SHOP_PAGE, check_shop_page, (report,)),
			("recipe_forge", RECIPE_PAGE, check_recipe_page, (report, world))):
		if os.path.isfile(path):
			guarded(report, label, check, *args)
		else:
			report.skip("{} page absent; its tables were not checked".format(label))
	return report.findings, report.unverified, report.skipped


def main():
	findings, unverified, skipped = run_checks()
	for line in findings:
		print("DRIFT  " + line)
	for line in unverified:
		print("UNVERIFIED  " + line)
	for line in skipped:
		print("SKIPPED  " + line)
	print("forge_schema_check: {} drift finding(s), {} unverified, {} skipped".format(len(findings), len(unverified), len(skipped)))
	if findings:
		return EXIT_DRIFT
	return EXIT_UNVERIFIED if unverified else 0


if __name__ == "__main__":
	sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
	sys.exit(main())
