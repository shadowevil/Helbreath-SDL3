#pragma once

#include "shared/game/map_file.h"

#include <cstdint>
#include <limits>
#include <span>

namespace hb::shared::game
{

	// Placed-object footprints (HB-0321, .claude/design/plans/completed/object_footprints.md sect. 3): the tiles an object type
	// blocks, as offsets from its placement tile. Applying one counts it on each tile (map_data::object_block_counts;
	// the attribute byte is untouched, HB-0757), so objects that share a tile stay blocking until the last of them
	// is removed. Runtime only: nothing here
	// touches a file, and the server and the client apply the same footprints through these functions.

	// One blocked tile of a footprint, as an offset from the placement (anchor) tile. i8 on the wire (cache resource 7).
	struct footprint_offset
	{
		std::int8_t dx = 0;
		std::int8_t dy = 0;

		[[nodiscard]] friend constexpr bool operator==(const footprint_offset&, const footprint_offset&) = default;
	};

	// The canonical tile order inside a footprint: by row (dy), then column (dx) - the order the cache blob carries.
	[[nodiscard]] constexpr bool footprint_offset_before(const footprint_offset& left, const footprint_offset& right)
	{
		if (left.dy != right.dy)
		{
			return left.dy < right.dy;
		}
		return left.dx < right.dx;
	}

	// Whether a stored offset fits the wire's i8; the server refuses a footprint with one that does not.
	[[nodiscard]] constexpr bool is_valid_footprint_offset(std::int64_t value)
	{
		return value >= std::numeric_limits<std::int8_t>::min() && value <= std::numeric_limits<std::int8_t>::max();
	}

	// What one apply or remove did: in-map tiles whose count moved, and tiles skipped because they fall off the map.
	struct footprint_change
	{
		int changed = 0;
		int off_map = 0;
	};

	// The most objects one tile counts. A tile that reaches it stays blocked for the life of the map (the safe way to
	// be wrong), since a count that stopped rising can no longer tell when the last object left.
	inline constexpr std::uint8_t object_block_count_max = std::numeric_limits<std::uint8_t>::max();

	// Blocks every in-map tile of `tiles` placed at (anchor_x, anchor_y), counting each once per call.
	footprint_change apply_object_footprint(map_data& map, int anchor_x, int anchor_y,
	                                        std::span<const footprint_offset> tiles);

	// Undoes one apply_object_footprint with the same anchor and tiles: each tile's count drops by one; a tile
	// at zero is no longer object-blocked. A tile with no count is left alone (nothing was applied there).
	footprint_change remove_object_footprint(map_data& map, int anchor_x, int anchor_y,
	                                         std::span<const footprint_offset> tiles);

	// Drops every object block on the map: the counts. Terrain blocking is untouched.
	void clear_object_footprints(map_data& map);

	// How many applied footprints block (x, y); 0 out of bounds or before any apply.
	[[nodiscard]] int object_block_count(const map_data& map, int x, int y);

} // namespace hb::shared::game
