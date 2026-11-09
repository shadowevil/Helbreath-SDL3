"""Item Forge drift check: every difference between the Item Forge's item drafts and the live hb_world items.

Input is a folder of <doc_id>.json files. Preferred: the local Forge store (src/tools/item_editor/local_forge.py):

	python src/tools/item_editor/forge_drift.py working/forge/data/item/items

Older route: the claude.ai artifact database, readable only by the PM session (ArtifactData, action list with
out_dir). Pull it first, then point this script at the folder:

	ArtifactData list  collection=items  out_dir=.claude/scratch/forge/live
	python src/tools/item_editor/forge_drift.py .claude/scratch/forge/live/items

Recipes: forge_drift.py --recipes working/forge/data/recipe/recipes compares recipe docs with hb_world recipes,
recipe_inputs and recipe_outputs ("not in game" is expected until migration 0118 is applied).

Affixes: forge_drift.py --affixes working/forge/data/affix compares the Forge affix catalog and store baselines (live
chances, entries, items using each store) with hb_world affixes, affix_store_entries and items.affix_store_id; Forge
edits not yet in the game are listed as "pending", not as drift.

Reports items missing on either side, every differing column, name and effect, and the open proposals.
Exit 1 when anything differs, 0 when the two agree. Reads only; it never writes either side.
Every run also runs forge_schema_check.py (the Forge pages' lookup tables against the enums and the DB).
"""

import glob
import json
import os
import sys

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
sys.path.insert(0, os.path.join(REPO, "src", "tools", "agent_mcp"))

from hb_driver import player_db  # noqa: E402  (shares the MySQL credential path with the bridge tools)

WORLD_SCHEMA = "hb_world"
NAME_LOCALE = "enUS"
# Items columns, each compared as an integer with the Forge field of the same name; the Forge stores flags
# (is_equippable, is_sellable) as bools. Buy prices live per shop (shop_item_costs), so items has none to compare.
COLUMNS = ("display_id", "color_id", "equip_position", "material_type", "item_type", "item_sub_type",
	"is_equippable", "max_stack", "max_usage", "max_durability", "damage_min", "damage_max", "defense",
	"block_chance", "mastery_id", "profession_id", "sex_restriction", "value", "is_sellable", "bind_type", "is_unique", "unique_equipped_limit",
	"faction_restriction", "is_dyable",
	"required_level", "required_str", "required_vit", "required_dex", "required_int", "required_mag",
	"required_spi", "required_agi")  # HB-0775
EFFECT_SLOTS = ("effect_id1", "effect_id2", "effect_id3", "effect_id4")
NAMED_EFFECT_COLUMNS = ("spell_id", "pet_id", "pet_tier", "gameobject_id", "color_id", "lifetime_seconds",
	"status_effect_id", "recipe_id", "creature_category_id")
# item_effects columns holding a DECIMAL(5,4) fraction (not an integer id): column -> value when the Forge omits it.
EFFECT_DECIMAL_COLUMNS = {"proc_chance": 1.0}
DECIMAL_PLACES = 4
EFFECT_FIELDS = (("kind", "kind"), ("trigger", "trigger_type")) + tuple((name, name) for name in NAMED_EFFECT_COLUMNS) + (
	("value_min", "value_min"), ("value_max", "value_max"), ("cooldown_ms", "cooldown_ms"), ("mana_cost", "mana_cost")) + tuple(
	(name, name) for name in EFFECT_DECIMAL_COLUMNS)


def effect_cell(column, value):
	"""One item_effects cell as a comparable value: integers for ids and bands, a rounded float for a decimal column."""
	if column in EFFECT_DECIMAL_COLUMNS:
		if value is None or value == "" or value == "NULL":
			return EFFECT_DECIMAL_COLUMNS[column]
		return round(float(value), DECIMAL_PLACES)
	return as_int(value) or 0
