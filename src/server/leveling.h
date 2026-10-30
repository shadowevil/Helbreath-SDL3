#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <vector>

namespace hb::server
{

	// The range a hand-edited curve is clamped into, so a typo cannot flatten or explode the table.
	inline constexpr double leveling_min_exponent = 0.1;
	inline constexpr double leveling_max_exponent = 8.0;
	inline constexpr double leveling_min_growth = -0.1; // a gentle bend; extreme values are capped by leveling_max_need
	inline constexpr double leveling_max_growth = 0.1;
	// The largest bracket the table holds: a huge base, exponent or growth (or an inf) is clamped here, not cast past
	// what a uint64 / llround can represent.
	inline constexpr double leveling_max_need = 1.0e18;
	inline constexpr double leveling_min_curve_factor = 0.01;
	inline constexpr double leveling_min_defense_softness = 1.0; // it divides
	inline constexpr int leveling_min_last_level = 1;            // the first level: a "last level" below it pays or heals nothing
	inline constexpr double leveling_min_modifier_bonus = 0.0;   // 0 = a modified creature pays nothing; never negative
	inline constexpr int leveling_min_level_gold = 0;            // 0 = no level gold; never negative
	inline constexpr int leveling_min_notice_seconds = 0;        // 0 = every dropped grant notifies

	// Leveling (worldserver.json "experience"): bracket(L) = base * L^exponent * curve_factor * e^(growth * L); gained_factor scales
	// kill rewards. `base` is a placeholder (working/reference/historical/docs/plans/leveling-and-experience.md).
	struct leveling_config
	{
		int max_level = 160;
		int points_per_level = 3;    // stat points granted on each level gained (the level-up allocation pool)
		double base = 27.695;        // bracket(1): the level 1->2 requirement
		double exponent = 1.15;      // curve steepness (tuned with base and growth to the shipped worldserver.json curve)
		double growth = 0.009;       // bends the curve: x e^(growth x level); 0 = a plain power curve
		double curve_factor = 1.0;   // scales the requirement (the limit), baked into the table
		double gained_factor = 1.0; // scales the reward per kill; 1.0 = neutral (creature exp is stat-derived)
		// How much defense counts toward a creature's effective hp when its reward is placed in its band.
		double creature_defense_softness = 50.0;
		bool level_up_full_heal = true; // a level-up refills HP, MP and SP (the 1999 rule)
		int level_up_full_heal_last_level = 20; // HB-0786: the full heal stops past this level (a new level above it heals nothing)
		double modifier_bonus = 1.5;            // HB-0780: kill experience x this when the creature rolled an entity modifier
		int level_gold = 100;                   // HB-0782: gold paid for each level gained, up to level_gold_last_level
		int level_gold_last_level = 20;         // HB-0782: the last level that pays level_gold
		int traveler_cap_notice_seconds = 60;   // HB-0790: the least gap between a character's traveler_level_cap notices

		[[nodiscard]] bool operator==(const leveling_config&) const = default;
	};

	[[nodiscard]] leveling_config parse_leveling_config(const nlohmann::json& experience);

	// bracket(L) is the experience needed to advance from level L to L+1, 0 at or above max_level.
	// 64-bit: high-level brackets exceed 32 bits once a factor is applied.
	class level_table
	{
	public:
		void build(const leveling_config& config);
		[[nodiscard]] std::uint64_t bracket(int level) const;
		[[nodiscard]] int max_level() const { return m_max_level; }

	private:
		std::vector<std::uint64_t> m_bracket; // [0..max_level]; m_bracket[L] = bracket at level L (index 0 unused)
		int m_max_level = 1;
	};

} // namespace hb::server
