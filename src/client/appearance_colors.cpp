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

	// the plain colour of a luminance-mode row (skin, underwear and hair rows always are)
	static color plain_color(const palette_tint& tint)
	{
		return color{static_cast<std::uint8_t>(tint.r), static_cast<std::uint8_t>(tint.g),
		             static_cast<std::uint8_t>(tint.b)};
	}

	palette_tint color_of(game::appearance_usage usage, std::uint16_t id)
	{
		const std::vector<net::appearance_color_cache_row>& rows = stored_palette();
		const std::uint16_t settled = net::appearance_color_or_first(rows, usage, id);
		for (const net::appearance_color_cache_row& row : rows)
		{
			if (row.usage == static_cast<std::uint8_t>(usage) && row.id == settled)
			{
				return palette_tint{static_cast<game::tint_blend>(row.blend_mode), row.red, row.green, row.blue};
			}
		}
		return palette_tint{game::tint_blend::luminance, untinted_color.r, untinted_color.g, untinted_color.b};
	}

	appearance_tints tints_for(const game::appearance& look)
	{
		return {plain_color(color_of(game::appearance_usage::skin, look.skin)),
		        plain_color(color_of(game::appearance_usage::underwear, look.underwear_color)),
		        plain_color(color_of(game::appearance_usage::hair, look.hair_color))};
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
