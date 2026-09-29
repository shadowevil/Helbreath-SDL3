#include "leveling.h"

#include <algorithm>
#include <cmath>

namespace hb::server
{

	leveling_config parse_leveling_config(const nlohmann::json& experience)
	{
		leveling_config config;
		if (!experience.is_object())
		{
			return config; // absent block -> the designed defaults
		}
		config.max_level = std::max(1, experience.value("max_level", config.max_level));
		config.points_per_level = std::max(0, experience.value("points_per_level", config.points_per_level));
		config.base = std::max(1.0, experience.value("base", config.base));
		// The range a hand-edited curve is clamped into, so a typo cannot flatten or explode the table.
		constexpr double min_exponent = 0.1;
		constexpr double max_exponent = 8.0;
		constexpr double min_curve_factor = 0.01;
		config.exponent = std::clamp(experience.value("exponent", config.exponent), min_exponent, max_exponent);
		config.curve_factor = std::max(min_curve_factor, experience.value("curve_factor", config.curve_factor));
		config.gained_factor = std::max(0.0, experience.value("gained_factor", config.gained_factor));
		return config;
	}

	void level_table::build(const leveling_config& config)
	{
		m_max_level = std::max(1, config.max_level);
		m_bracket.assign(static_cast<std::size_t>(m_max_level) + 1, 0);
		// bracket[L] for L in [1, max_level-1]; bracket[max_level] stays 0 (no requirement past the cap)
		for (int level = 1; level < m_max_level; ++level)
		{
			const double value =
				config.base * std::pow(static_cast<double>(level), config.exponent) * config.curve_factor;
			m_bracket[static_cast<std::size_t>(level)] = static_cast<std::uint64_t>(std::llround(std::max(1.0, value)));
		}
	}

	std::uint64_t level_table::bracket(int level) const
	{
		if (level < 1 || level >= m_max_level)
		{
			return 0; // below 1, or at/above the cap: no requirement (cannot advance)
		}
		return m_bracket[static_cast<std::size_t>(level)];
	}

} // namespace hb::server
