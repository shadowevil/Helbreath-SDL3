#include "shared/game/tile_flags.h"

#include <cstddef>

namespace hb::shared::game
{

	bool set_tile_flag(map_data& map, int x, int y, tile_flag flag)
	{
		if (!map.in_bounds(x, y))
		{
			return false;
		}
		if (map.tile_flag_bits.size() != map.attributes.size())
		{
			map.tile_flag_bits.assign(map.attributes.size(), 0);
		}
		std::uint8_t& bits = map.tile_flag_bits[map.index(x, y)];
		bits = static_cast<std::uint8_t>(bits | tile_flag_bit(flag));
		return true;
	}

	bool clear_tile_flag(map_data& map, int x, int y, tile_flag flag)
	{
		if (!map.in_bounds(x, y))
		{
			return false;
		}
		const std::size_t at = map.index(x, y);
		if (at < map.tile_flag_bits.size())
		{
			map.tile_flag_bits[at] = static_cast<std::uint8_t>(map.tile_flag_bits[at] & ~tile_flag_bit(flag));
		}
		return true;
	}

	bool has_tile_flag(const map_data& map, int x, int y, tile_flag flag)
	{
		if (!map.in_bounds(x, y))
		{
			return false;
		}
		const std::size_t at = map.index(x, y);
		return at < map.tile_flag_bits.size() && (map.tile_flag_bits[at] & tile_flag_bit(flag)) != 0;
	}

	bool is_no_damage_tile(const map_data& map, int x, int y)
	{
		return has_tile_flag(map, x, y, tile_flag::no_damage);
	}

	void clear_tile_flags(map_data& map)
	{
		map.tile_flag_bits.clear();
	}

} // namespace hb::shared::game
