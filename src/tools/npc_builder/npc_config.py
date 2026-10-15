"""Shared constants for the NPC builder: paths, game vocabularies and layer rules.

Every value cites the client/shared source it mirrors, so a drift is easy to spot.
"""

import os
import sys

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
STAGE_DATA = os.path.join(REPO, "stage", "client", "data")
OUTPUT_ROOT = os.path.join(REPO, "working", "npc_builds")
CACHE_DIR = os.path.join(OUTPUT_ROOT, "_cache")
RECIPE_DIR = os.path.join(OUTPUT_ROOT, "_recipes")
TINT_DIR = os.path.join(OUTPUT_ROOT, "_tints")
DB_SCRIPT = os.path.join(REPO, "src", "tools", "scripts", "db_schemas.ps1")
HBACLI_ENV = "HBACLI"
HBACLI_DEFAULT = os.path.abspath(os.path.join(REPO, "..", "hba-lib", "build", "bin", "x64", "release", "hbacli.exe"))

ENTITIES_HBA = "entities.hba"
ITEMS_HBA = "items.hba"
BYTES_PER_PIXEL = 4              # hbacli extracts a spritesheet as raw 8-bit RGBA
CHANNEL_MAX = 255

# shared/game/entity_action.h: the player's sheet index IS this order.
PLAYER_ACTIONS = ("stand_peace", "stand_combat", "walk_peace", "walk_combat", "run", "attack_peace",
	"attack_combat", "bow_attack", "spell_charge", "pickup", "hit", "dying")
PLAYER_ACTION_COUNT = len(PLAYER_ACTIONS)    # also the female offset in an item model's sheets
# shared/game/creature.h creature_action: the entity pak stores sheets 00..04 in this order.
CREATURE_ACTIONS = ("stand", "walk", "attack", "hit", "dying")
# the user's per-NPC mapping: which player actions each creature action may take
CREATURE_ACTION_CHOICES = {
	"stand": ("stand_peace", "stand_combat"),
	"walk": ("walk_peace", "walk_combat", "run"),
	"attack": ("attack_combat", "attack_peace", "bow_attack"),
	"hit": ("hit",),
	"dying": ("dying",),
}
DEFAULT_ACTION_MAP = {"stand": "stand_peace", "walk": "walk_peace", "attack": "attack_combat", "hit": "hit",
	"dying": "dying"}

DIRECTION_COUNT = 8              # shared/game/animation.h direction_count
MIN_ITEM_SHEET_FRAMES = DIRECTION_COUNT   # fewer frames = placeholder, skipped (player_renderer.cpp:226)
HAIR_STYLE_COUNT = 8             # shared/game/appearance.h appearance_hair_style_count
SEX_NAMES = ("male", "female")
FEMALE_SEX = 1

# archive groups (player_renderer.h / .cpp)
BODY_GROUP = "sprites/body_{}"
UNDERWEAR_GROUP = "sprites/underwear_{}"
HAIR_GROUP = "sprites/hair_{}"
ITEM_GROUP = "sprites/items/{}"
ITEM_ATLAS_GROUP = "sprites/item_atlases/"
INVENTORY_SHEET_NAMES = ("inventory", "01")
ITEMS_JSON_ENTRY = "data/items.json"
SHEET_NAME = "{:02d}"

# shared/game/appearance.h appearance_usage
USAGE_SKIN, USAGE_HAIR, USAGE_UNDERWEAR, USAGE_ARMOR, USAGE_WEAPON, USAGE_ITEM = 1, 2, 3, 4, 5, 6
BLEND_ADD, BLEND_LUMINANCE = 0, 1      # appearance_colors.blend_mode: signed offsets / luminance recolour
OFFSET_MAX = 255                       # add rows hold offsets in -255..255
AUTHORABLE_USAGES = (USAGE_ARMOR, USAGE_WEAPON, USAGE_ITEM)

