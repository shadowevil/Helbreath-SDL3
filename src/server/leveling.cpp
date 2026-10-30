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
		config.exponent = std::clamp(experience.value("exponent", config.exponent), leveling_min_exponent,
		                             leveling_max_exponent);
		config.growth = std::clamp(experience.value("growth", config.growth), leveling_min_growth, leveling_max_growth);
		config.curve_factor = std::max(leveling_min_curve_factor, experience.value("curve_factor", config.curve_factor));
		config.gained_factor = std::max(0.0, experience.value("gained_factor", config.gained_factor));
		config.creature_defense_softness =
			std::max(leveling_min_defense_softness,
			         experience.value("creature_defense_softness", config.creature_defense_softness));
		config.level_up_full_heal = experience.value("level_up_full_heal", config.level_up_full_heal);
		config.level_up_full_heal_last_level =
			std::max(leveling_min_last_level,
			         experience.value("level_up_full_heal_last_level", config.level_up_full_heal_last_level));
		config.modifier_bonus =
			std::max(leveling_min_modifier_bonus, experience.value("modifier_bonus", config.modifier_bonus));
		config.level_gold = std::max(leveling_min_level_gold, experience.value("level_gold", config.level_gold));
		config.level_gold_last_level =
			std::max(leveling_min_last_level, experience.value("level_gold_last_level", config.level_gold_last_level));
		config.traveler_cap_notice_seconds =
			std::max(leveling_min_notice_seconds,
			         experience.value("traveler_cap_notice_seconds", config.traveler_cap_notice_seconds));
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
				config.base * std::pow(static_cast<double>(level), config.exponent) * config.curve_factor *
					std::exp(config.growth * static_cast<double>(level));
			m_bracket[static_cast<std::size_t>(level)] =
				static_cast<std::uint64_t>(std::llround(std::clamp(value, 1.0, leveling_max_need)));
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
