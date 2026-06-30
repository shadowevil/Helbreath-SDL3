#include "minimap.h"

#include "panel.h"
#include "sprite.h"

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

constexpr color frame_background{0, 0, 0, 255};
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

	// Sprite 0 is the full-view level (the largest, e.g. 2096); the big map uses it for crisp close-in zoom,
	// the corner widget indexes above it (m_widget_base). Decode every level (full-view + 1048 / 524 / 170).
	for (std::size_t i = 0; i < pak.sprites.size(); ++i)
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
	// the corner widget keeps its original three levels (the ones above the full-view level 0). When only one
	// level loaded, there is no full-view level to skip, so the widget uses level 0.
	m_widget_base = m_levels.size() > 1 ? 1 : 0;
	m_map = &map;
	hb::log::info("minimap: {} level(s) from {}", m_levels.size(), pak_path.filename().string());
	return true;
}

std::size_t minimap::level_for(minimap_zoom mode) const
{
	switch (mode)
	{
	case minimap_zoom::zoomed_in:
		return m_widget_base; // finest level the corner widget uses (the full-view level 0 sits below it)
	case minimap_zoom::full_out:
		return m_levels.size() - 1; // coarsest - the whole map at widget size
	case minimap_zoom::mid:
	default:
		// middle level, strictly between the widget's finest (m_widget_base) and coarsest (size-1)
		return m_widget_base + (m_levels.size() - 1 - m_widget_base) / 2;
	}
}

double minimap::finest_px_per_tile() const
{
	if (m_map == nullptr || m_levels.empty() || m_map->width <= 0)
	{
		return 0.0;
	}
	return static_cast<double>(m_levels[0].width) / m_map->width; // level 0 is the highest-resolution view
}

void minimap::draw_view(renderer& target, const rect& dest_rect, double view_left_tile, double view_top_tile,
                        double view_tiles_w, double view_tiles_h, sprite* marker, int player_tile_x,
                        int player_tile_y, double marker_angle_degrees, std::size_t marker_frame)
{
	if (m_map == nullptr || m_levels.empty() || view_tiles_w <= 0.0 || view_tiles_h <= 0.0)
	{
		return;
	}
	const double requested_px_per_tile =
		std::min(dest_rect.width / view_tiles_w, dest_rect.height / view_tiles_h);
	// pick the COARSEST LOD whose native px/tile still covers the requested scale (so we downscale, never
	// upscale-blur, with the least bandwidth); fall back to the finest (level 0) when even it is below the
	// request - i.e. zoomed in past the sharpest level.
	std::size_t chosen = 0;
	for (std::size_t i = m_levels.size(); i-- > 0;)
	{
		chosen = i;
		if (static_cast<double>(m_levels[i].width) / m_map->width >= requested_px_per_tile)
		{
			break;
		}
	}
	const lod_level& level = m_levels[chosen];
	const double ppt_x = static_cast<double>(level.width) / m_map->width;   // level px per tile
	const double ppt_y = static_cast<double>(level.height) / m_map->height;
	// the requested view as source pixels in this level + the dest-per-source scale
	double sx = view_left_tile * ppt_x;
	double sy = view_top_tile * ppt_y;
	double sw = view_tiles_w * ppt_x;
	double sh = view_tiles_h * ppt_y;
	const double dpx = dest_rect.width / sw;
	const double dpy = dest_rect.height / sh;
	double dx = dest_rect.x;
	double dy = dest_rect.y;
	double dw = dest_rect.width;
	double dh = dest_rect.height;
	// clamp the source into the level, letterboxing the dest (the view can exceed a small map when fully out)
	if (sx < 0.0)
	{
		dx -= sx * dpx;
		dw += sx * dpx;
		sw += sx;
		sx = 0.0;
	}
	if (sy < 0.0)
	{
		dy -= sy * dpy;
		dh += sy * dpy;
		sh += sy;
		sy = 0.0;
	}
	if (sx + sw > level.width)
	{
		const double over = sx + sw - level.width;
		dw -= over * dpx;
		sw -= over;
	}
	if (sy + sh > level.height)
	{
		const double over = sy + sh - level.height;
		dh -= over * dpy;
		sh -= over;
	}
	if (sw <= 0.0 || sh <= 0.0)
	{
		return;
	}
	target.push_clip(dest_rect);
	target.draw_scaled(*level.sheet,
	                   rect{static_cast<int>(std::lround(sx)), static_cast<int>(std::lround(sy)),
	                        static_cast<int>(std::lround(sw)), static_cast<int>(std::lround(sh))},
	                   rect{static_cast<int>(std::lround(dx)), static_cast<int>(std::lround(dy)),
	                        static_cast<int>(std::lround(dw)), static_cast<int>(std::lround(dh))});
	if (marker != nullptr)
	{
		// the player tile -> on-screen px through the SAME (clamped) level->dest mapping, so the marker sits
		// exactly on its tile even when the map is letterboxed.
		const int mx = static_cast<int>(std::lround(dx + ((player_tile_x + 0.5) * ppt_x - sx) * dpx));
		const int my = static_cast<int>(std::lround(dy + ((player_tile_y + 0.5) * ppt_y - sy) * dpy));
		marker->draw_rotated(target, marker_frame, mx, my, marker_angle_degrees);
	}
	target.pop_clip();
}

void minimap::draw(renderer& target, const rect& widget_rect, int player_tile_x, int player_tile_y,
                   sprite* marker, double marker_angle_degrees, std::size_t marker_frame)
{
	if (m_map == nullptr || m_levels.empty())
	{
		return; // no pak for this map (e.g. an interior): draw nothing at all, not an empty framed box
	}

	target.fill_rect(widget_rect, frame_background);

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
		if (marker != nullptr)
		{
			// the facing arrow, rotated to the player's heading and centered on the player position
			marker->draw_rotated(target, marker_frame, marker_x, marker_y, marker_angle_degrees);
		}
		else
		{
			// fallback dot when no marker sprite is supplied
			target.fill_rect(rect{marker_x - player_marker_half, marker_y - player_marker_half,
			                      player_marker_size, player_marker_size},
			                 player_marker);
		}
		target.pop_clip();
	}

	// no outline: the in-world screen draws a decorative frame over the widget that provides the border
}

void minimap::cycle_zoom(int steps)
{
	const int lowest = static_cast<int>(minimap_zoom::full_out);
	const int highest = static_cast<int>(minimap_zoom::zoomed_in);
	const int next = std::clamp(static_cast<int>(m_view_mode) + steps, lowest, highest);
	m_view_mode = static_cast<minimap_zoom>(next);
}

} // namespace hb::client
