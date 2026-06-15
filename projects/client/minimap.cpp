#include "minimap.h"

#include "shared/game/pak.h"
#include "shared/util/log.h"

#include <stb/stb_image.h>

#include <algorithm>
#include <cmath>
#include <exception>

namespace hb::client
{
namespace
{

constexpr int frame_border_thickness = 1;
constexpr color frame_background{0, 0, 0, 255};
constexpr color frame_border{220, 220, 200, 255};
constexpr color player_marker{255, 80, 80, 255};
constexpr int player_marker_half = 2;
constexpr int player_marker_size = player_marker_half * 2 + 1;

} // namespace

bool minimap::load(renderer& target, const std::filesystem::path& pak_path,
                   const hb::shared::game::map_data& map)
{
	m_levels.clear();
	m_map = nullptr;
	m_view_mode = minimap_zoom::mid;
	if (map.width <= 0 || map.height <= 0)
	{
		return false;
	}

	hb::shared::pak::pak_file pak;
	try
	{
		pak = hb::shared::pak::load(pak_path);
	}
	catch (const std::exception&)
	{
		return false; // interior maps have no pak - leave empty, draw is a clean no-op
	}

	// Sprite 0 is the full-view level (the largest, e.g. 2096) used by the future full-screen map - the
	// corner widget never needs it, so skip it and decode only the minimap levels (1048 / 524 / 170).
	for (std::size_t i = 1; i < pak.sprites.size(); ++i)
	{
		const hb::shared::pak::sprite& source = pak.sprites[i];
		int width = 0, height = 0, channels = 0;
		stbi_uc* pixels = stbi_load_from_memory(source.image_data.data(),
		                                        static_cast<int>(source.image_data.size()), &width,
		                                        &height, &channels, 4);
		if (pixels == nullptr)
		{
			hb::log::warning("minimap: level {} decode failed in {}: {}", i, pak_path.filename().string(),
			                 stbi_failure_reason());
			m_levels.clear();
			return false;
		}
		lod_level level;
		level.sheet = target.create_texture(pixels, width, height);
		level.width = width;
		level.height = height;
		stbi_image_free(pixels);
		m_levels.push_back(std::move(level));
	}

	if (m_levels.empty())
	{
		return false;
	}
	m_map = &map;
	hb::log::info("minimap: {} level(s) from {}", m_levels.size(), pak_path.filename().string());
	return true;
}

std::size_t minimap::level_for(minimap_zoom mode) const
{
	switch (mode)
	{
	case minimap_zoom::zoomed_in:
		return 0; // finest minimap level
	case minimap_zoom::full_out:
		return m_levels.size() - 1; // coarsest - the whole map at widget size
	case minimap_zoom::mid:
	default:
		// middle level (index 1 for the standard three); (size-1)/2 keeps mid strictly between the
		// finest (0) and coarsest (size-1) for any level count
		return (m_levels.size() - 1) / 2;
	}
}

void minimap::draw(renderer& target, const rect& widget_rect, int player_tile_x, int player_tile_y)
{
	target.fill_rect(widget_rect, frame_background);

	if (m_map != nullptr && !m_levels.empty())
	{
		const lod_level& level = m_levels[level_for(m_view_mode)];

		// Player's pixel position within this level (level pixels), and a window of up to the widget
		// size centered on it, clamped to the level bounds. The single clamped window gives the whole
		// behaviour: a level the size of the widget shows the whole map (marker rides to the player);
		// a finer level shows a player-centered window that slides, and the marker only leaves the
		// center when the window hits a map edge.
		const double player_px = (player_tile_x + 0.5) * level.width / m_map->width;
		const double player_py = (player_tile_y + 0.5) * level.height / m_map->height;
		const int window_w = std::min(widget_rect.width, level.width);
		const int window_h = std::min(widget_rect.height, level.height);
		const int source_x = std::clamp(static_cast<int>(std::lround(player_px - window_w / 2.0)), 0,
		                                level.width - window_w);
		const int source_y = std::clamp(static_cast<int>(std::lround(player_py - window_h / 2.0)), 0,
		                                level.height - window_h);
		const rect source{source_x, source_y, window_w, window_h};
		// 1:1 into the widget, centered (letterboxed when the window is smaller than the widget, e.g.
		// a non-square map's whole-map level).
		const rect dest{widget_rect.x + (widget_rect.width - window_w) / 2,
		                widget_rect.y + (widget_rect.height - window_h) / 2, window_w, window_h};

		target.push_clip(widget_rect);
		target.draw_scaled(*level.sheet, source, dest);
		const int marker_x = dest.x + static_cast<int>(std::lround(player_px - source_x));
		const int marker_y = dest.y + static_cast<int>(std::lround(player_py - source_y));
		target.fill_rect(rect{marker_x - player_marker_half, marker_y - player_marker_half,
		                      player_marker_size, player_marker_size},
		                 player_marker);
		target.pop_clip();
	}

	target.fill_rect(rect{widget_rect.x, widget_rect.y, widget_rect.width, frame_border_thickness},
	                 frame_border);
	target.fill_rect(rect{widget_rect.x, widget_rect.y + widget_rect.height - frame_border_thickness,
	                      widget_rect.width, frame_border_thickness},
	                 frame_border);
	target.fill_rect(rect{widget_rect.x, widget_rect.y, frame_border_thickness, widget_rect.height},
	                 frame_border);
	target.fill_rect(rect{widget_rect.x + widget_rect.width - frame_border_thickness, widget_rect.y,
	                      frame_border_thickness, widget_rect.height},
	                 frame_border);
}

void minimap::cycle_zoom(int steps)
{
	const int lowest = static_cast<int>(minimap_zoom::full_out);
	const int highest = static_cast<int>(minimap_zoom::zoomed_in);
	const int next = std::clamp(static_cast<int>(m_view_mode) + steps, lowest, highest);
	m_view_mode = static_cast<minimap_zoom>(next);
}

} // namespace hb::client
