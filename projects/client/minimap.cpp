#include "minimap.h"

#include "shared/game/tile_registry.h"
#include "shared/util/log.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

#ifdef DEF_CLAUDE_TESTING
#include <chrono>
#endif

namespace hb::client
{
namespace
{

constexpr int tile_pixels = 32;  // a ground tile is 32x32 in the source art
constexpr int rgba_bytes = 4;    // bytes per RGBA pixel
constexpr int frame_border_thickness = 1;

// A minimap "chunk" is this many tiles square. The zoomed-in modes show 1 chunk and 2x2 chunks.
constexpr int minimap_chunk_tiles = 32;

// Coarse base: the whole-map overview shown in full-map mode. Kept small - its longest side is
// capped, which sets pixels-per-tile. (Box-averaging reads every source pixel regardless of output
// size, so a low-res base is not cheaper to bake, just cheaper to store - hence the incremental bake.)
constexpr int coarse_dim_cap = 1024;
constexpr int max_coarse_pixels_per_tile = 8;
constexpr int coarse_dim_limit = 4096; // refuse a coarse base larger than this (no real map hits it)
constexpr int coarse_fill_frames = 150; // spread the bake over ~this many frames (no entry freeze)
constexpr int coarse_upload_every = 12;  // re-upload the partially-baked base this often (progressive)

// player location marker (a small filled square)
constexpr int player_marker_half = 2;
constexpr int player_marker_size = player_marker_half * 2 + 1;

#ifdef DEF_CLAUDE_TESTING
constexpr int logged_bake_bands = 3; // log the first few bands to confirm each frame's bake is small
#endif

// One decoded RGBA source cell averaged down into a bake x bake block at (dest_x, dest_y) of the
// overview buffer; transparent if the cell is missing / not a real 32x32 tile (a corrupt pak must
// not read out of bounds).
} // namespace

void minimap::begin_build(tile_sheet_set sheets, const hb::shared::game::map_data& map)
{
	m_coarse_texture.reset();
	m_coarse.clear();
	m_sheets.reset();
	m_map = nullptr;
	m_coarse_complete = false;
	m_bake_row = 0;
	m_updates_since_upload = 0;
	m_view_mode = minimap_zoom::two_by_two; // default zoom: a 2x2-chunk window
#ifdef DEF_CLAUDE_TESTING
	m_bands_baked = 0;
	m_bake_total_ms = 0.0;
#endif

	if (map.width <= 0 || map.height <= 0)
	{
		return;
	}

	const int longest_side = std::max(map.width, map.height);
	m_coarse_px = std::clamp(coarse_dim_cap / longest_side, 1, max_coarse_pixels_per_tile);
	m_coarse_width = map.width * m_coarse_px;
	m_coarse_height = map.height * m_coarse_px;
	if (m_coarse_width > coarse_dim_limit || m_coarse_height > coarse_dim_limit)
	{
		hb::log::warning("minimap: map {}x{} tiles too large for a coarse base - no minimap", map.width,
		                 map.height);
		return;
	}

	m_map = &map;
	m_sheets.emplace(std::move(sheets));
	m_coarse.assign(static_cast<std::size_t>(m_coarse_width) * m_coarse_height * rgba_bytes, 0);
	m_rows_per_update = std::max(1, (map.height + coarse_fill_frames - 1) / coarse_fill_frames);
	hb::log::info("minimap: coarse base {}x{} ({} px/tile), filling incrementally over ~{} frames",
	              m_coarse_width, m_coarse_height, m_coarse_px,
	              (map.height + m_rows_per_update - 1) / m_rows_per_update);
}

void minimap::bake_tile(int tile_x, int tile_y)
{
	const std::uint16_t id = m_map->tile_id[m_map->index(tile_x, tile_y)];
	if (id == hb::shared::game::tile_registry::none)
	{
		return; // leaves transparent in the coarse base
	}
	const hb::shared::game::tile_sheet_cell cell = hb::shared::game::tile_sheet_cell_of(id);
	if (cell.sprite >= m_sheets->sprite_count())
	{
		return;
	}
	const decoded_tile_sheet* sheet = m_sheets->decoded(cell.sprite);
	if (sheet == nullptr)
	{
		return;
	}
	const hb::shared::pak::sprite& source = m_sheets->sprite_at(cell.sprite);
	if (cell.frame >= source.frames.size())
	{
		return;
	}
	const hb::shared::pak::sprite_frame& frame = source.frames[cell.frame];
	// only sample a real 32x32 cell inside the sheet (a corrupt pak must not read out of bounds)
	if (frame.width != tile_pixels || frame.height != tile_pixels ||
	    frame.x + tile_pixels > sheet->width || frame.y + tile_pixels > sheet->height)
	{
		return;
	}

	const int bake = m_coarse_px;
	for (int out_y = 0; out_y < bake; ++out_y)
	{
		for (int out_x = 0; out_x < bake; ++out_x)
		{
			const int sx0 = frame.x + out_x * tile_pixels / bake;
			const int sx1 = frame.x + (out_x + 1) * tile_pixels / bake;
			const int sy0 = frame.y + out_y * tile_pixels / bake;
			const int sy1 = frame.y + (out_y + 1) * tile_pixels / bake;
			std::uint32_t r = 0, g = 0, b = 0, a = 0, count = 0;
			for (int sy = sy0; sy < sy1; ++sy)
			{
				for (int sx = sx0; sx < sx1; ++sx)
				{
					const std::uint8_t* p =
						sheet->pixels.data() + (static_cast<std::size_t>(sy) * sheet->width + sx) * rgba_bytes;
					r += p[0];
					g += p[1];
					b += p[2];
					a += p[3];
					++count;
				}
			}
			if (count == 0)
			{
				count = 1;
			}
			std::uint8_t* d = m_coarse.data() +
			                  (static_cast<std::size_t>(tile_y * bake + out_y) * m_coarse_width +
			                   (tile_x * bake + out_x)) *
			                      rgba_bytes;
			d[0] = static_cast<std::uint8_t>(r / count);
			d[1] = static_cast<std::uint8_t>(g / count);
			d[2] = static_cast<std::uint8_t>(b / count);
			d[3] = static_cast<std::uint8_t>(a / count);
		}
	}
}

void minimap::upload_coarse(renderer& target)
{
	m_coarse_texture = target.create_texture(m_coarse.data(), m_coarse_width, m_coarse_height);
}

void minimap::update(renderer& target)
{
	if (m_map == nullptr || m_coarse_complete)
	{
		return;
	}
#ifdef DEF_CLAUDE_TESTING
	const auto band_t0 = std::chrono::steady_clock::now();
#endif
	const int start_row = m_bake_row;
	const int end_row = std::min(m_bake_row + m_rows_per_update, m_map->height);
	for (int tile_y = start_row; tile_y < end_row; ++tile_y)
	{
		for (int tile_x = 0; tile_x < m_map->width; ++tile_x)
		{
			bake_tile(tile_x, tile_y);
		}
	}
	m_bake_row = end_row;
#ifdef DEF_CLAUDE_TESTING
	const double band_ms =
		std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - band_t0).count();
	m_bake_total_ms += band_ms;
	++m_bands_baked;
	if (m_bands_baked <= logged_bake_bands)
	{
		hb::log::info("minimap coarse band {}: {:.2f} ms ({} rows)", m_bands_baked, band_ms,
		              end_row - start_row);
	}
#endif

