"""Recipe load, validation and defaults.

A recipe is a small JSON document:
  name, sex (male|female), skin / hair_color / underwear_color (palette ids or [r,g,b]), hair_style 0-7,
  underwear (bool), items [{display_id, color_id, equip_position?}], actions {creature action: player action}.
"""

import json
import re

import npc_config as cfg

NAME_PATTERN = re.compile(r"^[a-z0-9_]{1,40}$")
MAX_COLOR_ID = 65535


def default_recipe():
	return {"name": "new_npc", "sex": "male", "skin": 1, "hair_style": 0, "hair_color": 1, "underwear_color": 1,
		"underwear": True, "items": [], "actions": dict(cfg.DEFAULT_ACTION_MAP)}


def clean_color(value, label):
	if isinstance(value, (list, tuple)):
		if len(value) != 3 or any(not isinstance(c, int) or not 0 <= c <= cfg.CHANNEL_MAX for c in value):
			raise ValueError("{}: an [r,g,b] colour needs three 0-255 integers".format(label))
		return [int(c) for c in value]
	if not isinstance(value, int) or isinstance(value, bool) or not 0 <= value <= MAX_COLOR_ID:
		raise ValueError("{}: a palette id (integer) or [r,g,b]".format(label))
	return int(value)


def clean_recipe(raw, catalog=None):
	"""A validated copy of the recipe; raises ValueError naming the problem."""
	recipe = default_recipe()
	recipe.update({k: raw[k] for k in recipe if k in raw and k not in ("items", "actions")})
	if not NAME_PATTERN.match(str(recipe["name"])):
		raise ValueError("name: lowercase letters, digits and _ only (max 40)")
	sex = recipe["sex"]
	if sex in cfg.SEX_NAMES:
		sex = cfg.SEX_NAMES.index(sex)
	if sex not in (0, 1) or isinstance(sex, bool):
		raise ValueError("sex: male or female")
	recipe["sex"] = cfg.SEX_NAMES[sex]
	for key in ("skin", "hair_color", "underwear_color"):
		recipe[key] = clean_color(recipe[key], key)
	style = recipe["hair_style"]
	if not isinstance(style, int) or not 0 <= style < cfg.HAIR_STYLE_COUNT:
		raise ValueError("hair_style: 0 to {}".format(cfg.HAIR_STYLE_COUNT - 1))
	recipe["underwear"] = bool(recipe["underwear"])

	recipe["items"] = []
	for index, item in enumerate(raw.get("items", [])):
		display_id = item.get("display_id")
		if not isinstance(display_id, int) or isinstance(display_id, bool):
			raise ValueError("items[{}]: display_id must be an integer".format(index))
		color_id = item.get("color_id", 0)
		if not isinstance(color_id, int) or not 0 <= color_id <= MAX_COLOR_ID:
			raise ValueError("items[{}]: color_id must be 0 (none) or a palette id".format(index))
		position = item.get("equip_position") or (catalog.equip_position_of(display_id) if catalog else 0)
		if not position:
			raise ValueError("items[{}]: display_id {} has no known equip_position; set it by hand".format(
				index, display_id))
		if catalog is not None and not catalog.model_of(display_id):
			raise ValueError("items[{}]: display_id {} has no model art".format(index, display_id))
		usage = item.get("color_usage", cfg.USAGE_ITEM)
		if usage not in cfg.AUTHORABLE_USAGES or isinstance(usage, bool):
			raise ValueError("items[{}]: color_usage must be one of {}".format(index, cfg.AUTHORABLE_USAGES))
		recipe["items"].append({"display_id": display_id, "color_id": color_id, "color_usage": usage,
			"equip_position": int(position)})

	actions = dict(cfg.DEFAULT_ACTION_MAP)
	actions.update(raw.get("actions", {}))
	for creature_action, player_action in actions.items():
		if creature_action not in cfg.CREATURE_ACTION_CHOICES:
			raise ValueError("actions: unknown creature action '{}'".format(creature_action))
		if player_action not in cfg.CREATURE_ACTION_CHOICES[creature_action]:
			raise ValueError("actions.{}: one of {}".format(creature_action,
				", ".join(cfg.CREATURE_ACTION_CHOICES[creature_action])))
	recipe["actions"] = actions
	return recipe


def load_recipe(path, catalog=None):
	with open(path, "r", encoding="utf-8") as handle:
		return clean_recipe(json.load(handle), catalog)
