#pragma once

#include "shared/game/item.h"
#include "shared/net/protocol.h"

namespace hb::shared::game
{

	// WHICH MASTERY A SWING USES (HB-0774): one pure rule so the server (hit ratio, training, the critical and dash gate) and the
	// client (critical cursor, HUD count, dash) never disagree. Inputs are plain item fields.

	// masteries id 0: an unarmed swing, and the fallback when nothing worn trains one.
	inline constexpr int hand_to_hand_mastery_id = 0;

	// The fields of one worn item the rule reads.
	struct swing_item
	{
		bool held = false;       // false: nothing is wielded
		int item_type = 0;       // items.item_type
		int damage_max = 0;      // items.damage_max
		int mastery_id = 0;      // items.mastery_id; mastery_not_applicable (-1) for none
		bool ranged = false;     // is_ranged_weapon(item_type, ammo_sub_type)
		bool broken = false;     // max_durability > 0 and current_durability == 0
	};

	// Whether this worn item is the one a swing trains. A ranged weapon only when it is drawn (`bow_drawn`: any stance
	// but peace - in peace a bow swings as bare hands); otherwise a melee weapon with damage. Never a broken item.
	[[nodiscard]] constexpr bool trains_swing(const swing_item& item, bool bow_drawn)
	{
		if (!item.held || item.broken)
		{
			return false;
		}
		if (item.ranged)
		{
			return bow_drawn;
		}
		return item.item_type == static_cast<int>(item_type::weapon) && item.damage_max > 0;
	}

	// The mastery a swing with `item` trains and reads for its hit ratio and critical and dash gate: the item's own
	// mastery_id (-1 included: such an item never reaches full mastery), else Hand to hand.
	[[nodiscard]] constexpr int swing_mastery_id(const swing_item& item, bool bow_drawn)
	{
		return trains_swing(item, bow_drawn) ? item.mastery_id : hand_to_hand_mastery_id;
	}

	// A critical strike and a dash are only awarded at 100% mastery in the swing's skill (user rulings, 2026-10-29).
	[[nodiscard]] constexpr bool special_attack_mastery_full(int mastery_value)
	{
		return mastery_value >= static_cast<int>(hb::shared::net::mastery_max);
	}

} // namespace hb::shared::game