	if (m_bake_row >= m_map->height)
	{
		m_coarse_complete = true;
		upload_coarse(target);
		m_sheets.reset();                                 // free the decoded sheets + pak
		std::vector<std::uint8_t>().swap(m_coarse);       // free the CPU staging buffer (never read again)
#ifdef DEF_CLAUDE_TESTING
		hb::log::info("minimap: coarse base complete - {} bands/frames, {:.1f} ms total bake",
		              m_bands_baked, m_bake_total_ms);
#else
		hb::log::info("minimap: coarse base complete");
#endif
		return;
	}
	if (++m_updates_since_upload >= coarse_upload_every)
	{
		upload_coarse(target); // show progress so the base appears to fill in
		m_updates_since_upload = 0;
	}
}

void minimap::draw_coarse(renderer& target, const rect& widget, double center_x, double center_y,
                          double zoom)
{
	if (m_coarse_texture == nullptr)
	{
		return; // not uploaded yet (first frames of the incremental fill)
	}
	const double overview_to_screen = zoom / static_cast<double>(m_coarse_px);
	const double center_ox = center_x * m_coarse_px;
	const double center_oy = center_y * m_coarse_px;
	const double half_w = (widget.width / 2.0) / overview_to_screen;
	const double half_h = (widget.height / 2.0) / overview_to_screen;
	const double clamped_x0 = std::max(center_ox - half_w, 0.0);
	const double clamped_y0 = std::max(center_oy - half_h, 0.0);
	const double clamped_x1 = std::min(center_ox + half_w, static_cast<double>(m_coarse_width));
	const double clamped_y1 = std::min(center_oy + half_h, static_cast<double>(m_coarse_height));
	if (clamped_x1 <= clamped_x0 || clamped_y1 <= clamped_y0)
	{
		return;
	}
	const double widget_cx = widget.x + widget.width / 2.0;
	const double widget_cy = widget.y + widget.height / 2.0;
	const double dest_x0 = widget_cx + (clamped_x0 - center_ox) * overview_to_screen;
	const double dest_y0 = widget_cy + (clamped_y0 - center_oy) * overview_to_screen;
	const double dest_x1 = widget_cx + (clamped_x1 - center_ox) * overview_to_screen;
	const double dest_y1 = widget_cy + (clamped_y1 - center_oy) * overview_to_screen;
	const rect source{static_cast<int>(std::floor(clamped_x0)), static_cast<int>(std::floor(clamped_y0)),
	                  static_cast<int>(std::ceil(clamped_x1 - clamped_x0)),
	                  static_cast<int>(std::ceil(clamped_y1 - clamped_y0))};
	const rect dest{static_cast<int>(std::floor(dest_x0)), static_cast<int>(std::floor(dest_y0)),
	                static_cast<int>(std::ceil(dest_x1 - dest_x0)),
	                static_cast<int>(std::ceil(dest_y1 - dest_y0))};
	if (source.width > 0 && source.height > 0 && dest.width > 0 && dest.height > 0)
	{
		target.draw_scaled(*m_coarse_texture, source, dest);
	}
}

