#include "minimap.h"

#include "minimap_cache.h"
#include "panel.h"
#include "sprite.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace hb::client
{
	bool minimap::load(renderer& target, minimap_cache& cache, std::string_view prefix,
	                   const hb::shared::game::map_data& map)
	{
		m_cache = &cache;
		m_pyramid = nullptr;
		m_map = nullptr;
		m_view_mode = minimap_zoom::mid;
		if (map.width <= 0 || map.height <= 0)
		{
			return false;
		}
		// interior maps have no minimap group - the cache hands back nullptr; leave empty, draw no-ops
		m_pyramid = cache.acquire(target, prefix);
		if (m_pyramid == nullptr)
		{
			return false;
		}
		// the corner widget keeps its three levels above the full-view level 0; with one level it uses level 0
		m_widget_base = level_count() > 1 ? 1 : 0;
		m_map = &map;
		return true;
	}

	std::size_t minimap::level_count() const
	{
		return m_pyramid != nullptr ? m_pyramid->levels.size() : 0;
	}

	std::size_t minimap::level_for(minimap_zoom mode) const
	{
		switch (mode)
		{
		case minimap_zoom::zoomed_in:
			return m_widget_base; // finest level the corner widget uses (the full-view level 0 sits below it)
		case minimap_zoom::full_out:
			return level_count() - 1; // coarsest - the whole map at widget size
		case minimap_zoom::mid:
		default:
			// middle level, strictly between the widget's finest (m_widget_base) and coarsest (size-1)
			return m_widget_base + (level_count() - 1 - m_widget_base) / 2;
		}
	}

	double minimap::finest_px_per_tile() const
	{
		if (m_map == nullptr || level_count() == 0 || m_map->width <= 0)
		{
			return 0.0;
		}
		// level 0 is the highest-resolution view; its size is known from the archive before it is decoded
		const std::size_t finest = m_pyramid->full_view_failed ? m_widget_base : 0;
		return static_cast<double>(m_pyramid->levels[finest].width) / m_map->width;
	}

	minimap::covering_span minimap::cover_span(double start, double length, int level_extent)
	{
		// outward to whole pixels, kept inside the level: the dest is offset by the lead-in and clipped instead
		const int first = std::clamp(static_cast<int>(std::floor(start)), 0, level_extent);
		const int last = std::clamp(static_cast<int>(std::ceil(start + length)), first, level_extent);
		return covering_span{first, last - first, start - first};
	}

	void minimap::draw_view(renderer& target, const rect& dest_rect, double view_left_tile, double view_top_tile,
	                        double view_tiles_w, double view_tiles_h, sprite* marker, double player_tile_x,
	                        double player_tile_y, double marker_angle_degrees, std::size_t marker_frame)
	{
		if (m_map == nullptr || level_count() == 0 || view_tiles_w <= 0.0 || view_tiles_h <= 0.0)
		{
			return;
		}
		// the big map is the full view's only reader, so its first draw is where that level is decoded
		static_cast<void>(m_cache->ensure_full_view(target, *m_pyramid));
		const std::vector<minimap_pyramid::level>& levels = m_pyramid->levels;
		const double requested_px_per_tile =
			std::min(dest_rect.width / view_tiles_w, dest_rect.height / view_tiles_h);
		// the COARSEST decoded LOD that still covers the requested scale (downscale, never upscale-blur), else
		// the finest; a level with no texture (a full view that would not decode) is skipped
		std::size_t chosen = m_widget_base;
		for (std::size_t i = levels.size(); i-- > 0;)
		{
			if (levels[i].sheet == nullptr)
			{
				continue;
			}
			chosen = i;
			if (static_cast<double>(levels[i].width) / m_map->width >= requested_px_per_tile)
			{
				break;
			}
		}
		const minimap_pyramid::level& level = levels[chosen];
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
		// whole source pixels covering the view, placed at a float dest so the sub-pixel remainder is kept; the
		// clip trims the overhang (the same LOD-scaled blit as before, no longer rounded to source pixels)
		const covering_span span_x = cover_span(sx, sw, level.width);
		const covering_span span_y = cover_span(sy, sh, level.height);
		if (span_x.count <= 0 || span_y.count <= 0)
		{
			return;
		}
		target.push_clip(dest_rect);
		target.draw_tinted_scaled(*level.sheet, rect{span_x.first, span_y.first, span_x.count, span_y.count},
		                          static_cast<float>(dx - span_x.lead_in * dpx),
		                          static_cast<float>(dy - span_y.lead_in * dpy),
		                          static_cast<float>(span_x.count * dpx), static_cast<float>(span_y.count * dpy),
		                          untinted_color);
		if (marker != nullptr)
		{
			// the same clamped level->dest mapping, so the marker sits on its tile even when letterboxed
			const int mx = static_cast<int>(std::lround(dx + ((player_tile_x + tile_centre) * ppt_x - sx) * dpx));
			const int my = static_cast<int>(std::lround(dy + ((player_tile_y + tile_centre) * ppt_y - sy) * dpy));
			marker->draw_rotated(target, marker_frame, mx, my, marker_angle_degrees);
		}
		target.pop_clip();
	}

	void minimap::draw(renderer& target, const rect& widget_rect, double player_tile_x, double player_tile_y,
	                   sprite* marker, double marker_angle_degrees, std::size_t marker_frame)
	{
		if (m_map == nullptr || level_count() == 0)
		{
			return; // no pak for this map (e.g. an interior): draw nothing at all, not an empty framed box
		}

		target.fill_rect(widget_rect, ui_colors::minimap_frame_fill);

		{
			const minimap_pyramid::level& level = m_pyramid->levels[level_for(m_view_mode)];
			if (level.sheet == nullptr)
			{
				return;
			}

			// a widget-size window centred on the player, clamped to the level: the one clamp gives the whole map
			// at widget size and the sliding view with the marker off-centre only at an edge
			const double player_px = (player_tile_x + tile_centre) * level.width / m_map->width;
			const double player_py = (player_tile_y + tile_centre) * level.height / m_map->height;
			const int window_w = std::min(widget_rect.width, level.width);
			const int window_h = std::min(widget_rect.height, level.height);
			// the origin stays FRACTIONAL: clamping the float is continuous, so the edge engages without a jump
			const double source_x = std::clamp(player_px - window_w / 2.0, 0.0,
			                                   static_cast<double>(level.width - window_w));
			const double source_y = std::clamp(player_py - window_h / 2.0, 0.0,
			                                   static_cast<double>(level.height - window_h));
			// 1:1 into the widget, centred (letterboxed when a non-square map's window is the smaller)
			const rect dest{widget_rect.x + (widget_rect.width - window_w) / 2,
			                widget_rect.y + (widget_rect.height - window_h) / 2, window_w, window_h};
#ifdef DEF_CLAUDE_TESTING
			m_corner_view_probe = view_probe{source_x * m_map->width / level.width,
			                                 source_y * m_map->height / level.height,
			                                 source_x,
			                                 source_y,
			                                 player_tile_x,
			                                 player_tile_y,
			                                 static_cast<int>(level_for(m_view_mode))};
#endif

			// still 1:1: the whole pixels covering the window, pulled back by the sub-pixel lead-in and clipped
			// to the window, so the map slides by window pixels instead of ticking a level pixel at a time
			const covering_span span_x = cover_span(source_x, window_w, level.width);
			const covering_span span_y = cover_span(source_y, window_h, level.height);
			target.push_clip(widget_rect);
			target.draw_tinted_scaled(*level.sheet,
			                          rect{span_x.first, span_y.first, span_x.count, span_y.count},
			                          static_cast<float>(dest.x - span_x.lead_in),
			                          static_cast<float>(dest.y - span_y.lead_in),
			                          static_cast<float>(span_x.count), static_cast<float>(span_y.count),
			                          untinted_color);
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
				                 ui_colors::minimap_player_marker);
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
