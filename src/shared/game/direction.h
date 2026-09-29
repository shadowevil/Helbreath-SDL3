#pragma once

#include <cstdint>

namespace hb::shared::game
{

	// Eight facing directions, 0-7 clockwise from north. The numbering matches the entity's stored
	// direction index and the direction-major sprite layout (entity_action.h frame_index); 4 = south is
	// the default ("face the camera"). y grows DOWN (south = +y), matching the map grid.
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

	// The tile step (dx, dy) for a direction; y grows down (south = +1).
	struct tile_delta
	{
		int dx;
		int dy;
	};

	constexpr tile_delta direction_delta(direction facing)
	{
		switch (facing)
		{
		case direction::north:
			return {0, -1};
		case direction::north_east:
			return {1, -1};
		case direction::east:
			return {1, 0};
		case direction::south_east:
			return {1, 1};
		case direction::south:
			return {0, 1};
		case direction::south_west:
			return {-1, 1};
		case direction::west:
			return {-1, 0};
		case direction::north_west:
			return {-1, -1};
		default:
			return {0, 0};
		}
	}

	// The direction of an EXACT single-tile step. dx/dy are each expected to be -1, 0 or +1 and not both
	// zero (a pathfinder step is always to an 8-neighbour); the sign of each axis is taken so any non-unit
	// delta still maps to the matching facing. Use this for stepping along a path - direction_to() is the
	// cardinal-biased version for aiming a facing at a distant cursor, and would snap a diagonal step to a
	// cardinal. Returns south for a zero delta (degenerate; callers should not step in that case).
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

	// The 8-way facing from one tile toward another. Cardinal-biased: a direction only goes diagonal when
	// the minor axis exceeds HALF the dominant axis, so N/E/S/W own a ~53 deg wedge and the diagonals
	// ~37 deg. That favors the common cardinal facings, which is the desired feel for a tile game (an even
	// 45 deg split would compare against tan(22.5 deg) instead of /2). y grows down (dy > 0 = south).
	// Returns south for a zero delta - callers (e.g. right-click facing) should keep the current facing
	// when from == to rather than rely on this.
	constexpr direction direction_to(int from_x, int from_y, int to_x, int to_y)
	{
		const int dx = to_x - from_x;
		const int dy = to_y - from_y;
		const int abs_dx = dx < 0 ? -dx : dx;
		const int abs_dy = dy < 0 ? -dy : dy;

		if (abs_dx > abs_dy)
		{
			// horizontal dominant
			if (dx > 0)
			{
				if (dy > abs_dx / 2)
					return direction::south_east;
				if (dy < -abs_dx / 2)
					return direction::north_east;
				return direction::east;
			}
			if (dy > abs_dx / 2)
				return direction::south_west;
			if (dy < -abs_dx / 2)
				return direction::north_west;
			return direction::west;
		}
		// vertical dominant (or zero)
		if (dy > 0)
		{
			if (dx > abs_dy / 2)
				return direction::south_east;
			if (dx < -abs_dy / 2)
				return direction::south_west;
			return direction::south;
		}
		if (dy < 0)
		{
			if (dx > abs_dy / 2)
				return direction::north_east;
			if (dx < -abs_dy / 2)
				return direction::north_west;
			return direction::north;
		}
		return direction::south; // from == to (degenerate)
	}

} // namespace hb::shared::game
