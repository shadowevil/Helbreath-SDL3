#include "combat_resolve.h"

#include "shared/game/affix.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <utility>

namespace hb::server
{

	namespace
	{
		namespace game = hb::shared::game;

		constexpr int lowest_dodge = 1;
		constexpr int midpoint_halves = 2;    // (floor + cut) / 2

		[[nodiscard]] constexpr std::size_t index_of(game::hit_location location)
		{
			return static_cast<std::size_t>(location);
		}

		// value x percent / 100, floored, in 64 bits so a large authored value cannot overflow.
		[[nodiscard]] int percent_of(int value, int percent)
		{
			return static_cast<int>(static_cast<std::int64_t>(value) * percent / game::percent_whole);
		}

		// G.7: the location absorb at a location, capped
		[[nodiscard]] int location_absorb_at(const defender_profile& defender, game::hit_location location)
		{
			return std::min(game::location_absorb_cap, std::max(0, defender.absorb_location[index_of(location)]));
		}

		// G.7: true when every location the roll covers absorbs alike, so the drawn location cannot matter
		[[nodiscard]] bool uniform_location_absorb(const defender_profile& defender)
		{
			const int body = location_absorb_at(defender, game::hit_location::body);
			for (std::size_t index = 0; index < game::hit_location_count; ++index)
			{
				const auto location = static_cast<game::hit_location>(index);
				if (location == game::hit_location::shield && !defender.shield_worn)
				{
					continue;
				}
				if (location_absorb_at(defender, location) != body)
				{
					return false;
				}
			}
			return true;
		}
	}

	int hit_chance_pct(const physical_rules& rules, int hit_ratio, int dodge, bool from_behind)
	{
		const int divisor = std::max(1, rules.behind_dodge_divisor);
		const int facing_dodge = std::max(lowest_dodge, from_behind ? dodge / divisor : dodge);
		const std::int64_t chance =
			static_cast<std::int64_t>(std::max(0, hit_ratio)) * rules.ratio_scale / facing_dodge;
		return static_cast<int>(std::clamp<std::int64_t>(chance, rules.chance_min_pct, rules.chance_max_pct));
	}

	int critical_flat_of(const physical_rules& rules, int level)
	{
		const int by_level = rules.critical_flat_level_divisor > 0 ? level / rules.critical_flat_level_divisor : 0;
		return std::max(rules.critical_flat_min, by_level);
	}

	int critical_damage(const attacker_profile& attacker, const physical_blow& blow)
	{
		if (!blow.critical)
		{
			return blow.raw_damage;
		}
		return percent_of(blow.raw_damage + attacker.critical_flat, game::percent_whole + attacker.critical_damage_pct);
	}

	int shield_block_chance(const physical_rules& rules, int column, int mastery, int percent_bonus, int flat_bonus)
	{
		// The shield's own value, raised by up to skill_bonus_pct % of itself at full Shield skill.
		const int own = std::max(0, column);
		const int skill_share = std::clamp(mastery, 0, mastery_full) * std::max(0, rules.block_skill_bonus_pct);
		const int base = own + own * skill_share / (game::percent_whole * mastery_full);
		const int total = percent_of(base, game::percent_whole + percent_bonus) + flat_bonus;
		return std::clamp(total, 0, rules.block_hard_cap_pct);
	}

	int location_weight_total(const physical_rules& rules, bool shield_worn)
	{
		int total = 0;
		for (std::size_t index = 0; index < game::hit_location_count; ++index)
		{
			if (index == index_of(game::hit_location::shield) && !shield_worn)
			{
				continue;
			}
			total += std::max(0, rules.location_weights[index]);
		}
		return total;
	}

	game::hit_location location_of_roll(const physical_rules& rules, bool shield_worn, int roll)
	{
		int reached = 0;
		for (std::size_t index = 0; index < game::hit_location_count; ++index)
		{
			if (index == index_of(game::hit_location::shield) && !shield_worn)
			{
				continue;
			}
			reached += std::max(0, rules.location_weights[index]);
			if (roll <= reached)
			{
				return static_cast<game::hit_location>(index);
			}
		}
		return game::hit_location::body; // a roll past the total (never drawn) reads as the body
	}