# HB-0665: the kinds that use named columns; the old overloaded value_min / value_max held them in this order.
LEGACY_NAMED_BY_KIND = {6: ("pet_id", "pet_tier"), 10: ("spell_id",), 11: ("color_id",), 12: ("spell_id",),
	13: ("spell_id",), 14: ("gameobject_id", "lifetime_seconds"), 24: ("status_effect_id",), 25: ("recipe_id",)}
EXIT_DRIFT = 1
EXIT_USAGE = 2  # a usage error, or a check that could not run


def load_forge(folder):
	drafts = {}
	for path in glob.glob(os.path.join(folder, "*.json")):
		with open(path, encoding="utf-8") as handle:
			doc = json.load(handle)
		drafts[int(doc["id"])] = doc
	return drafts


def load_effects(connection):
	"""item_effects rows keyed by id; a game DB without the named columns (migration not applied) is read as the old
	value_min / value_max and mapped onto the named fields, as the recipe check tolerates missing tables."""
	columns = ("id",) + tuple(column for _, column in EFFECT_FIELDS)
	try:
		rows = connection.query("SELECT {} FROM item_effects".format(", ".join(columns)), WORLD_SCHEMA)
		legacy = False
	except Exception as error:  # the named columns arrive with the HB-0665 migration
		print("item_effects named columns not readable ({}); reading the old value_min/value_max".format(str(error).splitlines()[0]))
		columns = ("id",) + tuple(column for _, column in EFFECT_FIELDS
			if column not in NAMED_EFFECT_COLUMNS and column not in EFFECT_DECIMAL_COLUMNS)
		rows = connection.query("SELECT {} FROM item_effects".format(", ".join(columns)), WORLD_SCHEMA)
		legacy = True
	effects = {}
	for row in rows:
		effect = {name: 0 for name in NAMED_EFFECT_COLUMNS}
		effect.update(EFFECT_DECIMAL_COLUMNS)
		effect.update(zip(columns[1:], (effect_cell(column, value) for column, value in zip(columns[1:], row[1:]))))
		names = LEGACY_NAMED_BY_KIND.get(effect["kind"]) if legacy else None
		if names:
			for name, old in zip(names, ("value_min", "value_max")):
				effect[name], effect[old] = effect[old], 0
			effect["value_min"] = effect["value_max"] = 0
		effects[int(row[0])] = effect
	return effects


def load_game(connection):
	select = ", ".join(("id", "item_name") + COLUMNS + EFFECT_SLOTS)
	items = {}
	for row in connection.query("SELECT {} FROM items".format(select), WORLD_SCHEMA):
		record = dict(zip(("id", "item_name") + COLUMNS + EFFECT_SLOTS, row))
		items[int(record["id"])] = record
	names = {key: text for key, text in connection.query(
		"SELECT `key`, `text` FROM localization WHERE locale = '{}' AND `key` LIKE 'item.%.name'".format(NAME_LOCALE),
		WORLD_SCHEMA)}
	effects = load_effects(connection)
	return items, names, effects


def as_int(value):
	if isinstance(value, bool):
		return int(value)
	if value is None or value == "" or value == "NULL":
		return None
	return int(value)


def game_effects(record, effects):
	listed = []
	for slot in EFFECT_SLOTS:
		effect_id = as_int(record[slot])
		if effect_id:
			effect = effects.get(effect_id, {})
			listed.append(tuple(effect.get(column, EFFECT_DECIMAL_COLUMNS.get(column)) for _, column in EFFECT_FIELDS))
	return listed


def forge_effects(draft):
	return [tuple(effect_cell(field, effect.get(field)) for field, _ in EFFECT_FIELDS) for effect in draft.get("effects") or []]


