#pragma once

#include <cstdint>

namespace hb::shared::game
{

	// The single source of truth for the item enum CODES stored in the databases, shared by client and server.
	// Values are STABLE - never renumber one; append new ones.

	// The slot an item equips to, numbered as the 1999 equip positions and the client paper-doll anchors; 0 = not worn.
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
		glass = 3,   // potions and other breakable vessels
		cloth = 4,   // shirts, trousers, robes
		leather = 5, // boots, light armor
		meat = 6,    // meat food
		bread = 7,   // bread food
		// chain, plate, ... added as items need them
	};

	// The broad category of an item. Grown as items are added.
	enum class item_type : std::uint8_t
	{
		none = 0,
		weapon = 1,
		armor = 2,      // defensive equipment (shields, helms, body plate, ...)
		consumable = 3, // used up on activation (potions, scrolls, food) - carries a use-effect
		currency = 4,   // gold and other money - stacks freely and is EXEMPT from the bag item cap
		clothing = 5,   // worn garments (shirts, trousers, footwear); like armor, MAY carry defense
		resource = 6,   // crafting / drop materials (slime jelly, mushrooms); stacks, not equippable
		ammunition = 7, // carried in the bag and used up by a ranged weapon (arrows); stacks, not equippable
		// quest, ... added as items need them (food is a CONSUMABLE with sub_type food + a meat/bread material)
	};

	// The specific kind within an item_type (flat across all types). Grown as items are added.
	enum class item_sub_type : std::uint8_t
	{
		none = 0,
		dagger = 1,
		shield = 2,
		potion = 3,   // a drinkable consumable
		feet = 4,     // footwear (shoes, boots)
		shirt = 5,    // torso garment
		leggings = 6, // leg garment (trousers, skirt)
		food = 7,     // edible consumable (meat, bread, ...); the specific food is the material
		cape = 8,     // back garment / cloak (armor, back slot)
		hat = 9,      // headgear (wizard hat, ...; armor, head slot)
		bow = 10,     // ranged weapon that consumes ammunition (weapon, two-hand slot)
		arrow = 11,   // bow ammunition (ammunition)
		// sword, axe, plate, ... added as items need them
	};

	// What kind of ammunition a ranged weapon consumes, and what kind an ammunition item is (items.ammo_type): on a
	// ranged weapon it is the ammunition the weapon consumes; on an ammunition item it is the kind of ammunition it is.
	// A weapon fires an item whose ammo_type matches its own. none = neither (every other item).
	enum class ammo_type : std::uint8_t
	{
		none = 0,
		arrow = 1,
	};

	// Whether a garment is restricted to one sex (items.sex_restriction), numbered appearance sex + 1 so the check is
	// a compare; any = either.
	enum class sex_requirement : std::uint8_t
	{
		any = 0,
		male = 1,   // wearer must be male (appearance sex 0)
		female = 2, // wearer must be female (appearance sex 1)
	};

	// True when a wearer of the given appearance sex (0 = male, 1 = female) may wear an item with this
	// restriction. Shared so the server rule and the client's up-front block use one predicate.
	[[nodiscard]] inline bool sex_can_wear(int sex_restriction, int wearer_sex)
	{
		return sex_restriction == static_cast<int>(sex_requirement::any) || sex_restriction == wearer_sex + 1;
	}

	// Where an owned item instance lives (hb_player player_items.location).
	enum class item_location : std::uint8_t
	{
		inventory = 0,
		equipped = 1,
		storage = 2,
	};

	// What CAUSES an item's effect to fire (items.effect_type), kept on the item since one effect may fire
	// differently per item; none = no active effect.
	enum class effect_trigger : std::uint8_t
	{
		none = 0,
		on_use = 1, // double-click / explicit activation (a potion drunk, a scroll read)
	};

	// WHICH effect an item runs (items.effect_id, the item_effects catalog id), STABLE; 0 = no effect.
	enum class item_effect : std::uint8_t
	{
		none = 0,
		heal = 1,           // restore HP by a rolled amount in [effect_value1, effect_value2]
		satiate_hunger = 2, // restore hunger by a rolled PERCENT in [effect_value1, effect_value2] of max hunger
	};

} // namespace hb::shared::game
