#pragma once

#include "shared/game/item.h"
#include "shared/game/ranged_attack.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>

namespace hb::shared::game
{

	// HB-0840 item affixes: one data-driven prefix or suffix per weapon, armor piece or shield
	// (.claude/design/plans/item_affixes_contracts.md, S.1 and E). Shared by both servers, the client and the model.

	// Where an affix's name goes (hb_world affixes.affix_kind). Never renumber a value.
	enum class affix_kind : std::uint8_t
	{
		prefix = 1, // before the item's name ("Poisonous Dagger")
		suffix = 2, // after it, carrying its own connective ("Wand of Mana Save")
	};
	inline constexpr int affix_kind_first = static_cast<int>(affix_kind::prefix);
	inline constexpr int affix_kind_last = static_cast<int>(affix_kind::suffix);

	// The item classes an affix may sit on (affixes.item_classes, a bit set; D7). Never renumber a value.
	enum class affix_item_class : std::uint8_t
	{
		none = 0, // not affixable (jewellery, clothing, tools, stackables)
		weapon = 1, // a melee weapon
		armor = 2,
		shield = 4,
		ranged = 8, // a weapon naming an ammo sub-type (is_ranged_weapon; user, 2026-11-03)
		boots = 16, // an item of sub-type boots, whatever its item type (HB-0846)
	};
	inline constexpr int affix_item_class_all =
		static_cast<int>(affix_item_class::weapon) | static_cast<int>(affix_item_class::armor) |
		static_cast<int>(affix_item_class::shield) | static_cast<int>(affix_item_class::ranged) |
		static_cast<int>(affix_item_class::boots);

	// roll_chance and item_effects.proc_chance (DECIMAL(5,4)) as the integer a roll compares: 0.2500 -> 2500.
	inline constexpr int affix_roll_chance_scale = 10000;
	// The wire carries an affix id as a u16; 0 = no affix.
	inline constexpr int no_affix = 0;
	inline constexpr int affix_id_max = std::numeric_limits<std::uint16_t>::max();
	// HB-0840 #2: affixes.version, 1..255, the attribute's strength step (Sharp v3), a u8 on the wire.
	inline constexpr int affix_version_first = 1;
	inline constexpr int affix_version_max = std::numeric_limits<std::uint8_t>::max();

	// The kinds an affix may carry (the catalog load faults any other kind; no model CHECK reads this list).
	inline constexpr std::array affix_effect_kinds = {
		item_effect::mana_save, item_effect::hit_ratio_bonus, item_effect::dodge_bonus, item_effect::defense_bonus,
		item_effect::defense_percent_bonus, item_effect::physical_absorb, item_effect::critical_damage_bonus,
		item_effect::block_chance_bonus, item_effect::block_chance_percent_bonus, item_effect::weapon_damage_bonus,
		item_effect::poison_on_hit, item_effect::critical_strike_capacity, item_effect::attack_speed_percent,
		item_effect::durability_percent, item_effect::weapon_damage_dice_sides, item_effect::physical_absorb_location,
		item_effect::damage_to_mana, item_effect::health_recovery_percent, item_effect::mana_recovery_percent,
		item_effect::stamina_recovery_percent, item_effect::magic_absorb, item_effect::earth_absorb,
		item_effect::lightning_absorb, item_effect::fire_absorb, item_effect::ice_absorb};
	// G.8: an affix acts through up to this many effect rows (affixes.effect_id1..4), as an item type does.
	inline constexpr std::size_t affix_effect_slot_count = item_effect_slot_count;

	// Whether an affix may carry this kind.
	[[nodiscard]] constexpr bool is_affix_effect_kind(item_effect kind)
	{
		return std::find(affix_effect_kinds.begin(), affix_effect_kinds.end(), kind) != affix_effect_kinds.end();
	}

	// The one trigger an affix of this kind fires on (E.1); none for a kind no affix carries.
	[[nodiscard]] constexpr effect_trigger affix_trigger_of(item_effect kind)
	{
		if (!is_affix_effect_kind(kind))
		{
			return effect_trigger::none;
		}
		if (kind == item_effect::mana_save)
		{
			return effect_trigger::on_cast;
		}
		if (kind == item_effect::poison_on_hit)
		{
			return effect_trigger::on_attack;
		}
		return effect_trigger::on_equip;
	}

