#pragma once

#include "shared/game/item.h"

#include <algorithm>
#include <cstdint>

namespace hb::shared::game
{

	// WHAT WORN GEAR DOES TO A CAST (HB-0388): the hand rule, mana save and the magic damage bonus, shared so the
	// client greys the book and quotes the cost exactly as the server decides. The walk over the bag is the caller's.

	// --- the hand rule (spells.requires_wand; 1999 Game.cpp:17586-17594) ---

	// What the worn items put in the caster's hands, folded one worn item at a time. A broken item still fills its
	// hand, so durability is not an input.
	struct casting_hands
	{
		bool left_held = false;           // anything in the left hand (a shield)
		bool two_hand_held = false;       // anything held in both hands (a bow, a two-handed weapon)
		bool right_held_non_wand = false; // the weapon hand holds something other than a wand
	};

	// Folds one EQUIPPED item (its equip_position and item_sub_type codes) into the hands.
	[[nodiscard]] constexpr casting_hands add_worn_to_hands(casting_hands hands, int equip_position_code,
	                                                        int item_sub_type_code)
	{
		const auto position = static_cast<equip_position>(equip_position_code);
		const bool wand_family = item_sub_type_code == static_cast<int>(item_sub_type::wand);
		// A battle staff (a wand-family two-hander, HB-0630) is the wand in hand: it casts like one. Every other
		// two-hander or bow still ties up the hands.
		if (position == equip_position::two_hand && wand_family)
		{
			return hands;
		}
		if (occupies_both_hands(position))
		{
			hands.two_hand_held = true;
			return hands;
		}
		switch (position)
		{
		case equip_position::left_hand:
			hands.left_held = true;
			break;
		case equip_position::right_hand:
			hands.right_held_non_wand =
				hands.right_held_non_wand || !wand_family;
			break;
		default:
			break; // armour, jewellery and the rest leave the hands free
		}
		return hands;
	}

	// May a requires_wand spell be cast? Only with free hands, or a wand alone in the weapon hand.
	[[nodiscard]] constexpr bool hands_free_to_cast(const casting_hands& hands)
	{
		return !hands.left_held && !hands.two_hand_held && !hands.right_held_non_wand;
	}

	// --- the on_cast item effects: mana save and the magic damage bonus ---

	// An item_effects row as these rules read it: kind, trigger and its value (value_min; a fixed value has min = max).
	[[nodiscard]] constexpr bool is_on_cast_effect(int kind, int trigger, item_effect wanted)
	{
		return trigger == static_cast<int>(effect_trigger::on_cast) && kind == static_cast<int>(wanted);
	}

	// MANA SAVE (item_effect::mana_save). The 1999 rule (Game.cpp CalcTotalItemEffect :32620 / :32653): every
	// equipped item's save sums, capped at 80%.
	inline constexpr int mana_save_pct_none = 0;
	// The whole cost; a save is a percentage of it.
	inline constexpr int mana_save_pct_whole = 100;
	// 1999's cap on the summed save ("MS max = 80%"), so stacked gear never makes a spell free.
	inline constexpr int mana_save_pct_cap = 80;
	// A saved cost never drops below one mana (1999 :17693), unless the spell was free to begin with.
	inline constexpr int mana_saved_cost_floor = 1;

	// The running save plus one effect's, clamped to [0, cap]; the effect's own value is clamped to [0, 100] first.
	[[nodiscard]] constexpr int add_mana_save_pct(int running, int effect_pct)
	{
		return std::clamp(running + std::clamp(effect_pct, mana_save_pct_none, mana_save_pct_whole),
		                  mana_save_pct_none, mana_save_pct_cap);
	}

	// The mana a cast costs under a save: the remaining share, rounded down (1999 truncates it), floored at one for a
	// spell that costs anything. Integer math where 1999 used doubles, so client and server can never disagree.
	[[nodiscard]] constexpr int mana_cost_after_save(int base_cost, int save_pct)
	{
		if (base_cost <= 0)
		{
			return std::max(0, base_cost);
		}
		const int save = std::clamp(save_pct, mana_save_pct_none, mana_save_pct_cap);
		if (save == mana_save_pct_none)
		{
			return base_cost;
		}
		const std::int64_t kept =
			static_cast<std::int64_t>(base_cost) * (mana_save_pct_whole - save) / mana_save_pct_whole;
		return std::max(mana_saved_cost_floor, static_cast<int>(kept));
	}

	// THE MAGIC DAMAGE BONUS (item_effect::magic_damage_bonus): the extra percent of a spell's damage (15 = x1.15). A
	// factor, so several compose as a product, as the caster's status output factors do.
	inline constexpr double magic_damage_factor_normal = 1.0;
	inline constexpr double magic_damage_percent_whole = 100.0;

	// One effect's factor; a negative authored percent reads as none, since a bonus never takes damage away.
	[[nodiscard]] constexpr double magic_damage_bonus_factor(int bonus_pct)
	{
		return magic_damage_factor_normal + static_cast<double>(std::max(0, bonus_pct)) / magic_damage_percent_whole;
	}

	// THE MAGIC DAMAGE PENALTY (item_effect::magic_damage_penalty): the percent of a spell's damage the wearer loses
	// (10 = x0.90). Composes into the same product as the bonus; a percent past 100 reads as 100, never negative.
	[[nodiscard]] constexpr double magic_damage_penalty_factor(int penalty_pct)
	{
		const int clamped = std::clamp(penalty_pct, 0, static_cast<int>(magic_damage_percent_whole));
		return magic_damage_factor_normal - static_cast<double>(clamped) / magic_damage_percent_whole;
	}

} // namespace hb::shared::game
