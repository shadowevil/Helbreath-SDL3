#pragma once

#include <cstdint>

namespace hb::shared::game
{

// The single source of truth for the item enum CODES stored in the databases (world.db items.*,
// player.db player_items.location, world.db item_localization.field). Client and server both include
// this so the integer columns mean the same thing on both sides. Values are explicit and STABLE - never
// renumber an existing one (the databases store the int); add new ones at the end.

// The slot an item equips to. The numbering matches the original 1999 equip-position values AND the
// client paper-doll anchors, so a base item's equip_position both names its gameplay slot and tells the
// client where to anchor the equip overlay. 0 = not worn. New slots are added here as items need them.
enum class equip_position : std::uint8_t
{
	none = 0,
	head = 1,
	body = 2,
	arms = 3,
	pants = 4,
	leggings = 5,    // boots / leggings
	neck = 6,
	left_hand = 7,   // shield
	right_hand = 8,  // one-handed weapon
	two_hand = 9,    // bow / two-handed
	right_finger = 10,
	left_finger = 11,
	back = 12,       // cape
};

// What an item is made of - drives durability / breakage / repair / sound, for equippable and
// non-equippable items alike (a potion is glass). Grown as items are added.
enum class material_type : std::uint8_t
{
	none = 0,
	metal = 1,
	wood = 2,
	// cloth, leather, chain, plate, glass, ... added as items need them
};

// The broad category of an item. Grown as items are added.
enum class item_type : std::uint8_t
{
	none = 0,
	weapon = 1,
	armor = 2, // defensive equipment (shields, helms, body, ...)
	// consumable, material, quest, ... added as items need them
};

// The specific kind within an item_type (flat across all types). Grown as items are added.
enum class item_sub_type : std::uint8_t
{
	none = 0,
	dagger = 1,
	shield = 2,
	// sword, axe, bow, helm, plate, potion, ... added as items need them
};

// Where an owned item instance lives (player.db player_items.location).
enum class item_location : std::uint8_t
{
	inventory = 0,
	equipped = 1,
	storage = 2,
};

// Which localized string an item_localization row carries (world.db item_localization.field).
enum class item_text_field : std::uint8_t
{
	name = 0,
	description = 1,
};

} // namespace hb::shared::game
