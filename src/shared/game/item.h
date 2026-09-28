#pragma once

#include <cstdint>

namespace hb::shared::game
{

	// The single source of truth for the item enum CODES stored in the databases (world.db items.*,
	// player.db player_items.location). Client and server both include this so the integer columns mean the
	// same thing on both sides. Values are explicit and STABLE - never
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
		// sword, axe, bow, plate, ... added as items need them
	};

	// Whether a garment is restricted to one sex. Stored on world.db items.sex_restriction and mirrored into the
	// item cache; the server rejects a wrong-sex equip and the client blocks the attempt up front. The numbering
	// is (appearance sex + 1) for the restricted sexes so the check is a simple compare (male appearance = 0,
	// female = 1). any = wearable by either.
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

	// Where an owned item instance lives (player.db player_items.location).
	enum class item_location : std::uint8_t
	{
		inventory = 0,
		equipped = 1,
		storage = 2,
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
		heal = 1,           // restore HP by a rolled amount in [effect_value1, effect_value2]
		satiate_hunger = 2, // restore hunger by a rolled PERCENT in [effect_value1, effect_value2] of max hunger
	};

} // namespace hb::shared::game