def compare(drafts, items, names, effects):
	findings = []
	for item_id in sorted(set(drafts) | set(items)):
		draft = drafts.get(item_id)
		record = items.get(item_id)
		if record is None:
			findings.append("{:>4}  {}: only in the Forge (draft, not in the game)".format(item_id, draft.get("name")))
			continue
		if draft is None:
			findings.append("{:>4}  {}: only in the game (no Forge draft)".format(item_id, record["item_name"]))
			continue
		label = "{:>4}  {}".format(item_id, draft.get("name") or record["item_name"])
		game_name = names.get("item.{}.name".format(record["item_name"]))
		if game_name is not None and draft.get("name") != game_name:
			findings.append("{}: name forge={!r} game={!r}".format(label, draft.get("name"), game_name))
		for column in COLUMNS:
			forge_value = as_int(draft.get(column))
			game_value = as_int(record[column])
			if forge_value != game_value:
				findings.append("{}: {} forge={} game={}".format(label, column, forge_value, game_value))
		if forge_effects(draft) != game_effects(record, effects):
			findings.append("{}: effects forge={} game={}".format(label, forge_effects(draft), game_effects(record, effects)))
		for proposal in draft.get("proposals") or []:
			findings.append("{}: open proposal {} -> {!r}".format(label, proposal.get("field"), proposal.get("value")))
	return findings


RECIPE_COLUMNS = ("internal_name", "profession_id", "required_skill", "station_type", "cook_ms", "skill_gain_percent")
RECIPES_FLAG = "--recipes"


def load_recipe_game(connection):
	"""hb_world recipes with their inputs and outputs; raises when the recipe tables are not applied yet."""
	recipes = {}
	for row in connection.query("SELECT id, {} FROM recipes".format(", ".join(RECIPE_COLUMNS)), WORLD_SCHEMA):
		record = dict(zip(("id",) + RECIPE_COLUMNS, row))
		record.update(inputs=[], outputs=[])
		recipes[int(record["id"])] = record
	for table, key in (("recipe_inputs", "inputs"), ("recipe_outputs", "outputs")):
		for recipe_id, item_id, qty in connection.query("SELECT recipe_id, item_id, qty FROM {}".format(table), WORLD_SCHEMA):
			recipes[int(recipe_id)][key].append((int(item_id), int(qty)))
	return recipes


def compare_recipes(drafts, recipes):
	findings = []
	for recipe_id in sorted(set(drafts) | set(recipes)):
		draft, record = drafts.get(recipe_id), recipes.get(recipe_id)
		if record is None:
			findings.append("{:>4}  {}: only in the Forge (status {}, not in the game)".format(recipe_id, draft.get("internal_name"), draft.get("status")))
			continue
		if draft is None:
			findings.append("{:>4}  {}: only in the game (no Forge draft)".format(recipe_id, record["internal_name"]))
			continue
		label = "{:>4}  {}".format(recipe_id, draft.get("internal_name"))
		for column in RECIPE_COLUMNS:
			forge_value, game_value = draft.get(column), record[column]
			if column != "internal_name":
				forge_value, game_value = as_int(forge_value), as_int(game_value)
			if forge_value != game_value:
				findings.append("{}: {} forge={} game={}".format(label, column, forge_value, game_value))
		for key in ("inputs", "outputs"):
			forge_lines = sorted((as_int(line.get("item_id")), as_int(line.get("qty"))) for line in draft.get(key) or [])
			if forge_lines != sorted(record[key]):
				findings.append("{}: {} forge={} game={}".format(label, key, forge_lines, sorted(record[key])))
	return findings


def main_recipes(folder):
	drafts = load_forge(folder)
	try:
		recipes = load_recipe_game(player_db.db_connection())
	except Exception as error:  # the recipe tables arrive with migration 0118; before that nothing is in the game
		print("hb_world recipe tables not readable ({}); treating the game as having no recipes".format(str(error).splitlines()[0]))
		recipes = {}
	findings = compare_recipes(drafts, recipes)
	for line in findings:
		print(line)
	print("forge {} recipes, game {} recipes: {} difference(s)".format(len(drafts), len(recipes), len(findings)))
	return EXIT_DRIFT if findings else 0


