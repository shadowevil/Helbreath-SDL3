#include "map_view.h"

#include "map_document.h"
#include "tile_sheets.h"

#include "shared/game/map_file.h"
#include "shared/game/tile_registry.h"

#include <algorithm>
#include <cmath>

namespace hb::tools::mapedit
{

namespace
{

constexpr float zoom_step = 1.2f;        // per wheel notch
constexpr float initial_max_zoom = 2.0f; // never open a small map blown up past this
constexpr float grid_min_tile_pixels = 9.0f;

constexpr std::uint8_t overlay_alpha = 95;
constexpr std::uint8_t ghost_alpha = 120;

struct rgba
{
	std::uint8_t r;
	std::uint8_t g;
	std::uint8_t b;
	std::uint8_t a;
};

constexpr rgba blocked_color{220, 50, 50, overlay_alpha};
constexpr rgba farm_color{210, 175, 45, overlay_alpha};
constexpr rgba water_color{50, 120, 225, overlay_alpha};
constexpr rgba grid_color{255, 255, 255, 38};

constexpr rgba brush_outline{90, 230, 120, 255};
constexpr rgba dropper_outline{80, 210, 230, 255};
constexpr rgba eraser_outline{240, 150, 60, 255};
constexpr rgba blocker_outline{235, 70, 70, 255};
constexpr rgba clone_outline{185, 125, 240, 255};
constexpr rgba outline_shadow{20, 20, 24, 220};

constexpr rgba selection_outline{255, 255, 255, 235};
constexpr rgba selection_fill{255, 255, 255, 40};

int floor_to_int(double value)
{
	return static_cast<int>(std::floor(value));
}

void set_color(SDL_Renderer* renderer, const rgba& color)
{
	SDL_SetRenderDrawColor(renderer, color.r, color.g, color.b, color.a);
}

rgba outline_for(tool active)
{
	switch (active)
	{
	case tool::brush: return brush_outline;
	case tool::dropper: return dropper_outline;
	case tool::eraser: return eraser_outline;
	case tool::blocker: return blocker_outline;
	case tool::clone: return clone_outline;
	default: return brush_outline;
	}
}

} // namespace

double map_view::world_x_at_screen(float screen_x) const
{
	const double center_screen = static_cast<double>(m_viewport.x) + m_viewport.w * 0.5;
	return m_center_world_x + (static_cast<double>(screen_x) - center_screen) / m_zoom;
}

double map_view::world_y_at_screen(float screen_y) const
{
	const double center_screen = static_cast<double>(m_viewport.y) + m_viewport.h * 0.5;
	return m_center_world_y + (static_cast<double>(screen_y) - center_screen) / m_zoom;
}

float map_view::screen_x_of_world(double world_x) const
{
	const double center_screen = static_cast<double>(m_viewport.x) + m_viewport.w * 0.5;
	return static_cast<float>(center_screen + (world_x - m_center_world_x) * m_zoom);
}

float map_view::screen_y_of_world(double world_y) const
{
	const double center_screen = static_cast<double>(m_viewport.y) + m_viewport.h * 0.5;
	return static_cast<float>(center_screen + (world_y - m_center_world_y) * m_zoom);
}

void map_view::frame_map(int map_width, int map_height)
{
	if (map_width <= 0 || map_height <= 0) return;
	const double world_width = static_cast<double>(map_width) * tile_pixels;
	const double world_height = static_cast<double>(map_height) * tile_pixels;
	m_center_world_x = world_width * 0.5;
	m_center_world_y = world_height * 0.5;

	const float fit_x = static_cast<float>(m_viewport.w / world_width);
	const float fit_y = static_cast<float>(m_viewport.h / world_height);
	m_zoom = std::clamp(std::min(fit_x, fit_y), min_zoom, initial_max_zoom);
}

void map_view::zoom_at(float screen_x, float screen_y, int wheel_steps)
{
	if (wheel_steps == 0) return;
	const double world_x_before = world_x_at_screen(screen_x);
	const double world_y_before = world_y_at_screen(screen_y);

	const float factor = std::pow(zoom_step, static_cast<float>(wheel_steps));
	m_zoom = std::clamp(m_zoom * factor, min_zoom, max_zoom);

	// Shift the center so the world point under the cursor stays under the cursor.
	m_center_world_x += world_x_before - world_x_at_screen(screen_x);
	m_center_world_y += world_y_before - world_y_at_screen(screen_y);
}

void map_view::pan(float screen_dx, float screen_dy)
{
	m_center_world_x -= static_cast<double>(screen_dx) / m_zoom;
	m_center_world_y -= static_cast<double>(screen_dy) / m_zoom;
}

bool map_view::screen_to_tile(float screen_x, float screen_y, int& tile_x, int& tile_y) const
{
	tile_x = floor_to_int(world_x_at_screen(screen_x) / tile_pixels);
	tile_y = floor_to_int(world_y_at_screen(screen_y) / tile_pixels);
	return screen_x >= m_viewport.x && screen_x < m_viewport.x + m_viewport.w &&
	       screen_y >= m_viewport.y && screen_y < m_viewport.y + m_viewport.h;
}

SDL_FRect map_view::tile_screen_rect(int tile_x, int tile_y) const
{
	const float left = screen_x_of_world(static_cast<double>(tile_x) * tile_pixels);
	const float top = screen_y_of_world(static_cast<double>(tile_y) * tile_pixels);
	const float size = tile_pixels * m_zoom;
	return SDL_FRect{left, top, size, size};
}

void map_view::render_map(SDL_Renderer* renderer, tile_sheets& sheets,
                          const map_document& document, const editor_state& state) const
{
	if (!document.is_loaded()) return;

	const int width = document.width();
	const int height = document.height();
	const int tx0 = std::max(0, floor_to_int(world_x_at_screen(m_viewport.x) / tile_pixels));
	const int ty0 = std::max(0, floor_to_int(world_y_at_screen(m_viewport.y) / tile_pixels));
	const int tx1 = std::min(width - 1,
	                         floor_to_int(world_x_at_screen(m_viewport.x + m_viewport.w) / tile_pixels));
	const int ty1 = std::min(height - 1,
	                         floor_to_int(world_y_at_screen(m_viewport.y + m_viewport.h) / tile_pixels));

	// Ground tiles.
	resolved_tile art;
	for (int ty = ty0; ty <= ty1; ++ty)
	{
		for (int tx = tx0; tx <= tx1; ++tx)
		{
			const std::uint16_t id = document.tile_at(tx, ty);
			if (id == hb::shared::game::tile_registry::none) continue;
			if (!sheets.resolve(id, art) || art.texture == nullptr) continue;
			const SDL_FRect source{static_cast<float>(art.frame.x), static_cast<float>(art.frame.y),
			                       static_cast<float>(art.frame.width),
			                       static_cast<float>(art.frame.height)};
			const SDL_FRect dest = tile_screen_rect(tx, ty);
			SDL_RenderTexture(renderer, art.texture, &source, &dest);
		}
	}

	// Attribute overlays (semi-transparent fills; a tile may carry several at once).
	if (state.overlays.any())
	{
		SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
		for (int ty = ty0; ty <= ty1; ++ty)
		{
			for (int tx = tx0; tx <= tx1; ++tx)
			{
				const std::uint8_t attribute = document.attribute_at(tx, ty);
				if (attribute == hb::shared::game::map_flags::none) continue;
				const SDL_FRect dest = tile_screen_rect(tx, ty);
				if (state.overlays.blocked && (attribute & hb::shared::game::map_flags::blocked) != 0)
				{
					set_color(renderer, blocked_color);
					SDL_RenderFillRect(renderer, &dest);
				}
				if (state.overlays.farm && (attribute & hb::shared::game::map_flags::farm) != 0)
				{
					set_color(renderer, farm_color);
					SDL_RenderFillRect(renderer, &dest);
				}
				if (state.overlays.water && (attribute & hb::shared::game::map_flags::water) != 0)
				{
					set_color(renderer, water_color);
					SDL_RenderFillRect(renderer, &dest);
				}
			}
		}
	}

	// Tile grid (only worth drawing when cells are large enough to read).
	if (state.show_grid && tile_pixels * m_zoom >= grid_min_tile_pixels)
	{
		SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
		set_color(renderer, grid_color);
		for (int tx = tx0; tx <= tx1 + 1; ++tx)
		{
			const float x = screen_x_of_world(static_cast<double>(tx) * tile_pixels);
			SDL_RenderLine(renderer, x, m_viewport.y, x, m_viewport.y + m_viewport.h);
		}
		for (int ty = ty0; ty <= ty1 + 1; ++ty)
		{
			const float y = screen_y_of_world(static_cast<double>(ty) * tile_pixels);
			SDL_RenderLine(renderer, m_viewport.x, y, m_viewport.x + m_viewport.w, y);
		}
	}
}

void map_view::render_cursor(SDL_Renderer* renderer, tile_sheets& sheets,
                             const map_document& document, const editor_state& state,
                             int hover_tile_x, int hover_tile_y) const
{
	if (!document.in_bounds(hover_tile_x, hover_tile_y)) return;

	// Clone with a captured selection: preview the whole clip footprint, not a single cell.
	if (state.active == tool::clone && state.clip.valid())
	{
		render_clip_ghost(renderer, sheets, state.clip, hover_tile_x, hover_tile_y);
		return;
	}

	const SDL_FRect dest = tile_screen_rect(hover_tile_x, hover_tile_y);

	// Brush: ghost the foreground tile so the next stamp is previewed in place.
	if (state.active == tool::brush)
	{
		resolved_tile art;
		if (sheets.resolve(state.foreground_tile, art) && art.texture != nullptr)
		{
			const SDL_FRect source{static_cast<float>(art.frame.x), static_cast<float>(art.frame.y),
			                       static_cast<float>(art.frame.width),
			                       static_cast<float>(art.frame.height)};
			SDL_SetTextureAlphaMod(art.texture, ghost_alpha);
			SDL_RenderTexture(renderer, art.texture, &source, &dest);
			SDL_SetTextureAlphaMod(art.texture, 255);
		}
	}

	// A dark backing rect under a bright outline so the cursor reads over any tile.
	SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
	const SDL_FRect shadow{dest.x - 1.0f, dest.y - 1.0f, dest.w + 2.0f, dest.h + 2.0f};
	set_color(renderer, outline_shadow);
	SDL_RenderRect(renderer, &shadow);
	set_color(renderer, outline_for(state.active));
	SDL_RenderRect(renderer, &dest);
}

void map_view::render_clip_ghost(SDL_Renderer* renderer, tile_sheets& sheets,
                                 const clone_clip& clip, int anchor_tile_x, int anchor_tile_y) const
{
	resolved_tile art;
	for (int cy = 0; cy < clip.height; ++cy)
	{
		for (int cx = 0; cx < clip.width; ++cx)
		{
			const std::uint16_t id =
				clip.tiles[static_cast<std::size_t>(cy) * static_cast<std::size_t>(clip.width) +
				           static_cast<std::size_t>(cx)];
			if (id == hb::shared::game::tile_registry::none) continue;
			if (!sheets.resolve(id, art) || art.texture == nullptr) continue;
			const SDL_FRect source{static_cast<float>(art.frame.x), static_cast<float>(art.frame.y),
			                       static_cast<float>(art.frame.width),
			                       static_cast<float>(art.frame.height)};
			const SDL_FRect dest = tile_screen_rect(anchor_tile_x + cx, anchor_tile_y + cy);
			SDL_SetTextureAlphaMod(art.texture, ghost_alpha);
			SDL_RenderTexture(renderer, art.texture, &source, &dest);
			SDL_SetTextureAlphaMod(art.texture, 255);
		}
	}

	const SDL_FRect top_left = tile_screen_rect(anchor_tile_x, anchor_tile_y);
	const float cell = tile_pixels * m_zoom;
	const SDL_FRect footprint{top_left.x, top_left.y, cell * static_cast<float>(clip.width),
	                          cell * static_cast<float>(clip.height)};
	SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
	const SDL_FRect shadow{footprint.x - 1.0f, footprint.y - 1.0f, footprint.w + 2.0f,
	                       footprint.h + 2.0f};
	set_color(renderer, outline_shadow);
	SDL_RenderRect(renderer, &shadow);
	set_color(renderer, clone_outline);
	SDL_RenderRect(renderer, &footprint);
}

void map_view::render_selection_outline(SDL_Renderer* renderer, int tile_x0, int tile_y0,
                                        int tile_x1, int tile_y1) const
{
	const int left = std::min(tile_x0, tile_x1);
	const int top = std::min(tile_y0, tile_y1);
	const int width = std::abs(tile_x1 - tile_x0) + 1;
	const int height = std::abs(tile_y1 - tile_y0) + 1;
	const SDL_FRect top_left = tile_screen_rect(left, top);
	const float cell = tile_pixels * m_zoom;
	const SDL_FRect rect{top_left.x, top_left.y, cell * static_cast<float>(width),
	                     cell * static_cast<float>(height)};

	SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
	set_color(renderer, selection_fill);
	SDL_RenderFillRect(renderer, &rect);
	set_color(renderer, selection_outline);
	SDL_RenderRect(renderer, &rect);
}

} // namespace hb::tools::mapedit
