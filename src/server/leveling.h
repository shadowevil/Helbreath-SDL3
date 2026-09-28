#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <vector>

namespace hb::server
{

	// Tunable leveling settings from the worldserver.json "experience" block. The per-level requirement is a
	// smooth power curve, replacing the original's stepped curve: bracket(L) = round(base * L^exponent *
	// curve_factor). gained_factor multiplies the experience GRANTED per kill (applied at the grant site, not
	// the curve). At base + all factors 1.0 this is the designed curve. Full design: .claude/design/plans/
	// leveling-and-experience.md.
	//
	// NOTE: `base` is a placeholder design scale pending calibration against real spawns; tune the grind with
	// curve_factor (the limit) and gained_factor (the reward) without a rebuild.
	struct leveling_config
	{
		int max_level = 160;
		int points_per_level = 3;    // stat points granted on each level gained (the level-up allocation pool)
		double base = 100.0;         // bracket(1): the level 1->2 requirement
		double exponent = 0.78;      // curve steepness; ~0.78 puts level 19->20 at ~1000 (solved from the anchors)
		double curve_factor = 1.0;   // scales the requirement (the limit), baked into the table
		double gained_factor = 1.0; // scales the reward per kill; 1.0 = neutral (per-creature exp is stat-derived in world.db)
	};

	[[nodiscard]] leveling_config parse_leveling_config(const nlohmann::json& experience);

	// The per-level requirement table, precomputed once at boot from a leveling_config. bracket(L) is the
	// experience needed to advance FROM level L to L+1; it is 0 at or above max_level (no further leveling).
	// 64-bit because the high-level brackets exceed 32 bits once a factor is applied.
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
