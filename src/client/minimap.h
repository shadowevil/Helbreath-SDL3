#pragma once

#include "renderer.h"

#include "shared/game/map_file.h"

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

	// Minimap zoom modes, zoomed-out -> zoomed-in. The +/- keys (and the mouse wheel over the widget)
	// cycle between them. Each maps to one LOD level of the per-map minimap pak: full_out shows the whole
	// map (the widget-size level); mid and zoomed_in are progressively finer levels showing a widget-size
	// window that follows the player.
	enum class minimap_zoom : std::uint8_t
	{
		full_out,
		mid,
		zoomed_in,
	};

	// A player-centered corner minimap backed by a pre-baked per-map LOD pyramid pak
	// (stage/client/sprites/minimaps/<map>.pak). load() decodes the minimap levels to textures once; draw()
	// blits a clamped source sub-rect of the chosen level (no chunks). The player marker stays centered and
	// the view slides under it, except at map edges where the view clamps and the marker slides to the real
	// position (re-centering fluidly once the player moves back in). A map with no pak (an interior) loads
	// empty and draws nothing.
	class minimap
	{
	public:
		// Points the minimap at the map's cached pyramid ("<prefix>/NN"), uploading the corner levels on a first
		// visit. map and cache must outlive the minimap. A missing/empty group leaves it empty (a safe no-op
		// draw) - this never throws out of the spawn path. Resets to the default zoom.
		bool load(renderer& target, minimap_cache& cache, std::string_view prefix,
		          const hb::shared::game::map_data& map);

		// Draws the minimap into widget_rect for the player's tile. No-op while empty. When `marker` is
		// given, its `marker_frame` is drawn at the player's position rotated `marker_angle_degrees` clockwise
		// (the facing arrow); otherwise a small fallback dot is drawn.
		void draw(renderer& target, const rect& widget_rect, int player_tile_x, int player_tile_y,
		          sprite* marker = nullptr, double marker_angle_degrees = 0.0, std::size_t marker_frame = 0);

		// Draws the map into dest_rect showing the tile-space window [view_left_tile, view_top_tile] +
		// view_tiles_w x view_tiles_h, picking the LOD whose native scale best covers the requested on-screen
		// scale and blitting it (clipped to dest_rect, letterboxed when the view exceeds a small map). The big
		// map owns the camera (centre tile + continuous zoom) and converts it to this tile rect; the marker, if
		// given, is drawn rotated at the player tile. The sanctioned live transform of the LOD textures (like the
		// corner minimap's blit) - never a per-zoom re-bake. No-op while empty.
		void draw_view(renderer& target, const rect& dest_rect, double view_left_tile, double view_top_tile,
		               double view_tiles_w, double view_tiles_h, sprite* marker, int player_tile_x,
		               int player_tile_y, double marker_angle_degrees, std::size_t marker_frame);
		// The finest on-screen scale the loaded LODs can show crisply (px per tile of the sharpest level, 0 when
		// empty) - the big map clamps its max zoom to this so it never upsamples the LOD.
		[[nodiscard]] double finest_px_per_tile() const;

		// Steps the zoom mode: positive = zoom in (toward zoomed_in), negative = out (toward full_out).
		void cycle_zoom(int steps);

		// The current zoom mode, and a direct setter (the Settings Debug tab drives the zoom to an exact mode;
		// the +/- keys and wheel still step it via cycle_zoom). The screen mirrors this into game_settings so
		// the dropdown and the keys stay one source of truth.
		[[nodiscard]] minimap_zoom zoom() const { return m_view_mode; }
		void set_zoom(minimap_zoom mode) { m_view_mode = mode; }

		[[nodiscard]] bool is_empty() const { return m_map == nullptr; }
		// The loaded map's tile dimensions (0 when empty) - the big map converts its tile-space camera with these.
		[[nodiscard]] int map_tiles_w() const { return m_map != nullptr ? m_map->width : 0; }
		[[nodiscard]] int map_tiles_h() const { return m_map != nullptr ? m_map->height : 0; }

	private:
		// The pyramid level index for a zoom mode. Level 0 is the finest (most zoomed in), the last the coarsest
		// (the whole map at widget size).
		[[nodiscard]] std::size_t level_for(minimap_zoom mode) const;
		[[nodiscard]] std::size_t level_count() const;

		static constexpr color frame_background{0, 0, 0, 255};
		static constexpr color player_marker_color{255, 80, 80, 255};
		static constexpr int player_marker_half = 2;                          // fallback dot radius, logical px
		static constexpr int player_marker_size = player_marker_half * 2 + 1; // fallback dot side, logical px

		const hb::shared::game::map_data* m_map = nullptr; // non-owning; the in-world screen owns it
		minimap_cache* m_cache = nullptr;                  // non-owning; the session owns it
		minimap_pyramid* m_pyramid = nullptr;              // non-owning, into m_cache; valid until its next acquire
		// the index of the finest level the CORNER widget uses; the full-view level 0 (the big map's, decoded on
		// its first draw) sits below it, so the corner widget's zoom modes index from here.
		std::size_t m_widget_base = 0;
		minimap_zoom m_view_mode = minimap_zoom::mid;
	};

} // namespace hb::client