	// The classes this kind acts on (E.1), as affix_item_class bits: an affix admitting any other class is a fault.
	[[nodiscard]] constexpr int affix_kind_classes(item_effect kind)
	{
		constexpr int melee = static_cast<int>(affix_item_class::weapon);
		constexpr int ranged = static_cast<int>(affix_item_class::ranged);
		constexpr int armor = static_cast<int>(affix_item_class::armor);
		constexpr int shield = static_cast<int>(affix_item_class::shield);
		constexpr int boots = static_cast<int>(affix_item_class::boots);
		switch (kind)
		{
		case item_effect::damage_to_mana: // user, 2026-11-04: boots may carry it, as in 1999
		case item_effect::health_recovery_percent:
		case item_effect::mana_recovery_percent:
		case item_effect::stamina_recovery_percent:
			return armor | shield | boots;
		case item_effect::poison_on_hit:
			return melee; // user, 2026-11-03: melee only; a bow's poison is an arrow effect
		case item_effect::mana_save:
		case item_effect::critical_damage_bonus:
		case item_effect::weapon_damage_bonus:
		case item_effect::weapon_damage_dice_sides:
		case item_effect::critical_strike_capacity:
		case item_effect::attack_speed_percent:
			return melee | ranged;
		case item_effect::physical_absorb_location:
			return armor; // G.7: never a shield or a cape
		case item_effect::dodge_bonus:
			return armor | shield; // G.3: 1999 counted evasion on a shield
		case item_effect::defense_bonus:
		case item_effect::defense_percent_bonus:
			return armor | shield;
		case item_effect::block_chance_bonus:
		case item_effect::block_chance_percent_bonus:
			return shield;
		case item_effect::hit_ratio_bonus:
		case item_effect::physical_absorb:
		case item_effect::magic_absorb: // HB-0488: the element absorbs fit every class, as physical absorb does
		case item_effect::earth_absorb:
		case item_effect::lightning_absorb:
		case item_effect::fire_absorb:
		case item_effect::ice_absorb:
		case item_effect::durability_percent:
			return affix_item_class_all;
		default:
			return 0;
		}
	}

	// The class of an item definition (E.2; user, 2026-11-03): a weapon, ranged when it names an ammo sub-type; a
	// shield (armor, sub shield); any other armor not worn at the neck (the pendants are jewellery). Anything that
	// stacks is never affixable. Boots (sub-type) are their own class.
	[[nodiscard]] constexpr affix_item_class affix_item_class_of(int type, int sub_type, int position, int max_stack,
	                                                             int ammo_sub_type)
	{
		if (max_stack != 1)
		{
			return affix_item_class::none;
		}
		if (is_ranged_weapon(type, ammo_sub_type))
		{
			return affix_item_class::ranged;
		}
		if (sub_type == static_cast<int>(item_sub_type::boots))
		{
			return affix_item_class::boots; // armor type or clothing alike (H.3.2); shoes stay unaffixable
		}
		if (type == static_cast<int>(item_type::weapon))
		{
			return affix_item_class::weapon;
		}
		if (type != static_cast<int>(item_type::armor))
		{
			return affix_item_class::none;
		}
		if (sub_type == static_cast<int>(item_sub_type::shield))
		{
			return affix_item_class::shield;
		}
		if (position == static_cast<int>(equip_position::neck))
		{
			return affix_item_class::none;
		}
		return affix_item_class::armor;
	}

	// Whether an affix's class bits admit an item of this class.
	[[nodiscard]] constexpr bool affix_admits(int item_classes, affix_item_class item_class)
	{
		return item_class != affix_item_class::none && (item_classes & static_cast<int>(item_class)) != 0;
	}

	// G.7: an effect that acts where a blow lands (Absorption) needs a piece a blow can land on.
	[[nodiscard]] constexpr bool effect_needs_hit_location(int kind)
	{
		return kind == static_cast<int>(item_effect::physical_absorb_location);
	}

