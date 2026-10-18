"""Item Forge drift check: every difference between the Item Forge's item drafts and the live hb_world items.

Input is a folder of <doc_id>.json files. Preferred: the local Forge store (src/tools/item_editor/local_forge.py):

	python src/tools/item_editor/forge_drift.py working/forge/data/item/items

Older route: the claude.ai artifact database, readable only by the PM session (ArtifactData, action list with
out_dir). Pull it first, then point this script at the folder:

	ArtifactData list  collection=items  out_dir=working/.claude-working/pm/forge/live
	python src/tools/item_editor/forge_drift.py working/.claude-working/pm/forge/live/items

Reports items missing on either side, every differing column, name and effect, and the open proposals.
Exit 1 when anything differs, 0 when the two agree. Reads only; it never writes either side.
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
	"mastery_id", "sex_restriction", "value", "is_sellable", "bind_type", "is_unique", "unique_equipped_limit",
	"faction_restriction", "is_dyable")
EFFECT_SLOTS = ("effect_id1", "effect_id2", "effect_id3", "effect_id4")
EFFECT_FIELDS = (("kind", "kind"), ("trigger", "trigger_type"), ("value_min", "value_min"),
	("value_max", "value_max"), ("cooldown_ms", "cooldown_ms"), ("mana_cost", "mana_cost"))
EXIT_DRIFT = 1


def load_forge(folder):
	drafts = {}
	for path in glob.glob(os.path.join(folder, "*.json")):
		with open(path, encoding="utf-8") as handle:
			doc = json.load(handle)
		drafts[int(doc["id"])] = doc
	return drafts


def load_game(connection):
	select = ", ".join(("id", "item_name") + COLUMNS + EFFECT_SLOTS)
	items = {}
	for row in connection.query("SELECT {} FROM items".format(select), WORLD_SCHEMA):
		record = dict(zip(("id", "item_name") + COLUMNS + EFFECT_SLOTS, row))
		items[int(record["id"])] = record
	names = {key: text for key, text in connection.query(
		"SELECT `key`, `text` FROM localization WHERE locale = '{}' AND `key` LIKE 'item.%.name'".format(NAME_LOCALE),
		WORLD_SCHEMA)}
	effects = {}
	columns = ("id",) + tuple(column for _, column in EFFECT_FIELDS)
	for row in connection.query("SELECT {} FROM item_effects".format(", ".join(columns)), WORLD_SCHEMA):
		effects[int(row[0])] = dict(zip(columns[1:], (int(value) for value in row[1:])))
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
			listed.append(tuple(effect.get(column) for _, column in EFFECT_FIELDS))
	return listed


def forge_effects(draft):
	return [tuple(as_int(effect.get(field)) or 0 for field, _ in EFFECT_FIELDS) for effect in draft.get("effects") or []]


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


def main():
	if len(sys.argv) != 2 or not os.path.isdir(sys.argv[1]):
		print("usage: forge_drift.py <folder of Forge item .json files>")
		return 2
	drafts = load_forge(sys.argv[1])
	items, names, effects = load_game(player_db.db_connection())
	findings = compare(drafts, items, names, effects)
	for line in findings:
		print(line)
	print("forge {} drafts, game {} items: {} difference(s)".format(len(drafts), len(items), len(findings)))
	return EXIT_DRIFT if findings else 0


if __name__ == "__main__":
	sys.exit(main())
