#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <vector>

namespace hb::server
{

	// The range a hand-edited curve is clamped into, so a typo cannot flatten or explode the table.
	inline constexpr double leveling_min_exponent = 0.1;
	inline constexpr double leveling_max_exponent = 8.0;
	inline constexpr double leveling_min_curve_factor = 0.01;
	inline constexpr double leveling_min_defense_softness = 1.0; // it divides

	// Leveling (worldserver.json "experience"): bracket(L) = base * L^exponent * curve_factor; gained_factor scales
	// kill rewards. `base` is a placeholder (working/reference/historical/docs/plans/leveling-and-experience.md).
	struct leveling_config
	{
		int max_level = 160;
		int points_per_level = 3;    // stat points granted on each level gained (the level-up allocation pool)
		double base = 100.0;         // bracket(1): the level 1->2 requirement
		double exponent = 0.78;      // curve steepness; ~0.78 puts level 19->20 at ~1000 (solved from the anchors)
		double curve_factor = 1.0;   // scales the requirement (the limit), baked into the table
		double gained_factor = 1.0; // scales the reward per kill; 1.0 = neutral (creature exp is stat-derived)
		// How much defense counts toward a creature's effective hp when its reward is placed in its band.
		double creature_defense_softness = 50.0;
		bool level_up_full_heal = true; // a level-up refills HP, MP and SP (the 1999 rule)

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