	// G.7: whether a piece guards an armour location (a cape guards none; a shield's own location is no armour).
	[[nodiscard]] constexpr bool has_armor_hit_location(int position, int sub_type)
	{
		const std::optional<hit_location> location = hit_location_of(static_cast<equip_position>(position), sub_type);
		return location.has_value() && *location != hit_location::shield;
	}

	// A copy's affix as it is stored (player_items / ground_items / buyback_history): the affix it rolled, nothing
	// else. Its values are the affix row's, so editing the affix moves every copy (F.3, D10).
	struct item_affix_roll
	{
		int affix_id = no_affix;

		[[nodiscard]] bool operator==(const item_affix_roll&) const = default;
	};

	// An authored roll_chance or proc_chance fraction (0..1) as ten-thousandths, rounded to nearest and clamped.
	[[nodiscard]] inline int affix_roll_chance_ticks(double fraction)
	{
		const long long ticks = std::llround(fraction * affix_roll_chance_scale);
		return static_cast<int>(std::clamp<long long>(ticks, 0, affix_roll_chance_scale));
	}

	// A copy's value for price (D11): value x multiplier / 100 + flat, saturated to int, never below 0.
	[[nodiscard]] constexpr int affix_copy_value(int value, int multiplier_pct, int flat)
	{
		const std::int64_t scaled = static_cast<std::int64_t>(std::max(0, value)) * std::max(0, multiplier_pct) /
		                                percent_whole +
		                            std::max(0, flat);
		return static_cast<int>(std::min<std::int64_t>(scaled, std::numeric_limits<int>::max()));
	}

	// A copy's max durability under durability_percent (D12): type max x (100 + pct) / 100, floor, within a u16;
	// 0 (indestructible) stays 0.
	[[nodiscard]] constexpr int affix_max_durability(int type_max, int percent)
	{
		if (type_max <= 0)
		{
			return 0;
		}
		constexpr std::int64_t wire_max = std::numeric_limits<std::uint16_t>::max();
		const std::int64_t scaled = static_cast<std::int64_t>(type_max) * (percent_whole + std::max(0, percent)) /
		                            percent_whole;
		return static_cast<int>(std::clamp<std::int64_t>(scaled, 1, wire_max));
	}

	// One effect a copy carries, as the durability rule reads it: its kind and its value_min.
	struct carried_effect
	{
		int kind = 0; // game::item_effect
		int value = 0;
	};
	// D12, the one rule for every copy and the items cache: the authored maximum raised by the sum of every
	// durability_percent effect carried (a type's slots, then an affix's row).
	[[nodiscard]] constexpr int copy_max_durability(int base_max, std::span<const carried_effect> effects)
	{
		int percent = 0;
		for (const carried_effect& effect : effects)
		{
			if (effect.kind == static_cast<int>(item_effect::durability_percent))
			{
				percent += effect.value;
			}
		}
		return affix_max_durability(base_max, percent);
	}

	// G.7: the most absorb one hit location reaches from physical_absorb_location (1999 capped each at 80).
	inline constexpr int location_absorb_cap = 80;

	// The highest Agile haste (100% would be no swing).
	inline constexpr int affix_haste_max = percent_whole - 1;

	// Poisonous (E.8, F.9): its effect's lifetime_seconds as a status duration in ms, computed wide, held in an int.
	inline constexpr std::int64_t poison_ms_per_second = 1000;
	inline constexpr int poison_seconds_max = static_cast<int>(std::numeric_limits<int>::max() / poison_ms_per_second);
	[[nodiscard]] constexpr int poison_duration_ms(int seconds)
	{
		const std::int64_t ms = static_cast<std::int64_t>(seconds) * poison_ms_per_second;
		return static_cast<int>(std::clamp<std::int64_t>(ms, 0, std::numeric_limits<int>::max()));
	}

