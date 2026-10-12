#include "appearance_colors.h"

#include <utility>

namespace hb::client::appearance
{
	namespace net = hb::shared::net;
	namespace game = hb::shared::game;

	// A free-function API (the item_catalog pattern), so the palette has no class to live in; the anonymous
	// namespace is its only encapsulation.
	namespace
	{
		std::vector<net::appearance_color_cache_row>& stored_palette()
		{
			static std::vector<net::appearance_color_cache_row> rows;
			return rows;
		}
	} // namespace

	void set_palette(std::vector<net::appearance_color_cache_row> rows)
	{
		stored_palette() = std::move(rows);
	}

	color color_of(game::appearance_usage usage, std::uint16_t id)
	{
		const std::vector<net::appearance_color_cache_row>& rows = stored_palette();
		const std::uint16_t settled = net::appearance_color_or_first(rows, usage, id);
		for (const net::appearance_color_cache_row& row : rows)
		{
			if (row.usage == static_cast<std::uint8_t>(usage) && row.id == settled)
			{
				return color{row.red, row.green, row.blue};
			}
		}
		return untinted_color;
	}

	appearance_tints tints_for(const game::appearance& look)
	{
		return {color_of(game::appearance_usage::skin, look.skin),
		        color_of(game::appearance_usage::underwear, look.underwear_color),
		        color_of(game::appearance_usage::hair, look.hair_color)};
	}

	std::vector<std::uint16_t> ids_of(game::appearance_usage usage)
	{
		std::vector<std::uint16_t> ids;
		for (const net::appearance_color_cache_row& row : stored_palette())
		{
			if (row.usage == static_cast<std::uint8_t>(usage))
			{
				ids.push_back(row.id); // the blob is sorted by (usage, id), so these ascend
			}
		}
		return ids;
	}

} // namespace hb::client::appearance
