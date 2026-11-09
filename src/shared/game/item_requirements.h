#pragma once

#include "shared/game/item.h"
#include "shared/game/ranged_attack.h"
#include "shared/game/swing_mastery.h"
#include "shared/net/protocol.h"

#include <algorithm>
#include <cstdint>

namespace hb::shared::game
{

	// ITEM REQUIREMENTS AND THE FULL SWING (HB-0775, item_requirements_contract.md sect. 2): one rule the server
	// enforces and the client pre-checks and animates with. Inputs are plain fields.

	// The stats a requirement reads. Full = base + gear + status (full_stats); every check takes the full value.
	struct requirement_stats
	{
		int level = 0;
		int strength = 0;
		int vitality = 0;
		int dexterity = 0;
		int intelligence = 0;
		int magic = 0;
		int spirit = 0;
		int agility = 0;
	};

	// HB-0776: adds a stat-bonus item effect's value to a gear sum; false for any other kind. The server and the client
	// fold worn effects through this one switch.
	constexpr bool add_stat_bonus(requirement_stats& gear, item_effect kind, int value)
	{
		switch (kind)
		{
		case item_effect::strength_bonus:
			gear.strength += value;
			return true;
		case item_effect::vitality_bonus:
			gear.vitality += value;
			return true;
		case item_effect::dexterity_bonus:
			gear.dexterity += value;
			return true;
		case item_effect::intelligence_bonus:
			gear.intelligence += value;
			return true;
		case item_effect::magic_bonus:
			gear.magic += value;
			return true;
		case item_effect::spirit_bonus:
			gear.spirit += value;
			return true;
		case item_effect::agility_bonus:
			gear.agility += value;
			return true;
		default:
			return false;
		}
	}

	[[nodiscard]] constexpr requirement_stats full_stats(const requirement_stats& base, const requirement_stats& gear,
	                                                     const requirement_stats& status)
	{
		return {.level = base.level + gear.level + status.level,
		        .strength = base.strength + gear.strength + status.strength,
		        .vitality = base.vitality + gear.vitality + status.vitality,
		        .dexterity = base.dexterity + gear.dexterity + status.dexterity,
		        .intelligence = base.intelligence + gear.intelligence + status.intelligence,
		        .magic = base.magic + gear.magic + status.magic,
		        .spirit = base.spirit + gear.spirit + status.spirit,
		        .agility = base.agility + gear.agility + status.agility};
	}

	// One item's requirements (items.required_*; 0 = none) and whether it swings as a melee weapon (is_melee_weapon).
	struct item_requirements
	{
		int level = 0;
		int strength = 0;
		int vitality = 0;
		int dexterity = 0;
		int intelligence = 0;
		int magic = 0;
		int spirit = 0;
		int agility = 0;
		bool melee = false;
	};

	// Which requirement failed, in check order. Wire values: the client maps each to its lang.json line.
	enum class requirement_kind : std::uint8_t
	{
		none = 0,
		level = 1,
		strength = 2,
		dexterity = 3,
		spirit = 4,
		agility = 5,
		vitality = 6,
		intelligence = 7,
		magic = 8,
	};

	// The first unmet requirement and the value it needs (a melee weapon's STR: its equip minimum); none = met.
	struct requirement_check
	{
		requirement_kind unmet = requirement_kind::none;
		int required = 0;

		[[nodiscard]] constexpr bool met() const
		{
			return unmet == requirement_kind::none;
		}
	};

	// A melee weapon is the swing pick's: a damaging, non-ranged weapon, whether or not it is held or broken.
	[[nodiscard]] constexpr bool is_melee_weapon(const swing_item& item)
	{
		swing_item worn = item;
		worn.held = true;
		worn.broken = false;
		return !worn.ranged && trains_swing(worn, false);
	}

