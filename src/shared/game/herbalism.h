#pragma once

#include <cstdint>

namespace hb::shared::game
{

	// HERBALISM (HB-0815): wild plants picked by hand. The profession constants (id, success curve, timer, range,
	// respawn) are in profession.h; this header holds the herb data's stored values and bounds.

	// hb_world herbs.herb_group: where a herb grows (the spawner's placement group). Stored, so never renumbered.
	enum class herb_group : std::uint8_t
	{
		flower = 1,   // meadow flowers and the fern: open grass
		root = 2,     // herbal roots: grass at the foot of a tree or rock edge
		berry = 3,    // berry bushes: forest edges, in loose clusters
		mushroom = 4, // tree shade, above ground
		glowcap = 5,  // dungeon and cave floors beside a wall (underground only)
	};

	inline constexpr std::int64_t herb_group_first = static_cast<std::int64_t>(herb_group::flower);
	inline constexpr std::int64_t herb_group_last = static_cast<std::int64_t>(herb_group::glowcap);

	// hb_world herbs.yield_qty is 1..this: one pick never fills more than a small stack.
	inline constexpr std::int64_t herb_yield_qty_max = 10;

	[[nodiscard]] constexpr bool is_valid_herb_group(std::int64_t stored)
	{
		return stored >= herb_group_first && stored <= herb_group_last;
	}

} // namespace hb::shared::game