	int flat_cut_at(const physical_rules& rules, const defender_profile& defender, game::hit_location location)
	{
		const std::size_t at = index_of(location);
		if (location == game::hit_location::shield && !defender.shield_worn)
		{
			return 0;
		}
		const int shield_share = location != game::hit_location::shield && defender.shield_worn
		                             ? percent_of(defender.shield_defense, rules.shield_off_location_pct)
		                             : 0;
		const int base = defender.piece_defense[at] + shield_share;
		const int scaled = percent_of(base, game::percent_whole + defender.defense_percent[at]);
		return std::max(0, scaled + defender.flat_bonus[at]);
	}

	int applied_flat_cut(const physical_rules& rules, int cut, int damage, blow_rolls& roll)
	{
		if (cut <= 0)
		{
			return 0;
		}
		const int roll_floor = game::defense_roll_floor(cut, rules.defense_roll_min_pct);
		const int rolled = roll_floor < cut ? roll.range(roll_floor, cut) : cut;
		return std::min(rolled, percent_of(std::max(0, damage), std::clamp(rules.defense_flat_cap_pct, 0, game::percent_whole)));
	}

	landed_damage_range landed_damage_range_of(const physical_rules& rules, int absorbed, int cut)
	{
		const int cap = percent_of(std::max(0, absorbed), std::clamp(rules.defense_flat_cap_pct, 0, game::percent_whole));
		const int most_taken = std::min(std::max(0, cut), cap);
		const int least_taken = std::min(game::defense_roll_floor(cut, rules.defense_roll_min_pct), cap);
		return landed_damage_range{.least = std::max(landed_damage_floor, absorbed - most_taken),
		                           .most = std::max(landed_damage_floor, absorbed - least_taken)};
	}

	int defense_average_of(const physical_rules& rules, const defender_profile& defender)
	{
		const int total = location_weight_total(rules, defender.shield_worn);
		if (total <= 0)
		{
			return 0;
		}
		std::int64_t weighted = 0; // sum of weight x (floor + cut), i.e. twice the weighted midpoint
		for (std::size_t index = 0; index < game::hit_location_count; ++index)
		{
			const auto location = static_cast<game::hit_location>(index);
			if (location == game::hit_location::shield && !defender.shield_worn)
			{
				continue;
			}
			const int cut = flat_cut_at(rules, defender, location);
			weighted += static_cast<std::int64_t>(std::max(0, rules.location_weights[index])) *
			            (game::defense_roll_floor(cut, rules.defense_roll_min_pct) + cut);
		}
		const std::int64_t divisor = static_cast<std::int64_t>(total) * midpoint_halves;
		return static_cast<int>((weighted + divisor / 2) / divisor);
	}

	int absorbed_damage(int damage, int absorb_pct)
	{
		return damage - percent_of(damage, std::clamp(absorb_pct, 0, game::percent_whole));
	}

	std::optional<int> uniform_cut(const physical_rules& rules, const defender_profile& defender)
	{
		std::optional<int> first;
		for (std::size_t index = 0; index < game::hit_location_count; ++index)
		{
			const auto location = static_cast<game::hit_location>(index);
			if (location == game::hit_location::shield && !defender.shield_worn)
			{
				continue;
			}
			const int cut = flat_cut_at(rules, defender, location);
			if (!first.has_value())
			{
				first = cut;
			}
			else if (*first != cut)
			{
				return std::nullopt;
			}
		}
		return first;
	}