	// Agile (E.7): a full swing shortened by haste_pct, never below floor_ms; melee swings and bow shots alike.
	[[nodiscard]] constexpr int hasted_swing_ms(int swing_ms, int haste_pct, int floor_ms)
	{
		const int haste = std::clamp(haste_pct, 0, percent_whole);
		if (haste == 0)
		{
			return swing_ms;
		}
		const std::int64_t hasted = static_cast<std::int64_t>(swing_ms) * (percent_whole - haste) / percent_whole;
		return std::max(std::min(floor_ms, swing_ms), static_cast<int>(hasted));
	}

	// Whether an affix tints a copy of this class: weapons only, melee or ranged, as in 1999 (user, 2026-11-03);
	// armour and shields keep their own colour whatever the affix.
	[[nodiscard]] constexpr bool affix_tints(affix_item_class item_class)
	{
		return item_class == affix_item_class::weapon || item_class == affix_item_class::ranged;
	}

	// The colour a copy shows (plan sect. 9): the dye, else the affix's tint on a weapon, else the type's;
	// 0 = untinted.
	[[nodiscard]] constexpr int affix_color_of(int dye, int affix_color, int type_color, affix_item_class item_class)
	{
		if (dye != 0)
		{
			return dye;
		}
		if (affix_color != 0 && affix_tints(item_class))
		{
			return affix_color;
		}
		return type_color;
	}

	// A weapon's damage roll range: weapon_damage_bonus on both ends (E.9), and weapon_damage_dice_sides on the max
	// only, once per die (G.6: 1999 added sides to each of the weapon's damage_dice); never below 0.
	struct affix_damage_range
	{
		int min = 0;
		int max = 0;
	};
	[[nodiscard]] constexpr affix_damage_range affixed_damage_range(int damage_min, int damage_max, int bonus,
	                                                                int dice_sides = 0,
	                                                                int damage_dice = single_damage_die)
	{
		const std::int64_t raised =
			static_cast<std::int64_t>(damage_max) + bonus +
			static_cast<std::int64_t>(std::max(0, dice_sides)) * std::max(single_damage_die, damage_dice);
		const int max = static_cast<int>(std::clamp<std::int64_t>(raised, 0, std::numeric_limits<int>::max()));
		return {.min = std::max(0, damage_min + bonus), .max = max};
	}

	// A weapon's roll as 1999 dice (user, 2026-11-04: "Exact 1999"): `dice` dice of `sides` each plus `flat`; one die
	// carries `extra_sides` more so an indivisible span still ends exactly at max. dice * 1 + flat == min.
	struct damage_dice_shape
	{
		int dice = single_damage_die;
		int sides = 1;
		int flat = 0;
		int extra_sides = 0;
	};
	[[nodiscard]] constexpr damage_dice_shape make_damage_dice_shape(int damage_min, int damage_max, int damage_dice)
	{
		const int dice = std::max(single_damage_die, damage_dice);
		const int span = std::max(0, damage_max - damage_min);
		return {.dice = dice, .sides = span / dice + 1, .flat = damage_min - dice, .extra_sides = span % dice};
	}

	// Rolls the shape: the sum of its dice (each 1..sides, the first widened by extra_sides) plus flat.
	template <typename roller>
	[[nodiscard]] int roll_damage_dice(roller& rolls, const damage_dice_shape& shape)
	{
		int total = shape.flat;
		for (int die = 0; die < shape.dice; ++die)
		{
			total += rolls.range(1, shape.sides + (die == 0 ? shape.extra_sides : 0));
		}
		return total;
	}

	// 1999's bare-hand blow: one die of full STR / str_per_side sides (at least the floor), a roll under the floor
	// becomes the floor; no STR multiplier.
	template <typename roller>
	[[nodiscard]] int roll_hand_damage(roller& rolls, int strength, int str_per_side, int floor)
	{
		const int sides = std::max(floor, std::max(0, strength) / std::max(1, str_per_side));
		return sides >= 1 ? std::max(floor, rolls.range(1, sides)) : floor;
	}

	// 1999's melee STR multiplier: 1 + STR * per_point (STR / 500 = 0.002 per point), over the full STR.
	[[nodiscard]] constexpr double melee_str_multiplier(int strength, double per_point)
	{
		return 1.0 + static_cast<double>(std::max(0, strength)) * per_point;
	}

} // namespace hb::shared::game
