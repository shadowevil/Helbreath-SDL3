#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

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
		bow = 13,        // held in the left hand, occupies both hands (HB-0460)
	};

	// True for a slot that fills both hands: a two-hander or a bow. Neither sits beside a shield or a weapon.
	[[nodiscard]] constexpr bool occupies_both_hands(equip_position position)
	{
		return position == equip_position::two_hand || position == equip_position::bow;
	}

	// True for a slot that fills a hand at all: either hand alone, or both.
	[[nodiscard]] constexpr bool occupies_a_hand(equip_position position)
	{
		return position == equip_position::left_hand || position == equip_position::right_hand ||
		       occupies_both_hands(position);
	}

	// May two items be worn together? Not in the same slot, and a both-hands piece shares the hands with nothing.
	[[nodiscard]] constexpr bool equip_positions_clash(equip_position first, equip_position second)
	{
		if (first == equip_position::none || second == equip_position::none)
		{
			return false;
		}
		if (first == second)
		{
			return true;
		}
		return (occupies_both_hands(first) && occupies_a_hand(second)) ||
		       (occupies_both_hands(second) && occupies_a_hand(first));
	}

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
		wand = 12,    // a caster's weapon: swings like a light melee weapon, saves mana (weapon, right-hand slot)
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

	// WHEN a configured item effect fires (item_effects.trigger_type); none = never (an unused row).
	enum class effect_trigger : std::uint8_t
	{
		none = 0,
		on_item_use = 1,     // using the item from the bag (a potion drunk, a scroll read)
		on_cast = 2,         // each spell the wearer casts while the item is EQUIPPED (a wand's mana save, its bonus)
		on_equipped_use = 3, // using the item while it is EQUIPPED; no item carries one and no use path reads it yet
		on_equip = 4,        // the item being EQUIPPED: active while worn, undone when it comes off (a pendant's pet)
	};

	// WHAT a configured item effect does (item_effects.kind), STABLE; 0 = nothing. Not the item_effects row id: a row
	// is one configured effect (a kind, a trigger and a value band), and many rows may share a kind.
	enum class item_effect : std::uint8_t
	{
		none = 0,
		heal = 1,               // on_item_use: restore HP by a rolled amount in [value_min, value_max]
		satiate_hunger = 2,     // on_item_use: restore hunger by a rolled PERCENT in [value_min, value_max] of max
		magic_damage_bonus = 3, // on_cast: the wearer's spell damage gains value_min percent (15 = x1.15)
		mana_save = 4,          // on_cast: the wearer's spells cost value_min percent less (caster_gear.h)
		magic_damage_penalty = 5, // on_cast: the wearer's spell damage loses value_min percent (10 = x0.90)
		summon_pet = 6,         // on_equip: the wearer's pet; value_min = pets_registry pet id, value_max = tier
		restore_mana = 7,       // on_item_use: restore MP by a rolled amount in [value_min, value_max] (HB-0450)
		restore_stamina = 8,    // on_item_use: restore SP by a rolled amount in [value_min, value_max] (HB-0450)
	};

	// An item's effect slots (items.effect_id1..effect_id4), each an item_effects row id; 0 = an empty slot.
	inline constexpr std::size_t item_effect_slot_count = 4;
	inline constexpr int no_item_effect = 0;

	// Every kind that does something, for the reverse lookup below; append with the enum.
	inline constexpr std::array item_effect_kinds = {
		item_effect::heal, item_effect::satiate_hunger, item_effect::magic_damage_bonus, item_effect::mana_save,
		item_effect::magic_damage_penalty, item_effect::summon_pet, item_effect::restore_mana,
		item_effect::restore_stamina};

	// The kind's localization key segment: 'effect.<key>.description'. Empty for none or an unknown code.
	[[nodiscard]] constexpr std::string_view item_effect_key(item_effect kind)
	{
		switch (kind)
		{
		case item_effect::heal:
			return "heal";
		case item_effect::satiate_hunger:
			return "satiate_hunger";
		case item_effect::magic_damage_bonus:
			return "magic_damage_bonus";
		case item_effect::mana_save:
			return "mana_save";
		case item_effect::magic_damage_penalty:
			return "magic_damage_penalty";
		case item_effect::summon_pet:
			return "summon_pet";
		case item_effect::restore_mana:
			return "restore_mana";
		case item_effect::restore_stamina:
			return "restore_stamina";
		case item_effect::none:
			break;
		}
		return {};
	}

	// The kind a localization key segment names (item_effect_key's inverse); nullopt for none.
	[[nodiscard]] constexpr std::optional<item_effect> item_effect_of_key(std::string_view key)
	{
		for (const item_effect kind : item_effect_kinds)
		{
			if (item_effect_key(kind) == key)
			{
				return kind;
			}
		}
		return std::nullopt;
	}

} // namespace hb::shared::game