	physical_outcome resolve_physical_blow(const physical_rules& rules, const attacker_profile& attacker,
	                                       const defender_profile& defender, const physical_blow& blow,
	                                       blow_rolls& roll, late_block_source* late_block)
	{
		physical_outcome outcome;
		// 1. The hit roll; a certain hit draws none.
		outcome.chance_pct = hit_chance_pct(rules, attacker.hit_ratio, defender.dodge, blow.from_behind);
		if (outcome.chance_pct < percent_dice_sides && roll.range(1, percent_dice_sides) > outcome.chance_pct)
		{
			outcome.result = blow_result::dodged;
			return outcome;
		}
		// 2. The block roll: a shield faces forward unless the rules say otherwise; a chance of 0 draws none.
		const bool may_block = !blow.from_behind || rules.block_from_behind;
		int block_chance = 0;
		if (may_block)
		{
			block_chance = late_block != nullptr ? late_block->block_chance_pct() : defender.block_chance_pct;
		}
		if (block_chance > 0 && roll.range(1, percent_dice_sides) <= block_chance)
		{
			outcome.result = blow_result::blocked;
			return outcome;
		}
		// 3. The damage, a player critical's bonus in.
		int damage = critical_damage(attacker, blow);
		// 4. The location (a player target only). Where every location the roll covers cuts and absorbs alike (an
		// unarmored player), the outcome is identical whichever location is drawn and the location is never reported.
		// So none is drawn, which also keeps the rng sequence of the blows that follow.
		int cut = std::max(0, defender.creature_defense);
		int location_absorb = 0;
		if (defender.has_locations)
		{
			const std::optional<int> alike = uniform_cut(rules, defender);
			if (alike.has_value() && uniform_location_absorb(defender))
			{
				cut = *alike;
				location_absorb = location_absorb_at(defender, game::hit_location::body);
			}
			else
			{
				const int total = location_weight_total(rules, defender.shield_worn);
				outcome.location = location_of_roll(rules, defender.shield_worn, roll.range(1, std::max(1, total)));
				cut = flat_cut_at(rules, defender, *outcome.location);
				location_absorb = location_absorb_at(defender, *outcome.location);
			}
		}
		// 5. The percent (G.7: the landed location's absorb on top, the total under the one 1999 cap), 6. the
		// flat, 7. the floor.
		damage = absorbed_damage(damage, std::min(defender.absorb_pct + location_absorb, rules.absorb_cap_pct));
		damage -= applied_flat_cut(rules, cut, damage, roll);
		outcome.result = blow_result::landed;
		outcome.damage = std::max(landed_damage_floor, damage);
		return outcome;
	}

#ifdef DEF_CLAUDE_TESTING
	namespace
	{
		// Hands out the queued rolls in order and counts every draw, so a test can pin "no roll drawn".
		class scripted_rolls final : public blow_rolls
		{
		public:
			explicit scripted_rolls(std::deque<int> rolls) : m_rolls(std::move(rolls)) {}
			[[nodiscard]] int range(int low, int high) override
			{
				++m_draws;
				if (m_rolls.empty())
				{
					return low;
				}
				const int next = m_rolls.front();
				m_rolls.pop_front();
				return std::clamp(next, low, high);
			}
			[[nodiscard]] int draws() const { return m_draws; }

		private:
			std::deque<int> m_rolls;
			int m_draws = 0;
		};
	}

