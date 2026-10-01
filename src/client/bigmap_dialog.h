#pragma once

#include "dialog.h"

#include <cstdint>
#include <string>

namespace hb::client
{

	struct screen_context;
	class minimap;

	// The near-full-screen world map: its own parchment chrome, the minimap LOD zoomed and panned into the open
	// area under a feather overlay (see .claude/design/decisions/map-windows.md)
	class bigmap_dialog : public dialog
	{
	public:
		bigmap_dialog();

		void set_minimap(minimap* mm) { m_minimap = mm; }
		// the player's fractional tile (its glide position), so the marker slides with the player
		void set_player(double tile_x, double tile_y)
		{
			m_player_x = tile_x;
			m_player_y = tile_y;
		}
		void set_facing(int direction) { m_facing = direction; }
		void set_map_name(std::string name) { m_map_name = std::move(name); }

		void on_open(screen_context& ctx) override; // size near-full-screen + centre above the action bar

	protected:
		[[nodiscard]] bool draws_content_box_chrome() const override { return false; } // draws its own chrome
		[[nodiscard]] bool can_close() const override { return false; } // its own close button + Escape/right-click
		[[nodiscard]] bool blocks_world_input() const override { return false; } // no veil: you can still move
		[[nodiscard]] bool scales_with_ui_scale() const override { return false; } // full-screen: ignore the UI scale
		[[nodiscard]] int page_content_height(int /*page*/) const override { return 0; }
		[[nodiscard]] bool page_is_capturing() const override { return m_panning; } // keep events mid-pan
		void layout_page(int /*page*/, const rect& /*area*/, int /*top_y*/, screen_context& /*ctx*/) override {}
		void render_background(renderer& target, screen_context& ctx) override;
		void render_contents(renderer& /*t*/, int /*p*/, const rect& /*a*/, screen_context& /*c*/) override {}
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;

	private:
		// derived from the panel sprite's baked size each frame (never cached), so they track position + scale
		[[nodiscard]] rect open_area_rect(screen_context& ctx) const;
		[[nodiscard]] rect close_button_rect(screen_context& ctx) const;
		void draw_header_banner(renderer& target, screen_context& ctx, const std::string& text) const;

		void clamp_camera(const rect& open_area); // keep the view over the map at the current zoom
		[[nodiscard]] double fit_zoom(const rect& open_area) const; // px/tile that fits the whole map (min zoom)
		[[nodiscard]] double clamp_zoom(const rect& open_area, double zoom) const; // into [fit .. min(max, finest LOD)]
		void zoom_about(const rect& open_area, int cursor_x, int cursor_y, double factor); // zoom toward the cursor

		// the close button's frame offsets from bigmap_close_normal
		enum class close_state : std::uint8_t
		{
			normal,
			hover,
			pressed,
		};

		static constexpr int action_bar_height = 82; // mirrors in_game_screen: the map fills the view above the bar

		// the transparent interior where the map renders, in SOURCE px of the 516x516 frame (flood-fill verified)
		static constexpr int source_panel_width = 516;
		static constexpr int open_area_source_x = 40;
		static constexpr int open_area_source_y = 40;
		static constexpr int open_area_source_w = 438;
		static constexpr int open_area_source_h = 438;

		static constexpr int banner_text_pad = 14;  // horizontal padding around the map name inside the 3-slice banner
		static constexpr int banner_top_offset = 2; // px the banner sits below the panel's top edge (straddles the band)
		static constexpr int close_right_inset = 2; // px the close button pulls in from the open area's right edge

		static constexpr int overlay_bleed = 1; // the feather overlay's px past the open area: hides the AA seam

		static constexpr double zoom_step = 1.2;                // wheel notch zoom factor
		static constexpr double max_zoom_px_per_tile = 6.0;    // close-in ceiling (clamped against blur vs LOD0)
		static constexpr double degrees_per_facing_step = 45.0; // 8 facings, 45 deg each (matches the minimap marker)
		static constexpr double tile_centre = 0.5;              // a tile index + this = the tile's centre
		static constexpr double unfitted_zoom = 1.0;            // px/tile before a map is loaded

		minimap* m_minimap = nullptr; // non-owning; the screen owns the LOD pyramid
		std::string m_map_name;
		double m_player_x = 0.0;
		double m_player_y = 0.0;
		int m_facing = 0;

		double m_centre_tile_x = 0.0;    // camera centre, in tile space
		double m_centre_tile_y = 0.0;
		double m_zoom_px_per_tile = 0.0; // continuous; clamped [fit_zoom, max]
		bool m_centred_on_open = false;  // auto-centre on the player exactly once per open

		bool m_panning = false;
		int m_pan_last_x = 0;
		int m_pan_last_y = 0;
		close_state m_close_state = close_state::normal;
	};

} // namespace hb::client
