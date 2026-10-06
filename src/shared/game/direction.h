#pragma once

#include "shared/game/animation.h" // direction_count

#include <array>
#include <cstddef>
#include <cstdint>

namespace hb::shared::game
{

	// Eight facings, 0-7 clockwise from north, in the sprite sheets' direction-major order; 4 = south ("face the
	// camera"), and y grows DOWN.
	enum class direction : std::uint8_t
	{
		north,
		north_east,
		east,
		south_east,
		south,
		south_west,
		west,
		north_west,
	};

	// direction_to turns diagonal only once the minor axis passes HALF the dominant one (the cardinal bias)
	inline constexpr int diagonal_bias_divisor = 2;

	// The tile step (dx, dy) for a direction; y grows down (south = +1).
	struct tile_delta
	{
		int dx = 0;
		int dy = 0;
	};

	// THE step table, indexed by direction: the pathfinder's eight neighbours walk it in this order.
	inline constexpr std::array<tile_delta, direction_count> direction_deltas = {{
		{0, -1},  // north
		{1, -1},  // north_east
		{1, 0},   // east
		{1, 1},   // south_east
		{0, 1},   // south
		{-1, 1},  // south_west
		{-1, 0},  // west
		{-1, -1}, // north_west
	}};

	constexpr tile_delta direction_delta(direction facing)
	{
		const std::size_t index = static_cast<std::size_t>(facing);
		return index < direction_deltas.size() ? direction_deltas[index] : tile_delta{};
	}

	// The facing of an EXACT single-tile step (each axis's sign is taken), for walking a path; direction_to would
	// snap a diagonal step to a cardinal. South for a zero delta.
	constexpr direction direction_from_delta(int dx, int dy)
	{
		const int sx = (dx > 0) - (dx < 0);
		const int sy = (dy > 0) - (dy < 0);
		if (sx > 0 && sy < 0)
			return direction::north_east;
		if (sx > 0 && sy == 0)
			return direction::east;
		if (sx > 0 && sy > 0)
			return direction::south_east;
		if (sx == 0 && sy > 0)
			return direction::south;
		if (sx < 0 && sy > 0)
			return direction::south_west;
		if (sx < 0 && sy == 0)
			return direction::west;
		if (sx < 0 && sy < 0)
			return direction::north_west;
		if (sx == 0 && sy < 0)
			return direction::north;
		return direction::south; // dx == dy == 0 (degenerate)
	}

	// The 8-way facing toward another tile, cardinal-biased (a diagonal only past half the dominant axis) for the
	// tile-game feel; y grows down. South for a zero delta, so callers keep their facing then.
	constexpr direction direction_to(int from_x, int from_y, int to_x, int to_y)
	{
		const int dx = to_x - from_x;
		const int dy = to_y - from_y;
		const int abs_dx = dx < 0 ? -dx : dx;
		const int abs_dy = dy < 0 ? -dy : dy;
		const int horizontal_slack = abs_dx / diagonal_bias_divisor;
		const int vertical_slack = abs_dy / diagonal_bias_divisor;

		if (abs_dx > abs_dy)
		{
			// horizontal dominant
			if (dx > 0)
			{
				if (dy > horizontal_slack)
					return direction::south_east;
				if (dy < -horizontal_slack)
					return direction::north_east;
				return direction::east;
			}
			if (dy > horizontal_slack)
				return direction::south_west;
			if (dy < -horizontal_slack)
				return direction::north_west;
			return direction::west;
		}
		// vertical dominant (or zero)
		if (dy > 0)
		{
			if (dx > vertical_slack)
				return direction::south_east;
			if (dx < -vertical_slack)
				return direction::south_west;
			return direction::south;
		}
		if (dy < 0)
		{
			if (dx > vertical_slack)
				return direction::north_east;
			if (dx < -vertical_slack)
				return direction::north_west;
			return direction::north;
		}
		return direction::south; // from == to (degenerate)
	}

} // namespace hb::shared::game
