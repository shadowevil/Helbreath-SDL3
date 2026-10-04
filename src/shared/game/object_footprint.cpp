#include "shared/game/object_footprint.h"

#include <cstddef>

namespace hb::shared::game
{

	footprint_change apply_object_footprint(map_data& map, int anchor_x, int anchor_y,
	                                        std::span<const footprint_offset> tiles)
	{
		footprint_change change;
		if (map.object_block_counts.size() != map.attributes.size())
		{
			map.object_block_counts.assign(map.attributes.size(), 0);
		}
		for (const footprint_offset& tile : tiles)
		{
			const int x = anchor_x + tile.dx;
			const int y = anchor_y + tile.dy;
			if (!map.in_bounds(x, y))
			{
				++change.off_map;
				continue;
			}
			const std::size_t at = map.index(x, y);
			if (map.object_block_counts[at] < object_block_count_max)
			{
				++map.object_block_counts[at];
			}
			map.attributes[at] = static_cast<std::uint8_t>(map.attributes[at] | map_flags::object_blocked);
			++change.changed;
		}
		return change;
	}

	footprint_change remove_object_footprint(map_data& map, int anchor_x, int anchor_y,
	                                         std::span<const footprint_offset> tiles)
	{
		footprint_change change;
		for (const footprint_offset& tile : tiles)
		{
			const int x = anchor_x + tile.dx;
			const int y = anchor_y + tile.dy;
			if (!map.in_bounds(x, y))
			{
				++change.off_map;
				continue;
			}
			const std::size_t at = map.index(x, y);
			// no count: never applied here; a saturated count no longer knows when the last object left
			if (at >= map.object_block_counts.size() || map.object_block_counts[at] == 0 ||
			    map.object_block_counts[at] == object_block_count_max)
			{
				continue;
			}
			--map.object_block_counts[at];
			if (map.object_block_counts[at] == 0)
			{
				map.attributes[at] = static_cast<std::uint8_t>(map.attributes[at] & ~map_flags::object_blocked);
			}
			++change.changed;
		}
		return change;
	}

	void clear_object_footprints(map_data& map)
	{
		for (std::uint8_t& flags : map.attributes)
		{
			flags = static_cast<std::uint8_t>(flags & ~map_flags::object_blocked);
		}
		map.object_block_counts.clear();
	}

	int object_block_count(const map_data& map, int x, int y)
	{
		if (!map.in_bounds(x, y))
		{
			return 0;
		}
		const std::size_t at = map.index(x, y);
		if (at >= map.object_block_counts.size())
		{
			return 0;
		}
		return map.object_block_counts[at];
	}

} // namespace hb::shared::game
