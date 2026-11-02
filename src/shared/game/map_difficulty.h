#pragma once

#include <cstdint>

namespace hb::shared::game
{

	// hb_world maps.difficulty_tier (HB-0834): how hard a map is, which gates the herbs that grow on it. Stored, so
	// never renumbered.
	enum class map_difficulty_tier : std::uint8_t
	{
		unrated = 0, // a map with no herbs and no tier in the plan
		easy = 1,
		medium = 2,
		hard = 3,
		very_hard = 4,
	};

	// The CHECK bound of maps.difficulty_tier and herbs.min_map_tier.
	inline constexpr std::int64_t map_difficulty_tier_max = static_cast<std::int64_t>(map_difficulty_tier::very_hard);

} // namespace hb::shared::game
