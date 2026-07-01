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
	glass = 3, // potions and other breakable vessels
	// cloth, leather, chain, plate, ... added as items need them
};

// The broad category of an item. Grown as items are added.
enum class item_type : std::uint8_t
{
	none = 0,
	weapon = 1,
	armor = 2,      // defensive equipment (shields, helms, body, ...)
	consumable = 3, // used up on activation (potions, scrolls, food) - carries a use-effect
	currency = 4,   // gold and other money - stacks freely and is EXEMPT from the bag item cap
	// material, quest, ... added as items need them
};

// The specific kind within an item_type (flat across all types). Grown as items are added.
enum class item_sub_type : std::uint8_t
{
	none = 0,
	dagger = 1,
	shield = 2,
	potion = 3, // a drinkable consumable
	// sword, axe, bow, helm, plate, ... added as items need them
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

// What CAUSES an item's effect to fire (world.db items.effect_type). The trigger stays on the ITEM,
// not the effect, because the same effect can fire differently per item. Only what is needed now;
// append as new triggers arrive. none = the item has no active effect.
enum class effect_trigger : std::uint8_t
{
	none = 0,
	on_use = 1, // double-click / explicit activation (a potion drunk, a scroll read)
};

// The dispatch code selecting WHICH effect an item runs (world.db items.effect_id, mirrored by the
// item_effects catalog id). Shared so the client can label it and the server can dispatch it; the
// value is STABLE - never renumber (the DB stores the int). 0 = no effect. Grown as effects arrive.
enum class item_effect : std::uint8_t
{
	none = 0,
	heal = 1, // restore HP by a rolled amount in [effect_value1, effect_value2]
};

// Which localized template an effect_localization row carries (world.db effect_localization.field).
// The text may embed {v1}/{v2} value-injection keys the client fills from the item's effect values.
enum class effect_text_field : std::uint8_t
{
	description = 0, // e.g. "Heals the user for {v1}-{v2} health."
};

} // namespace hb::shared::game