	// The swing rule's view of any item row carrying item_type, damage_max, mastery_id and ammo_sub_type (the server's
	// item_definition, the client's item_cache_row); the callers skip a broken item before asking.
	template <typename row_type>
	[[nodiscard]] constexpr swing_item swing_item_of(const row_type& row, bool broken)
	{
		return {.held = true,
		        .item_type = static_cast<int>(row.item_type),
		        .damage_max = static_cast<int>(row.damage_max),
		        .mastery_id = static_cast<int>(row.mastery_id),
		        .ranged = is_ranged_weapon(static_cast<int>(row.item_type), static_cast<int>(row.ammo_sub_type)),
		        .broken = broken};
	}

	// A magic wand: sub-type wand worn in the right hand (a battle staff is a wand worn two-handed and IS melee).
	[[nodiscard]] constexpr bool is_magic_wand(int sub_type, int position)
	{
		return sub_type == static_cast<int>(item_sub_type::wand) &&
		       position == static_cast<int>(equip_position::right_hand);
	}

	// The requirement rule's view of any item row carrying the eight required_* fields, item_sub_type, equip_position
	// and the swing fields above. A magic wand is never a melee weapon: its STR is a hard requirement (user, 2026-10-29).
	template <typename row_type>
	[[nodiscard]] constexpr item_requirements requirements_of(const row_type& row)
	{
		const bool wand = is_magic_wand(static_cast<int>(row.item_sub_type), static_cast<int>(row.equip_position));
		return {.level = static_cast<int>(row.required_level),
		        .strength = static_cast<int>(row.required_str),
		        .vitality = static_cast<int>(row.required_vit),
		        .dexterity = static_cast<int>(row.required_dex),
		        .intelligence = static_cast<int>(row.required_int),
		        .magic = static_cast<int>(row.required_mag),
		        .spirit = static_cast<int>(row.required_spi),
		        .agility = static_cast<int>(row.required_agi),
		        .melee = !wand && is_melee_weapon(swing_item_of(row, false))};
	}

	// 10 is the minimum a stat can be, so a requirement of 10 or less is hidden and never applies (user, 2026-10-29:
	// "10 is the minimum"). Level counts from 1, so any positive level requirement applies.
	[[nodiscard]] constexpr bool stat_requirement_applies(int required)
	{
		return required > hb::shared::net::character_stat_base;
	}

	inline constexpr int full_swing_strength_divisor = 2; // a melee weapon equips at half its STR requirement

	// A melee weapon is equippable at half its STR requirement, rounded up, never below the starting stat; 0 = none.
	[[nodiscard]] constexpr int melee_equip_min_strength(int required_str)
	{
		if (!stat_requirement_applies(required_str))
		{
			return 0;
		}
		const int half = (required_str + full_swing_strength_divisor - 1) / full_swing_strength_divisor;
		return std::max(half, hb::shared::net::character_stat_base);
	}

	// The STR the equip gate asks of this item: the melee minimum for a melee weapon, else the requirement itself.
	[[nodiscard]] constexpr int equip_strength_of(const item_requirements& item)
	{
		if (item.melee)
		{
			return melee_equip_min_strength(item.strength);
		}
		return stat_requirement_applies(item.strength) ? item.strength : 0;
	}

	// The first unmet requirement, checked level -> STR -> VIT -> DEX -> INT -> MAG -> SPI -> AGI against FULL stats.
	[[nodiscard]] constexpr requirement_check check_requirements(const requirement_stats& stats,
	                                                             const item_requirements& item)
	{
		if (item.level > 0 && stats.level < item.level)
		{
			return {.unmet = requirement_kind::level, .required = item.level};
		}
		const int equip_strength = equip_strength_of(item);
		if (equip_strength > 0 && stats.strength < equip_strength)
		{
			return {.unmet = requirement_kind::strength, .required = equip_strength};
		}
		const auto unmet_stat = [](int stat, int required)
		{
			return stat_requirement_applies(required) && stat < required;
		};
		if (unmet_stat(stats.vitality, item.vitality))
		{
			return {.unmet = requirement_kind::vitality, .required = item.vitality};
		}
		if (unmet_stat(stats.dexterity, item.dexterity))
		{
			return {.unmet = requirement_kind::dexterity, .required = item.dexterity};
		}
		if (unmet_stat(stats.intelligence, item.intelligence))
		{
			return {.unmet = requirement_kind::intelligence, .required = item.intelligence};
		}
		if (unmet_stat(stats.magic, item.magic))
		{
			return {.unmet = requirement_kind::magic, .required = item.magic};
		}
		if (unmet_stat(stats.spirit, item.spirit))
		{
			return {.unmet = requirement_kind::spirit, .required = item.spirit};
		}
		if (unmet_stat(stats.agility, item.agility))
		{
			return {.unmet = requirement_kind::agility, .required = item.agility};
		}
		return {};
	}

