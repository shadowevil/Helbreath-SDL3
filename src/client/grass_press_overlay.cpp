#include "grass_press_overlay.h"

#include "grass_bake.h"
#include "grass_field.h"
#include "grass_gpu.h"
#include "world_colors.h"

#include <algorithm>
#include <cmath>

namespace hb::client
{
#ifdef DEF_CLAUDE_TESTING
	namespace
	{
		constexpr int page_side = static_cast<int>(grass_press_page_side_px);
		constexpr std::size_t floats_per_px = grass_press_px_bytes / sizeof(float);
		constexpr std::size_t floats_per_page = static_cast<std::size_t>(grass_press_page_px) * floats_per_px;
		constexpr std::size_t strength_at = 0;
		constexpr std::size_t body_at = 1;
		constexpr std::size_t push_at = 2;
		constexpr std::size_t red_at = 0;
		constexpr std::size_t green_at = 1;
		constexpr std::size_t blue_at = 2;
		constexpr std::size_t alpha_at = 3;

		void put(std::span<std::uint8_t> pixels, int x, int y, const color& shade, double share)
		{
			const std::size_t at = (static_cast<std::size_t>(y) * page_side + x) * rgba_bytes_per_pixel;
			pixels[at + red_at] = shade.r;
			pixels[at + green_at] = shade.g;
			pixels[at + blue_at] = shade.b;
			pixels[at + alpha_at] = static_cast<std::uint8_t>(std::lround(shade.a * std::clamp(share, 0.0, 1.0)));
		}
	}

	void grass_press_overlay::draw(renderer& target, const grass_field& field, bool on)
	{
		if (!on)
		{
			m_pages.clear();
			m_serial = 0;
			return;
		}
		target.want_grass_press_map();
		std::uint64_t serial = 0;
		const std::span<const float> map = target.grass_press_map(serial);
		if (serial != m_serial)
		{
			m_serial = serial;
			rebuild(target, field, map);
		}
		const int wide = field.map_width();
		const rect whole{0, 0, page_side, page_side};
		for (const auto& [tile, page] : m_pages)
		{
			const int tile_x = static_cast<int>(tile % static_cast<std::size_t>(wide));
			const int tile_y = static_cast<int>(tile / static_cast<std::size_t>(wide));
			target.draw(*page, whole, field.origin_x() + tile_x * page_side, field.origin_y() + tile_y * page_side);
		}
	}

	void grass_press_overlay::rebuild(renderer& target, const grass_field& field, std::span<const float> map)
	{
		// the tiles paged now, read from the copy: a page remapped since it was taken shows a frame late
		m_pages.clear();
		for (const std::size_t tile : field.paged_tiles())
		{
			const std::size_t first = static_cast<std::size_t>(field.page_of(tile)) * floats_per_page;
			if (first + floats_per_page > map.size())
			{
				continue; // the copy predates this page
			}
			paint_page(map.subspan(first, floats_per_page));
			m_pages.emplace(tile, target.create_texture(m_pixels.data(), page_side, page_side));
		}
	}

	void grass_press_overlay::paint_page(std::span<const float> page)
	{
		m_pixels.assign(static_cast<std::size_t>(grass_press_page_px) * rgba_bytes_per_pixel, 0);
		const auto value = [&](int x, int y, std::size_t which)
		{ return static_cast<double>(page[(static_cast<std::size_t>(y) * page_side + x) * floats_per_px + which]); };
		for (int y = 0; y < page_side; ++y)
		{
			for (int x = 0; x < page_side; ++x)
			{
				const double strength = value(x, y, strength_at);
				const double body = value(x, y, body_at);
				if (strength <= 0.0)
				{
					continue;
				}
				// the press is the stronger of a body's and an object's: the colour says whose
				put(m_pixels, x, y, body >= strength ? world_colors::debug_press_body : world_colors::debug_press_object,
				    strength);
			}
		}
		// the push: from each tick's centre toward the side the blades go, to the cell's edge for the most a press pushes
		constexpr int tick_reach = tick_half - 1;
		for (int y = tick_half; y < page_side; y += tick_spacing)
		{
			for (int x = tick_half; x < page_side; x += tick_spacing)
			{
				const double push = value(x, y, push_at);
				if (std::abs(push) < min_tick_push_px)
				{
					continue;
				}
				const int length = static_cast<int>(std::lround(std::abs(push) / grass_bake::max_press_px * tick_reach));
				const int step = push < 0.0 ? -1 : 1;
				for (int i = 0; i <= length; ++i)
				{
					put(m_pixels, x + i * step, y, world_colors::debug_press_push, 1.0);
				}
				// a bar across the tip, so the tick reads as an arrow
				const int tip_x = x + length * step;
				put(m_pixels, tip_x, y - 1, world_colors::debug_press_push, 1.0);
				put(m_pixels, tip_x, y + 1, world_colors::debug_press_push, 1.0);
			}
		}
	}
#endif
}
