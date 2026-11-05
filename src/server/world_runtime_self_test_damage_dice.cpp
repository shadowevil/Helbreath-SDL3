#include "world_runtime.h"

#include "shared/game/affix.h"
#include "shared/util/rng.h"
#include "shared/util/self_test.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <nlohmann/json.hpp>

// HB-0873: weapon damage as 1999 dice (XdY+Z) and the melee STR multiplier 1 + STR / 500. Debug builds only. Member
// declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	bool world_runtime::self_test_damage_dice()
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		// 1. THE SHAPE, from the authored min / max / dice (checked against the items rows on 2026-11-04).
		struct shape_case
		{
			int min = 0;
			int max = 0;
			int dice = 0;
			int sides = 0;
			int flat = 0;
		};
		constexpr std::array<shape_case, 3> cases{{{3, 21, 3, 7, 0},    // hammer 3d7+0
		                                           {5, 25, 2, 11, 3},   // giant sword 2d11+3
		                                           {6, 30, 4, 7, 2}}};  // demon slayer 4d7+2
		bool shapes_match = true;
		for (const shape_case& one : cases)
		{
			const game::damage_dice_shape shape = game::make_damage_dice_shape(one.min, one.max, one.dice);
			shapes_match = shapes_match && shape.dice == one.dice && shape.sides == one.sides &&
			               shape.flat == one.flat && shape.extra_sides == 0;
		}
		constexpr int odd_min = 4;
		constexpr int odd_max = 12;
		constexpr int odd_dice = 3;
		constexpr int odd_seed = 873;
		constexpr int odd_rolls = 2000;
		const game::damage_dice_shape odd = game::make_damage_dice_shape(odd_min, odd_max, odd_dice);
		hb::shared::util::rng odd_rng(odd_seed);
		bool odd_inside = true;
		bool odd_low = false;
		bool odd_high = false;
		for (int roll = 0; roll < odd_rolls; ++roll)
		{
			const int value = game::roll_damage_dice(odd_rng, odd);
			odd_inside = odd_inside && value >= odd_min && value <= odd_max;
			odd_low = odd_low || value == odd_min;
			odd_high = odd_high || value == odd_max;
		}
		const game::damage_dice_shape zero_dice = game::make_damage_dice_shape(odd_min, odd_max, 0);
		const game::damage_dice_shape fixed = game::make_damage_dice_shape(odd_min, odd_min, odd_dice);
		hb::shared::util::rng fixed_rng(odd_seed);
		check(shapes_match && odd_inside && odd_low && odd_high && zero_dice.dice == 1 &&
		          game::roll_damage_dice(fixed_rng, fixed) == odd_min,
		      "damage dice: hammer 3d7+0, giant sword 2d11+3, demon slayer 4d7+2; an indivisible span keeps min..max; "
		      "0 dice rolls as 1; a degenerate span rolls its value");

		// 2. A 3-DICE WEAPON (3..21): inside the range, both ends reached, the middle far likelier than an end.
		constexpr int ham_min = 3;
		constexpr int ham_max = 21;
		constexpr int ham_dice = 3;
		constexpr int ham_mid = 12;
		constexpr int ham_rolls = 20000;
		constexpr int ham_seed = 1999;
		constexpr int end_ratio = 4; // 3d7: the middle is ~ 11% of rolls, an end ~ 0.3%
		const game::damage_dice_shape hammer = game::make_damage_dice_shape(ham_min, ham_max, ham_dice);
		hb::shared::util::rng hammer_rng(ham_seed);
		std::array<int, ham_max + 1> seen{};
		bool hammer_inside = true;
		for (int roll = 0; roll < ham_rolls; ++roll)
		{
			const int value = game::roll_damage_dice(hammer_rng, hammer);
			hammer_inside = hammer_inside && value >= ham_min && value <= ham_max;
			if (value >= 0 && value <= ham_max)
			{
				++seen[static_cast<std::size_t>(value)];
			}
		}
		check(hammer_inside && seen[ham_min] > 0 && seen[ham_max] > 0 &&
		          seen[ham_mid] > end_ratio * seen[ham_min] && seen[ham_mid] > end_ratio * seen[ham_max],
		      std::format("damage dice: 3..21 on 3 dice stays inside, hits both ends ({} / {}) and peaks in the middle "
		                  "({})",
		                  seen[ham_min], seen[ham_max], seen[ham_mid]));

		// 3. THE MELEE MULTIPLIER at the seeded per-point value: STR 72 is 1 + 72 / 500.
		constexpr int sample_str = 72;
		constexpr double expected = 1.144;
		constexpr double tolerance = 1e-9;
		const double per_point = build_world_config(nlohmann::json::object()).combat.str_damage_per_point;
		check(std::abs(game::melee_str_multiplier(sample_str, per_point) - expected) < tolerance,
		      "damage dice: the melee multiplier at STR 72 is 1.144 (1999's STR / 500)");
		// 4. BARE HANDS (1999): one die of STR / 12 sides, no multiplier, a floor of 1.
		constexpr int hand_str = 72;
		constexpr int hand_sides = 6;
		constexpr int hand_rolls = 600;
		constexpr int weak_str = 5;
		const combat_config hand_defaults = build_world_config(nlohmann::json::object()).combat;
		hb::shared::util::rng hand_rng(ham_seed);
		bool hand_inside = true;
		std::array<bool, hand_sides + 1> hand_seen{};
		for (int roll = 0; roll < hand_rolls; ++roll)
		{
			const int value = game::roll_hand_damage(hand_rng, hand_str, hand_defaults.hand_str_per_damage_side,
			                                         hand_defaults.hand_damage_floor);
			hand_inside = hand_inside && value >= 1 && value <= hand_sides;
			if (value >= 1 && value <= hand_sides)
			{
				hand_seen[static_cast<std::size_t>(value)] = true;
			}
		}
		bool hand_full = true;
		for (int face = 1; face <= hand_sides; ++face)
		{
			hand_full = hand_full && hand_seen[static_cast<std::size_t>(face)];
		}
		check(hand_inside && hand_full && hand_defaults.hand_str_per_damage_side == 12 &&
		          game::roll_hand_damage(hand_rng, weak_str, hand_defaults.hand_str_per_damage_side,
		                                 hand_defaults.hand_damage_floor) == hand_defaults.hand_damage_floor,
		      "damage dice: bare hands at STR 72 roll 1..6 with no multiplier, and STR 5 deals the floor of 1");
		return check.ok();
	}

} // namespace hb::server

#endif // DEF_CLAUDE_TESTING