void minimap::draw_live(renderer& target, const rect& widget, double center_x, double center_y,
                        double zoom, tile_atlas& atlas)
{
	const double widget_cx = widget.x + widget.width / 2.0;
	const double widget_cy = widget.y + widget.height / 2.0;
	const int reach_x = static_cast<int>(std::ceil((widget.width / 2.0) / zoom)) + 1;
	const int reach_y = static_cast<int>(std::ceil((widget.height / 2.0) / zoom)) + 1;
	const int center_tile_x = static_cast<int>(std::floor(center_x));
	const int center_tile_y = static_cast<int>(std::floor(center_y));

	for (int tile_y = center_tile_y - reach_y; tile_y <= center_tile_y + reach_y; ++tile_y)
	{
		if (tile_y < 0 || tile_y >= m_map->height)
		{
			continue;
		}
		for (int tile_x = center_tile_x - reach_x; tile_x <= center_tile_x + reach_x; ++tile_x)
		{
			if (tile_x < 0 || tile_x >= m_map->width)
			{
				continue;
			}
			const std::uint16_t id = m_map->tile_id[m_map->index(tile_x, tile_y)];
			if (id == hb::shared::game::tile_registry::none)
			{
				continue;
			}
			// seamless dest rect from integer pixel edges (adjacent tiles share a boundary, no gaps)
			const double tile_cx = widget_cx + (tile_x + 0.5 - center_x) * zoom;
			const double tile_cy = widget_cy + (tile_y + 0.5 - center_y) * zoom;
			const int x0 = static_cast<int>(std::llround(tile_cx - zoom / 2.0));
			const int y0 = static_cast<int>(std::llround(tile_cy - zoom / 2.0));
			const int x1 = static_cast<int>(std::llround(tile_cx + zoom / 2.0));
			const int y1 = static_cast<int>(std::llround(tile_cy + zoom / 2.0));
			atlas.draw_scaled(target, id, rect{x0, y0, x1 - x0, y1 - y0});
		}
	}
}

void minimap::draw(renderer& target, const rect& widget_rect, int player_tile_x, int player_tile_y,
                   tile_atlas& atlas)
{
	constexpr color frame_background{0, 0, 0, 255};
	constexpr color frame_border{220, 220, 200, 255};
	constexpr color player_marker{255, 80, 80, 255};

	target.fill_rect(widget_rect, frame_background);

	if (m_map != nullptr)
	{
		const int widget_min = std::min(widget_rect.width, widget_rect.height);
		const double player_cx = player_tile_x + 0.5;
		const double player_cy = player_tile_y + 0.5;

		// each mode sets the zoom (on-screen pixels per tile), the view center (tile coords), and
		// whether to draw the live atlas (zoomed in) or the coarse base (zoomed out)
		double zoom = 1.0;
		double center_x = player_cx;
		double center_y = player_cy;
		bool live = true;
		switch (m_view_mode)
		{
		case minimap_zoom::one_chunk:
			zoom = static_cast<double>(widget_min) / minimap_chunk_tiles;
			break;
		case minimap_zoom::two_by_two:
			zoom = static_cast<double>(widget_min) / (2 * minimap_chunk_tiles);
			break;
		case minimap_zoom::full_map:
		default:
			zoom = static_cast<double>(widget_min) / std::max({m_map->width, m_map->height, 1});
			center_x = m_map->width / 2.0;  // the whole map is fixed; the cursor moves to the player
			center_y = m_map->height / 2.0;
			live = false;
			break;
		}

		target.push_clip(widget_rect);
		if (live)
		{
			draw_live(target, widget_rect, center_x, center_y, zoom, atlas);
		}
		else
		{
			draw_coarse(target, widget_rect, center_x, center_y, zoom);
		}

		// player marker: at the widget center when player-centered, at the player's mapped spot in
		// full-map mode
		const double widget_cx = widget_rect.x + widget_rect.width / 2.0;
		const double widget_cy = widget_rect.y + widget_rect.height / 2.0;
		const int marker_x = static_cast<int>(std::llround(widget_cx + (player_cx - center_x) * zoom));
		const int marker_y = static_cast<int>(std::llround(widget_cy + (player_cy - center_y) * zoom));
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
	const int lowest = static_cast<int>(minimap_zoom::full_map);
	const int highest = static_cast<int>(minimap_zoom::one_chunk);
	const int next = std::clamp(static_cast<int>(m_view_mode) + steps, lowest, highest);
	m_view_mode = static_cast<minimap_zoom>(next);
}

} // namespace hb::client