AFFIXES_FLAG = "--affixes"
CATALOG_FILE = os.path.join("affix_catalog", "all.json")
STORES_FOLDER = "affix_stores"
CATALOG_COLUMNS = ("internal_name", "attribute_id", "attribute", "affix_kind", "version", "price_multiplier_pct")


def load_affix_game(connection):
	"""hb_world affixes (joined to their attribute), store rows, store entries and the items using each store."""
	catalog = {}
	for row in connection.query("SELECT a.id, a.internal_name, a.attribute_id, t.internal_name, t.affix_kind, a.version, "
			"a.price_multiplier_pct FROM affixes a JOIN affix_attributes t ON t.id = a.attribute_id", WORLD_SCHEMA):
		catalog[int(row[0])] = dict(zip(("affix_id",) + CATALOG_COLUMNS, (int(row[0]), row[1], int(row[2]), row[3], int(row[4]), int(row[5]), int(row[6]))))
	stores = {int(row[0]): {"internal_name": row[1], "entries": {}, "items": set()}
		for row in connection.query("SELECT id, internal_name FROM affix_stores", WORLD_SCHEMA)}
	for store_id, affix_id, chance in connection.query("SELECT store_id, affix_id, roll_chance FROM affix_store_entries", WORLD_SCHEMA):
		stores[int(store_id)]["entries"][int(affix_id)] = round(float(chance), DECIMAL_PLACES)
	for item_id, store_id in connection.query("SELECT id, affix_store_id FROM items WHERE affix_store_id IS NOT NULL AND affix_store_id <> 0", WORLD_SCHEMA):
		stores[int(store_id)]["items"].add(int(item_id))
	return catalog, stores


def compare_affixes(catalog_doc, store_docs, catalog, stores):
	"""Forge affix catalog and store baselines against the game. Unsaved-to-game edits (roll_chance != live) are
	reported as pending, not as drift: they are the author's work waiting for the hand-off."""
	findings, pending = [], []
	forge_catalog = {int(a["affix_id"]): a for a in catalog_doc.get("affixes", [])}
	for affix_id in sorted(set(forge_catalog) | set(catalog)):
		forge, game = forge_catalog.get(affix_id), catalog.get(affix_id)
		if game is None:
			findings.append("affix {} {}: only in the Forge catalog".format(affix_id, forge.get("internal_name")))
		elif forge is None:
			findings.append("affix {} {}: only in the game (not in the Forge catalog)".format(affix_id, game["internal_name"]))
		else:
			for column in CATALOG_COLUMNS:
				if forge.get(column) != game[column]:
					findings.append("affix {} {}: {} forge={} game={}".format(affix_id, game["internal_name"], column, forge.get(column), game[column]))
	docs = {int(doc["id"]): doc for doc in store_docs}
	for store_id in sorted(set(docs) | set(stores)):
		doc, game = docs.get(store_id), stores.get(store_id)
		if game is None:
			findings.append("store {} {}: only in the Forge".format(store_id, doc.get("internal_name")))
			continue
		if doc is None:
			findings.append("store {} {}: only in the game (no Forge document)".format(store_id, game["internal_name"]))
			continue
		label = "store {} {}".format(store_id, game["internal_name"])
		if doc.get("internal_name") != game["internal_name"]:
			findings.append("{}: name forge={!r}".format(label, doc.get("internal_name")))
		baseline = {}
		for entry in list(doc.get("entries") or []) + list(doc.get("removed") or []):
			if entry.get("live_roll_chance") is not None:
				baseline[int(entry["affix_id"])] = round(float(entry["live_roll_chance"]), DECIMAL_PLACES)
		for affix_id in sorted(set(baseline) | set(game["entries"])):
			if affix_id not in game["entries"]:
				findings.append("{}: affix {} is in the Forge baseline only".format(label, affix_id))
			elif affix_id not in baseline:
				findings.append("{}: affix {} is in the game only".format(label, affix_id))
			elif baseline[affix_id] != game["entries"][affix_id]:
				findings.append("{}: affix {} live chance forge={} game={}".format(label, affix_id, baseline[affix_id], game["entries"][affix_id]))
		forge_items = {int(item["id"]) for item in doc.get("items") or []}
		if forge_items != game["items"]:
			findings.append("{}: items forge={} game={}".format(label, sorted(forge_items), sorted(game["items"])))
		for entry in doc.get("entries") or []:
			live = entry.get("live_roll_chance")
			if live is None:
				pending.append("{}: affix {} added (roll {})".format(label, entry["affix_id"], entry.get("roll_chance")))
			elif round(float(entry.get("roll_chance", live)), DECIMAL_PLACES) != round(float(live), DECIMAL_PLACES):
				pending.append("{}: affix {} {} -> {}".format(label, entry["affix_id"], live, entry.get("roll_chance")))
		for entry in doc.get("removed") or []:
			pending.append("{}: affix {} removed".format(label, entry["affix_id"]))
	return findings, pending