	bool self_test_combat_resolve()
	{
		hb::shared::util::self_test_checks check;
		const physical_rules rules;

		// 1. Chance, and 2. behind halving dodge (85 -> 42).
		constexpr int hr_fifty = 50;
		constexpr int hr_one = 1;
		constexpr int dodge_twenty = 20;
		constexpr int dodge_85 = 85;
		constexpr int dodge_1000 = 1000;
		constexpr int chance_ceiling = 99;
		constexpr int chance_29 = 29;
		constexpr int chance_floor = 15;
		constexpr int chance_behind = 59;
		check(hit_chance_pct(rules, hr_fifty, dodge_twenty, false) == chance_ceiling, "resolve: HR 50 vs 20 -> 99");
		check(hit_chance_pct(rules, hr_fifty, dodge_85, false) == chance_29, "resolve: HR 50 vs 85 -> 29");
		check(hit_chance_pct(rules, hr_one, dodge_1000, false) == chance_floor, "resolve: HR 1 vs 1000 -> 15");
		check(hit_chance_pct(rules, hr_one, 0, false) == hit_chance_pct(rules, hr_one, 1, false),
		      "resolve: dodge 0 reads as 1");
		check(hit_chance_pct(rules, hr_fifty, dodge_85, true) == chance_behind, "resolve: from behind 85 -> 42, 59");

		// 6. Block chance.
		constexpr int tower_column = 20;
		constexpr int over_column = 40;
		constexpr int half_mastery = 50;
		constexpr int bonus_half = 50;
		constexpr int bonus_whole = 100;
		constexpr int flat_three = 3;
		constexpr int flat_twenty = 20;
		constexpr int wooden_column = 5;
		constexpr int block_at_zero = 20;
		constexpr int block_at_half = 25;
		constexpr int block_at_full = 30;
		constexpr int block_wooden_full = 7;
		constexpr int block_half_bonus = 45;
		constexpr int block_half_and_three = 48;
		constexpr int block_hard_cap = 50;
		check(shield_block_chance(rules, tower_column, 0, 0, 0) == block_at_zero,
		      "block chance: column 20 at mastery 0 -> 20");
		check(shield_block_chance(rules, tower_column, half_mastery, 0, 0) == block_at_half,
		      "block chance: mastery 50 -> 25");
		check(shield_block_chance(rules, tower_column, mastery_full, 0, 0) == block_at_full,
		      "block chance: mastery 100 -> 30");
		check(shield_block_chance(rules, wooden_column, mastery_full, 0, 0) == block_wooden_full,
		      "block chance: column 5 at mastery 100 -> 7");
		check(shield_block_chance(rules, over_column, mastery_full, 0, 0) == block_hard_cap,
		      "block chance: column 40 at mastery 100 -> 60 -> hard cap 50");
		check(shield_block_chance(rules, tower_column, mastery_full, bonus_half, 0) == block_half_bonus,
		      "block chance: 30 + 50% -> 45");
		check(shield_block_chance(rules, tower_column, mastery_full, bonus_half, flat_three) == block_half_and_three,
		      "block chance: then + 3 flat -> 48");
		check(shield_block_chance(rules, tower_column, mastery_full, bonus_whole, flat_twenty) == block_hard_cap,
		      "block chance: 30 + 100% + 20 -> 80 -> hard cap 50");

		// 9. Critical.
		constexpr int level_one = 1;
		constexpr int level_180 = 180;
		constexpr int flat_at_one = 10;
		constexpr int flat_at_180 = 18;
		constexpr int raw_twenty = 20;
		constexpr int crit_half = 50;
		constexpr int critical_landed = 45;
		check(critical_flat_of(rules, level_one) == flat_at_one, "critical: level 1 -> flat 10");
		check(critical_flat_of(rules, level_180) == flat_at_180, "critical: level 180 -> flat 18");
		const attacker_profile critical_striker{
			.hit_ratio = 0, .critical_flat = flat_at_one, .critical_damage_pct = crit_half};
		check(critical_damage(critical_striker, physical_blow{.raw_damage = raw_twenty, .critical = true}) ==
		          critical_landed,
		      "critical: raw 20 + 10 at 50% -> 45");
		check(critical_damage(critical_striker, physical_blow{.raw_damage = raw_twenty}) == raw_twenty,
		      "critical: a basic or dash blow takes no bonus");
		check(critical_damage(attacker_profile{}, physical_blow{.raw_damage = raw_twenty, .critical = true}) ==
		          raw_twenty,
		      "critical: a creature critical (no flat, no percent) adds 0");

		// 10. Location bands: each location's first and last roll, with a shield and without.
		constexpr int weights_with_shield = 100;
		constexpr int weights_without_shield = 80;
		struct band_edge
		{
			int roll = 0;
			game::hit_location location = game::hit_location::body;
		};
		// each band's first and last roll under the default weights 35 / 20 / 15 / 10 / 20
		constexpr int body_first = 1;
		constexpr int body_last = 35;
		constexpr int legs_first = body_last + 1;
		constexpr int legs_last = 55;
		constexpr int arms_first = legs_last + 1;
		constexpr int arms_last = 70;
		constexpr int head_first = arms_last + 1;
		constexpr int head_last = 80;
		constexpr int shield_first = head_last + 1;
		constexpr int shield_last = 100;
		constexpr std::size_t band_edge_count = 10; // two per location
		constexpr std::array<band_edge, band_edge_count> shield_bands = {{{body_first, game::hit_location::body},
		                                                                  {body_last, game::hit_location::body},
		                                                                  {legs_first, game::hit_location::legs},
		                                                                  {legs_last, game::hit_location::legs},
		                                                                  {arms_first, game::hit_location::arms},
		                                                                  {arms_last, game::hit_location::arms},
		                                                                  {head_first, game::hit_location::head},
		                                                                  {head_last, game::hit_location::head},
		                                                                  {shield_first, game::hit_location::shield},
		                                                                  {shield_last, game::hit_location::shield}}};
		constexpr std::size_t armor_band_edges = 8; // the first eight edges: the four armor locations
		check(location_weight_total(rules, true) == weights_with_shield &&
		          location_weight_total(rules, false) == weights_without_shield,
		      "location: the weights sum to 100 with a shield, 80 without");
		bool shield_bands_hold = true;
		bool bare_bands_hold = true;
		for (std::size_t index = 0; index < shield_bands.size(); ++index)
		{
			const band_edge& edge = shield_bands[index];
			shield_bands_hold = shield_bands_hold && location_of_roll(rules, true, edge.roll) == edge.location;
			if (index < armor_band_edges)
			{
				bare_bands_hold = bare_bands_hold && location_of_roll(rules, false, edge.roll) == edge.location;
			}
		}
		check(shield_bands_hold,
		      "location: with a shield 1-35 body, 36-55 legs, 56-70 arms, 71-80 head, 81-100 shield");
		check(bare_bands_hold, "location: with no shield the same bands over 1..80");

		// 11. Flat.
		constexpr int plate = 37;
		constexpr int tower = 35;
		constexpr int body_with_shield = 54;
		constexpr int percent_ten = 10;
		constexpr int body_with_percent = 59;
		defender_profile armored;
		armored.has_locations = true;
		armored.dodge = 1;
		armored.piece_defense[index_of(game::hit_location::body)] = plate;
		armored.piece_defense[index_of(game::hit_location::shield)] = tower;
		armored.shield_defense = tower;
		armored.shield_worn = true;
		check(flat_cut_at(rules, armored, game::hit_location::body) == body_with_shield,
		      "flat: body 37 + half a 35 shield -> 54");
		check(flat_cut_at(rules, armored, game::hit_location::shield) == tower, "flat: the shield struck -> 35");
		defender_profile percented = armored;
		percented.defense_percent[index_of(game::hit_location::body)] = percent_ten;
		check(flat_cut_at(rules, percented, game::hit_location::body) == body_with_percent, "flat: +10% on 54 -> 59");
		defender_profile bare = armored;
		bare.shield_worn = false;
		check(flat_cut_at(rules, bare, game::hit_location::shield) == 0 &&
		          flat_cut_at(rules, bare, game::hit_location::body) == plate,
		      "flat: no shield adds no share and cuts nothing at its location");

		// 12. Order and percent.
		constexpr int raw_hundred = 100;
		constexpr int raw_seven = 7;
		constexpr int absorb_half = 50;
		constexpr int absorb_forty = 40;
		constexpr int seven_after_forty = 5;
		constexpr int percent_then_flat = 30;
		check(absorbed_damage(raw_seven, absorb_forty) == seven_after_forty, "order: raw 7, absorb 40 -> 5");
		defender_profile creature;
		creature.dodge = 1;
		creature.absorb_pct = absorb_half;
		creature.creature_defense = flat_twenty;
		const attacker_profile sure{.hit_ratio = raw_hundred};
		{
			scripted_rolls rolls({1, flat_twenty});
			const physical_outcome landed =
				resolve_physical_blow(rules, sure, creature, physical_blow{.raw_damage = raw_hundred}, rolls);
			check(landed.result == blow_result::landed && landed.damage == percent_then_flat &&
			          !landed.location.has_value(),
			      "order: raw 100, absorb 50, flat 20 (rolled high) -> 30 (percent before flat); a creature draws no location");
			check(rolls.draws() == 2, "order: a creature with no block draws the hit roll and the defense roll");
		}
		{
			// the floor of 1 holds when the cap is lifted: raw 7 against a cut of 100 rolled to its top
			physical_rules uncapped = rules;
			uncapped.defense_flat_cap_pct = game::percent_whole;
			defender_profile wall = creature;
			wall.absorb_pct = 0;
			wall.creature_defense = raw_hundred;
			scripted_rolls rolls({1, raw_hundred});
			check(resolve_physical_blow(uncapped, sure, wall, physical_blow{.raw_damage = raw_seven}, rolls).damage ==
			          landed_damage_floor,
			      "order: anything below 1 lands as 1");
		}

		// 13. The rolled, capped flat cut (user ruling 2026-10-29): defaults roll_min 33, cap 75.
		constexpr int cut_fifty_three = 53;
		constexpr int floor_of_fifty_three = 18; // ceil(53 x 33 / 100)
		constexpr int cut_one = 1;
		constexpr int cut_three = 3;
		constexpr int floor_of_three = 1;        // ceil(0.99)
		constexpr int damage_forty = 40;
		constexpr int cap_of_forty = 30;         // floor(40 x 75 / 100)
		check(game::defense_roll_floor(cut_fifty_three, rules.defense_roll_min_pct) == floor_of_fifty_three &&
		          game::defense_roll_floor(cut_three, rules.defense_roll_min_pct) == floor_of_three && game::defense_roll_floor(cut_one, rules.defense_roll_min_pct) == cut_one &&
		          game::defense_roll_floor(0, rules.defense_roll_min_pct) == 0,
		      "defense roll: the floor is ceil(cut x 33 / 100), at least 1, never over the cut; 0 stays 0");
		{
			scripted_rolls low({0});
			scripted_rolls high({cut_fifty_three * 2});
			const int at_floor = applied_flat_cut(rules, cut_fifty_three, raw_hundred, low);
			const int at_top = applied_flat_cut(rules, cut_fifty_three, raw_hundred, high);
			check(at_floor == floor_of_fifty_three && at_top == cut_fifty_three && low.draws() == 1,
			      "defense roll: a cut of 53 rolls 18..53 (the bounds the roll is asked for)");
		}
		{
			scripted_rolls rolls({cut_fifty_three});
			check(applied_flat_cut(rules, cut_fifty_three, damage_forty, rolls) == cap_of_forty,
			      "defense cap: a cut of 53 rolled high on a 40 hit takes 30 (75%), not 53");
		}
		{
			scripted_rolls rolls({cut_fifty_three});
			check(applied_flat_cut(rules, cut_fifty_three, raw_hundred * 2, rolls) == cut_fifty_three,
			      "defense cap: on a 200 hit the cap (150) does not bite");
		}
		{
			scripted_rolls rolls({1});
			check(applied_flat_cut(rules, 0, raw_hundred, rolls) == 0 && rolls.draws() == 0,
			      "defense roll: a cut of 0 takes 0 and draws no roll");
		}
		{
			scripted_rolls rolls({1});
			check(applied_flat_cut(rules, cut_one, raw_hundred, rolls) == cut_one && rolls.draws() == 0,
			      "defense roll: a cut of 1 has one value and draws no roll");
		}
		{
			// through the whole resolve: raw 40 on a creature of defense 53 -> cut rolled high, capped to 30, leaves 10
			defender_profile wall = creature;
			wall.absorb_pct = 0;
			wall.creature_defense = cut_fifty_three;
			scripted_rolls rolls({1, cut_fifty_three});
			const int left = resolve_physical_blow(rules, sure, wall, physical_blow{.raw_damage = damage_forty}, rolls).damage;
			check(left == damage_forty - cap_of_forty, "defense cap: the resolve takes the capped cut off (40 -> 10)");
		}

		// 1 / 4. The roll order: a dodge draws no block roll; a block at its chance holds, one above it fails.
		constexpr int block_fifteen = 15;
		defender_profile blocker = armored;
		blocker.block_chance_pct = block_fifteen;
		{
			scripted_rolls rolls({percent_dice_sides});
			const physical_outcome missed = resolve_physical_blow(rules, attacker_profile{.hit_ratio = hr_one},
			                                                      blocker, physical_blow{.raw_damage = raw_twenty},
			                                                      rolls);
			check(missed.result == blow_result::dodged && missed.damage == 0 && rolls.draws() == 1,
			      "block roll: a dodge draws no block roll");
		}
		{
			scripted_rolls rolls({1, block_fifteen});
			check(resolve_physical_blow(rules, sure, blocker, physical_blow{.raw_damage = raw_twenty}, rolls).result ==
			          blow_result::blocked,
			      "block roll: 15 at a chance of 15 blocks");
		}
		{
			scripted_rolls rolls({1, block_fifteen + 1, 1, 1000});
			const physical_outcome through =
				resolve_physical_blow(rules, sure, blocker, physical_blow{.raw_damage = raw_twenty}, rolls);
			check(through.result == blow_result::landed && rolls.draws() == 4 &&
			          through.location == game::hit_location::body,
			      "block roll: 16 does not block; the location roll and the defense roll follow");
		}
		{
			scripted_rolls rolls({1, 1, 1});
			const physical_outcome behind = resolve_physical_blow(
				rules, sure, blocker, physical_blow{.raw_damage = raw_twenty, .from_behind = true}, rolls);
			check(behind.result == blow_result::landed && rolls.draws() == 3,
			      "block roll: from behind never blocks and draws no block roll (default)");
		}
		{
			physical_rules certain = rules;
			certain.chance_max_pct = percent_dice_sides;
			scripted_rolls rolls({1});
			const physical_outcome sure_hit =
				resolve_physical_blow(certain, sure, armored, physical_blow{.raw_damage = raw_twenty}, rolls);
			check(sure_hit.result == blow_result::landed && rolls.draws() == 2,
			      "hit roll: a chance of 100 draws none, nor does a block chance of 0 (only the location and defense rolls)");
		}
		{
			defender_profile unarmored;
			unarmored.has_locations = true;
			scripted_rolls rolls({1});
			const physical_outcome plain =
				resolve_physical_blow(rules, sure, unarmored, physical_blow{.raw_damage = raw_twenty}, rolls);
			check(plain.damage == raw_twenty && rolls.draws() == 1 && !plain.location.has_value(),
			      "location: a player cut alike everywhere (unarmored) draws no location roll");
		}
		{
			// G.7: a chestplate's Absorption 40 halves nothing at the head and takes 40% of a body hit
			constexpr int chest_absorb = 40;
			constexpr int body_after_absorb = 60;
			constexpr int past_cap = 95;
			defender_profile chested;
			chested.has_locations = true;
			chested.absorb_location[index_of(game::hit_location::body)] = chest_absorb;
			const int body_roll = 1; // body is the first location in the roll
			const int head_roll = location_weight_total(rules, false); // head is the last without a shield
			scripted_rolls body_rolls({1, body_roll});
			const physical_outcome body_hit =
				resolve_physical_blow(rules, sure, chested, physical_blow{.raw_damage = raw_hundred}, body_rolls);
			scripted_rolls head_rolls({1, head_roll});
			const physical_outcome head_hit =
				resolve_physical_blow(rules, sure, chested, physical_blow{.raw_damage = raw_hundred}, head_rolls);
			check(body_hit.location == game::hit_location::body && body_hit.damage == body_after_absorb &&
			          head_hit.location == game::hit_location::head && head_hit.damage == raw_hundred &&
			          body_rolls.draws() == 2 && head_rolls.draws() == 2,
			      "location absorb (G.7): a chestplate's Absorption cuts a body hit, not a head hit, and draws the "
			      "location");
			defender_profile capped = chested;
			capped.absorb_location[index_of(game::hit_location::body)] = past_cap;
			scripted_rolls capped_rolls({1, body_roll});
			const physical_outcome capped_hit =
				resolve_physical_blow(rules, sure, capped, physical_blow{.raw_damage = raw_hundred}, capped_rolls);
			const int capped_damage = capped_hit.damage;
			check(capped_damage == raw_hundred - game::location_absorb_cap,
			      "location absorb (G.7): a location's absorb is read at most at 80");
			// the total keeps the one cap: item and status absorb at 80, plus Absorption 39, still cuts 80
			constexpr int location_part = 39;
			defender_profile stacked = chested;
			stacked.absorb_pct = rules.absorb_cap_pct;
			stacked.absorb_location[index_of(game::hit_location::body)] = location_part;
			scripted_rolls stacked_rolls({1, body_roll});
			const physical_outcome stacked_hit =
				resolve_physical_blow(rules, sure, stacked, physical_blow{.raw_damage = raw_hundred}, stacked_rolls);
			check(stacked_hit.damage == raw_hundred - rules.absorb_cap_pct,
			      "location absorb (G.7): absorb 80 plus Absorption 39 cuts 80, the one cap on the total");
		}
		// 14. The expected cut per landed hit: weights 35/20/15/10/20, plate 37, tower 35, shield share 17.
		constexpr int average_with_shield = 22; // (35 x 72 + 20 x 23 + 15 x 23 + 10 x 23 + 20 x 47) / 200 = 22.475
		constexpr int average_without_shield = 11; // 35 x (13 + 37) / (80 x 2) = 10.94, the shield's 20 handed back
		check(defense_average_of(rules, armored) == average_with_shield,
		      "defense average: plate 37 + tower 35 over the 100 weights -> 22");
		check(defense_average_of(rules, bare) == average_without_shield,
		      "defense average: plate 37 and no shield over the 80 weights -> 11");
		check(defense_average_of(rules, defender_profile{}) == 0, "defense average: an unarmored player -> 0");
		return check.ok();
	}
#endif

} // namespace hb::server