	// The equip refusal (action_notice) a failed requirement is answered with; none = met.
	[[nodiscard]] constexpr hb::shared::net::notice_code equip_notice_of(requirement_kind kind)
	{
		using hb::shared::net::notice_code;
		switch (kind)
		{
		case requirement_kind::level:
			return notice_code::equip_requires_level;
		case requirement_kind::strength:
			return notice_code::equip_requires_str;
		case requirement_kind::dexterity:
			return notice_code::equip_requires_dex;
		case requirement_kind::spirit:
			return notice_code::equip_requires_spi;
		case requirement_kind::agility:
			return notice_code::equip_requires_agi;
		case requirement_kind::vitality:
			return notice_code::equip_requires_vit;
		case requirement_kind::intelligence:
			return notice_code::equip_requires_int;
		case requirement_kind::magic:
			return notice_code::equip_requires_mag;
		case requirement_kind::none:
			break;
		}
		return notice_code::none;
	}

	// --- the full swing (melee only) ---

	inline constexpr int full_swing_slowest_pct_default = 50; // combat.full_swing.slowest_pct (user, 2026-10-29)
	inline constexpr double round_half_up = 0.5;              // the percent is whole, so every side agrees on it

	// How much slower than a full swing this STR swings `item`, in whole percent (0 = a full swing): the slowest
	// percent at the equip minimum, 0 at STR >= the requirement, linear between and rounded. Not melee: 0. Full
	// STR is never capped (gear may pass the per-stat cap), and past the requirement the swing is simply full.
	[[nodiscard]] constexpr int swing_slow_pct(int full_strength, const item_requirements& item, int slowest_pct)
	{
		const int slowest = std::clamp(slowest_pct, 0, percent_whole);
		const int minimum = melee_equip_min_strength(item.strength);
		if (!item.melee || minimum == 0 || full_strength >= item.strength)
		{
			return 0;
		}
		if (full_strength <= minimum)
		{
			return slowest;
		}
		// minimum < full_strength < required, so the span is positive
		const double span = static_cast<double>(item.strength - minimum);
		const double short_by = static_cast<double>(item.strength - full_strength);
		return static_cast<int>(slowest * short_by / span + round_half_up);
	}

	// swing_slow_fraction: the slow percent as k (0.5 = +50%).
	[[nodiscard]] constexpr double swing_slow_fraction(int slow_pct)
	{
		return static_cast<double>(std::clamp(slow_pct, 0, percent_whole)) / percent_whole;
	}

	// One swing's timing, in the unit the full swing is given in (ms or seconds). All the extra goes into the wind-up:
	// total = S x (1 + k), impact = f x S + k x S, and the follow-through stays (1 - f) x S. The art plays the frames
	// before the impact frame slower. At k = 0 both are exactly f x S and S.
	struct swing_timing
	{
		double impact = 0.0;
		double total = 0.0;
	};

	[[nodiscard]] constexpr swing_timing wind_up_timing(double full_swing, double impact_fraction, int slow_pct)
	{
		const double slow = swing_slow_fraction(slow_pct);
		return {.impact = impact_fraction * full_swing + slow * full_swing, .total = full_swing + slow * full_swing};
	}

} // namespace hb::shared::game