# shared/game/item.h equip_position
EP_NONE, EP_HEAD, EP_BODY, EP_UNDER_ARMOR, EP_PANTS, EP_FEET, EP_NECK = 0, 1, 2, 3, 4, 5, 6
EP_LEFT_HAND, EP_RIGHT_HAND, EP_TWO_HAND, EP_BACK, EP_BOW, EP_FULL_BODY = 7, 8, 9, 12, 13, 15
WEAPON_POSITIONS = (EP_RIGHT_HAND, EP_TWO_HAND, EP_BOW)   # instance colour uses the weapon usage here (HB-0569)
EQUIP_POSITION_NAMES = {1: "head", 2: "body", 3: "under_armor", 4: "pants", 5: "feet", 6: "neck", 7: "left_hand",
	8: "right_hand", 9: "two_hand", 12: "back", 13: "bow", 15: "full_body"}

# player_renderer.cpp equip_layer_rank (30-59); 90 = anything else (neck, fingers)
LAYER_RANK = {EP_BACK: 0, EP_PANTS: 10, EP_FEET: 20, EP_UNDER_ARMOR: 25, EP_BODY: 30, EP_FULL_BODY: 30,
	EP_HEAD: 50, EP_LEFT_HAND: 60, EP_RIGHT_HAND: 70, EP_TWO_HAND: 80, EP_BOW: 60}
DEFAULT_LAYER_RANK = 90

# player_renderer.h cape_depth_by_facing (facing 0-7, N clockwise)
CAPE_FRONTMOST, CAPE_BEHIND, CAPE_OVER_HEAD = "frontmost", "behind_body", "over_head"
CAPE_DEPTH_BY_FACING = (CAPE_FRONTMOST, CAPE_FRONTMOST, CAPE_FRONTMOST, CAPE_BEHIND, CAPE_BEHIND, CAPE_BEHIND,
	CAPE_OVER_HEAD, CAPE_OVER_HEAD)
CAPE_FRONTMOST_RANK = 1000
CAPE_OVER_HEAD_RANK = 55
WEAPON_BEHIND_BY_FACING = (True, False, False, False, False, False, True, True)
BOW_BEHIND_BY_FACING = (True, True, True, False, False, False, False, False)

# client/tint_recolor.cpp
LUMA_RED, LUMA_GREEN, LUMA_BLUE = 0.3, 0.59, 0.11
MIN_LUMA_EXPONENT, MAX_LUMA_EXPONENT = 0.25, 4.0
LUMA_EPSILON = 0.01

# items.hba data/doll_layout.json was client/item_ui_constants.h doll_anchors (male x,y then female x,y per equip_position) and the reference point
DOLL_ANCHORS = {1: (72, 135, 72, 139), 2: (171, 290, 171, 290), 3: (171, 290, 171, 290), 4: (171, 290, 171, 290),
	5: (171, 290, 171, 290), 6: (35, 120, 35, 120), 7: (90, 170, 84, 175), 8: (57, 186, 60, 191),
	9: (57, 186, 60, 191), 10: (32, 193, 32, 193), 11: (98, 182, 98, 182), 12: (41, 137, 45, 143),
	13: (57, 186, 60, 191), 14: (171, 290, 171, 290), 15: (171, 290, 171, 290)}
DOLL_REF = (171, 290)
DOLL_GROUP = "sprites/equip_doll_{}"          # entities.hba: 00 body, 01 underwear, 02 hair (a frame per style)
EQUIP_ATLAS = "equip"
# character_sheet_dialog.h layer_* (lower draws first); an unlisted position is layer_undrawn = chest armour
# user order 2026-10-13: shirt, then the cape, then leggings, feet, armour, helm and hands on top
DOLL_LAYER_ORDER = {EP_UNDER_ARMOR: 1, EP_BACK: 2, EP_PANTS: 3, EP_FEET: 4, EP_BODY: 5, EP_FULL_BODY: 5, EP_HEAD: 6,
	EP_RIGHT_HAND: 7, EP_TWO_HAND: 7, EP_LEFT_HAND: 8, EP_BOW: 8}
DOLL_UNDRAWN_ORDER = 5
# shared/game/item.h covered_by_full_body
FULL_BODY_COVERED = (EP_HEAD, EP_BODY, EP_UNDER_ARMOR, EP_PANTS, EP_FEET, EP_BACK)

# bake layout
FRAME_GAP = 1                    # transparent pixels between packed frames
ALPHA_EMPTY = 0


def log_line(text):
	"""ASCII-only console output (the console here is cp1252)."""
	sys.stdout.write(text.encode("ascii", "replace").decode("ascii") + "\n")
