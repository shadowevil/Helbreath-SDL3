#pragma once

#include "combat_config.h"

#include "shared/game/item.h"
#include "shared/util/claude_testing.h"
#include "shared/util/rng.h"

#include <array>
#include <cstdint>
#include <optional>

// HB-0770: the one resolve for every physical blow - melee swings and bow shots, players and creatures
// (.claude/design/plans/combat_stats_contract.md sect. 2.1). Pure: every roll comes through blow_rolls.

namespace hb::server
{

	inline constexpr int percent_dice_sides = 100; // the hit and block rolls are d100
	inline constexpr int mastery_full = 100;       // full Shield skill; block_skill_bonus_pct of the column is added at this mastery
	inline constexpr int landed_damage_floor = 1;  // a landed blow always does at least this

	// Where the resolve draws its rolls: the world's rng in play, a scripted sequence in a self-test.
	class blow_rolls
	{
	public:
		virtual ~blow_rolls() = default;
		// Inclusive [low, high], as util::rng::range.
		[[nodiscard]] virtual int range(int low, int high) = 0;
	};

	// The world's rng behind blow_rolls.
	class rng_blow_rolls final : public blow_rolls
	{
	public:
		explicit rng_blow_rolls(hb::shared::util::rng& roll) : m_roll(roll) {}
		[[nodiscard]] int range(int low, int high) override { return m_roll.range(low, high); }

	private:
		hb::shared::util::rng& m_roll;
	};

	// A block chance asked only at step 2, so a creature's script hook fires only for a blow that reached the block
	// roll. Lives on the caller's stack for the one blow: no allocation.
	class late_block_source
	{
	public:
		virtual ~late_block_source() = default;
		[[nodiscard]] virtual int block_chance_pct() = 0;
	};

	using location_values = std::array<int, hb::shared::game::hit_location_count>;

	// What the striker brings to one blow, its attack-type bonus included.
	struct attacker_profile
	{
		int hit_ratio = 0;
		int critical_flat = 0;       // a player critical's flat add; 0 for a creature
		int critical_damage_pct = 0; // worn critical_damage_bonus; 0 for a creature
	};

	// What the struck side brings. A creature has no locations: only dodge, absorb and creature_defense count.
	struct defender_profile
	{
		int dodge = 1;
		location_values piece_defense{}; // base defense per location (the shield's at the shield location)
		int shield_defense = 0;          // the worn shield's base defense
		bool shield_worn = false;        // worn and unbroken: the shield location joins the roll
		int block_chance_pct = 0;        // final and capped; a late_block_source passed to the resolve replaces it
		location_values defense_percent{}; // defense_percent_bonus counting at each location
		location_values flat_bonus{};      // defense_bonus counting at each location
		int absorb_pct = 0;                // item + status, capped
		// HB-0840 G.7: physical_absorb_location (Absorption) at each location, added to absorb_pct where the blow
		// lands, each capped at game::location_absorb_cap
		location_values absorb_location{};
		int creature_defense = 0;          // a creature's flat cut (its column)
		bool has_locations = false;        // false = a creature: no location roll
	};

	struct physical_blow
	{
		int raw_damage = 0; // STR or falloff, the dash bonus and berserk already in
		bool critical = false;
		bool from_behind = false;
	};

	enum class blow_result : std::uint8_t
	{
		dodged,
		blocked,
		landed
	};

	struct physical_outcome
	{
		blow_result result = blow_result::dodged;
		int chance_pct = 0; // the hit chance the roll was made against
		std::optional<hb::shared::game::hit_location> location;
		int damage = 0; // landed only: after every cut, at least landed_damage_floor
	};

	// Step 1: the hit chance in percent, clamped to the rules' band; dodge floors at 1 (halved from behind first).
	[[nodiscard]] int hit_chance_pct(const physical_rules& rules, int hit_ratio, int dodge, bool from_behind);
	// A player critical's flat add: max(flat_min, level / flat_level_divisor).
	[[nodiscard]] int critical_flat_of(const physical_rules& rules, int level);
	// Step 3: raw damage with a player critical's flat and percent applied (a non-critical returns raw).
	[[nodiscard]] int critical_damage(const attacker_profile& attacker, const physical_blow& blow);
	// The shield's block chance: the column scaled by mastery under the base cap, the shield's bonuses, the hard cap.
	[[nodiscard]] int shield_block_chance(const physical_rules& rules, int column, int mastery, int percent_bonus,
	                                      int flat_bonus);
	// The sum of the location weights the roll covers (the shield's only when one is worn).
	[[nodiscard]] int location_weight_total(const physical_rules& rules, bool shield_worn);
	// The location a roll in [1, location_weight_total] lands on, in hit_location order.
	[[nodiscard]] hb::shared::game::hit_location location_of_roll(const physical_rules& rules, bool shield_worn,
	                                                             int roll);
	// Step 6 for a player: the flat cut when `location` is struck (0 at the shield location with no shield).
	[[nodiscard]] int flat_cut_at(const physical_rules& rules, const defender_profile& defender,
	                              hb::shared::game::hit_location location);
	// Step 6 for any target: rolls `cut` in [game::defense_roll_floor, cut] (no draw when the range is one value), then
	// caps it at flat_cap_pct of `damage`. Returns what the flat step takes off.
	[[nodiscard]] int applied_flat_cut(const physical_rules& rules, int cut, int damage, blow_rolls& roll);
	// The damage a blow leaves after the rolled, capped flat step, floor of 1 in: its least and most over every roll.
	struct landed_damage_range
	{
		int least = 0;
		int most = 0;
	};
	[[nodiscard]] landed_damage_range landed_damage_range_of(const physical_rules& rules, int absorbed, int cut);
	// The expected cut per landed hit on a player, damage cap ignored: the location-weighted mean of each location's
	// roll midpoint (floor + cut) / 2, rounded to nearest. The shield's weight joins only when one is worn.
	[[nodiscard]] int defense_average_of(const physical_rules& rules, const defender_profile& defender);
	// Step 5: what the percent cut leaves of `damage`.
	[[nodiscard]] int absorbed_damage(int damage, int absorb_pct);
	// The cut when every location the roll covers cuts alike (an unarmored player), else nullopt: a roll is needed.
	[[nodiscard]] std::optional<int> uniform_cut(const physical_rules& rules, const defender_profile& defender);

	// The whole resolve: hit roll, block roll, critical, location, percent, flat, floor. `late_block`, when given,
	// supplies the block chance at step 2 in place of defender.block_chance_pct.
	[[nodiscard]] physical_outcome resolve_physical_blow(const physical_rules& rules, const attacker_profile& attacker,
	                                                     const defender_profile& defender, const physical_blow& blow,
	                                                     blow_rolls& roll, late_block_source* late_block = nullptr);

#ifdef DEF_CLAUDE_TESTING
	// Contract sect. 2.3 cases 1, 2, 4 (roll order), 6, 9, 10, 11, 12 over scripted rolls.
	[[nodiscard]] bool self_test_combat_resolve();
#endif

} // namespace hb::server