def main_affixes(folder):
	catalog_path = os.path.join(folder, CATALOG_FILE)
	if not os.path.isfile(catalog_path):
		print("no {} under {}".format(CATALOG_FILE, folder))
		return EXIT_USAGE
	with open(catalog_path, encoding="utf-8") as handle:
		catalog_doc = json.load(handle)
	store_docs = []
	for path in sorted(glob.glob(os.path.join(folder, STORES_FOLDER, "*.json"))):
		with open(path, encoding="utf-8") as handle:
			store_docs.append(json.load(handle))
	catalog, stores = load_affix_game(player_db.db_connection())
	findings, pending = compare_affixes(catalog_doc, store_docs, catalog, stores)
	for line in findings:
		print(line)
	for line in pending:
		print("pending (Forge edit not in the game): " + line)
	print("forge {} affixes / {} stores, game {} affixes / {} stores: {} difference(s), {} pending edit(s)".format(
		len(catalog_doc.get("affixes", [])), len(store_docs), len(catalog), len(stores), len(findings), len(pending)))
	return EXIT_DRIFT if findings else 0


def schema_check():
	"""The Forge lookup-table check (forge_schema_check.py); its exit code. A crash in it is reported and read as
	'unverified' so it can never hide the data-drift status of the run."""
	try:
		import forge_schema_check
		return forge_schema_check.main()
	except Exception as error:
		print("forge_schema_check could not run: {}".format(str(error).splitlines()[0] if str(error) else type(error).__name__).encode("ascii", "backslashreplace").decode("ascii"))
		return EXIT_USAGE


def main():
	flagged = len(sys.argv) == 3 and sys.argv[1] in (RECIPES_FLAG, AFFIXES_FLAG) and os.path.isdir(sys.argv[2])
	if not flagged and (len(sys.argv) != 2 or not os.path.isdir(sys.argv[1])):
		print("usage: forge_drift.py <folder of Forge item .json files>")
		print("       forge_drift.py --recipes <folder of Forge recipe .json files>")
		print("       forge_drift.py --affixes <Forge affix data folder: affix_catalog/ and affix_stores/>")
		print("(each run also checks the Forge lookup tables: forge_schema_check.py)")
		return EXIT_USAGE
	if flagged and sys.argv[1] == AFFIXES_FLAG:
		status = main_affixes(sys.argv[2])
	else:
		status = main_recipes(sys.argv[2]) if flagged else main_items(sys.argv[1])
	schema = schema_check()
	return status if status else schema


def main_items(folder):
	drafts = load_forge(folder)
	items, names, effects = load_game(player_db.db_connection())
	findings = compare(drafts, items, names, effects)
	for line in findings:
		print(line)
	print("forge {} drafts, game {} items: {} difference(s)".format(len(drafts), len(items), len(findings)))
	return EXIT_DRIFT if findings else 0


if __name__ == "__main__":
	sys.exit(main())
