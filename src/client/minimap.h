#pragma once

#include "renderer.h"
#include "ui_colors.h"

#include "shared/game/map_file.h"
#include "shared/util/claude_testing.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

namespace hb::client
{

	class minimap_cache;
	class sprite;
	struct minimap_pyramid;

	// Minimap zoom modes, zoomed-out -> zoomed-in, stepped by +/- and the wheel; each is one LOD level
	// (full_out = the whole map at widget size, finer levels a widget-size window following the player).
	enum class minimap_zoom : std::uint8_t
	{
		full_out,
		mid,
		zoomed_in,
	};

	// The player-centred minimap over a map's cached LOD pyramid (decisions/tile-registry/minimap.md; its view
	// API: see .claude/design/decisions/map-windows.md). No pak = empty, no draw.
	class minimap
	{
	public:
		// points at the map's cached pyramid ("<prefix>/NN"), uploading the corner levels on a first visit; map
		// and cache must outlive it. A missing group leaves it empty and never throws. Resets the zoom.
		bool load(renderer& target, minimap_cache& cache, std::string_view prefix,
		          const hb::shared::game::map_data& map);

		// draws the corner widget for the player's FRACTIONAL tile (its glide position, so the map scrolls with the
		// slide): the marker frame rotated clockwise to the facing, or a fallback dot. No-op while empty.
		void draw(renderer& target, const rect& widget_rect, double player_tile_x, double player_tile_y,
		          sprite* marker = nullptr, double marker_angle_degrees = 0.0, std::size_t marker_frame = 0);

		// the big map's view: the tile window into dest_rect from the coarsest LOD that covers the scale (clipped,
		// letterboxed past a small map), marker at the player tile. A live LOD transform, never a re-bake.
		void draw_view(renderer& target, const rect& dest_rect, double view_left_tile, double view_top_tile,
		               double view_tiles_w, double view_tiles_h, sprite* marker, double player_tile_x,
		               double player_tile_y, double marker_angle_degrees, std::size_t marker_frame);
		// px per tile of the sharpest level (0 when empty); the big map caps its zoom here so it never upsamples
		[[nodiscard]] double finest_px_per_tile() const;

		// Steps the zoom mode: positive = zoom in (toward zoomed_in), negative = out (toward full_out).
		void cycle_zoom(int steps);

		// the Settings Debug tab sets an exact mode; the screen mirrors it into game_settings as one source of truth
		[[nodiscard]] minimap_zoom zoom() const { return m_view_mode; }
		void set_zoom(minimap_zoom mode) { m_view_mode = mode; }

		[[nodiscard]] bool is_empty() const { return m_map == nullptr; }
		// The loaded map's tile dimensions (0 when empty) - the big map converts its tile-space camera with these.
		[[nodiscard]] int map_tiles_w() const { return m_map != nullptr ? m_map->width : 0; }
		[[nodiscard]] int map_tiles_h() const { return m_map != nullptr ? m_map->height : 0; }

#ifdef DEF_CLAUDE_TESTING
		// The corner widget's last drawn view, unrounded, for the agent probe: proof the scroll is continuous.
		struct view_probe
		{
			double origin_tile_x = 0.0; // the view's left/top edge, in fractional tiles
			double origin_tile_y = 0.0;
			double origin_px_x = 0.0;   // the same edge in the drawn level's pixels, before the whole-pixel split
			double origin_px_y = 0.0;
			double player_tile_x = 0.0; // the fractional tile the draw was fed
			double player_tile_y = 0.0;
			int level = 0;              // the pyramid level drawn
		};
		[[nodiscard]] const view_probe& corner_view_probe() const { return m_corner_view_probe; }
#endif

	private:
		// A level-pixel span split for a sub-pixel blit: the whole source pixels that cover it, and the lead-in
		// the destination is pulled back by so the fractional origin lands on the span's start.
		struct covering_span
		{
			int first = 0;
			int count = 0;
			double lead_in = 0.0; // start - first, in [0,1) level px
		};
		[[nodiscard]] static covering_span cover_span(double start, double length, int level_extent);

		// the pyramid level for a zoom mode: 0 is the finest, the last the whole map at widget size
		[[nodiscard]] std::size_t level_for(minimap_zoom mode) const;
		[[nodiscard]] std::size_t level_count() const;

		static constexpr color frame_background = ui_colors::minimap_frame_fill;
		static constexpr color player_marker_color = ui_colors::minimap_player_marker;
		static constexpr int player_marker_half = 2;                          // fallback dot radius, logical px
		static constexpr int player_marker_size = player_marker_half * 2 + 1; // fallback dot side, logical px
		static constexpr double tile_centre = 0.5; // a tile index + this = the tile's centre, in tiles

		const hb::shared::game::map_data* m_map = nullptr; // non-owning; the in-world screen owns it
		minimap_cache* m_cache = nullptr;                  // non-owning; the session owns it
		minimap_pyramid* m_pyramid = nullptr;              // non-owning, into m_cache; valid until its next acquire
		// the corner widget's finest level; the big map's full-view level 0 sits below it
		std::size_t m_widget_base = 0;
		minimap_zoom m_view_mode = minimap_zoom::mid;
#ifdef DEF_CLAUDE_TESTING
		view_probe m_corner_view_probe;
#endif
	};

} // namespace hb::client
