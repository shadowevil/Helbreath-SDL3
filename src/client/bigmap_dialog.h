#pragma once

#include "asset_ids.h" // ui_widgets::widget_state
#include "dialog.h"
#include "ui_press_state.h"

#include <cstdint>
#include <string>

namespace hb::client
{

	struct screen_context;
	class minimap;

	// The near-full-screen world map: its own wide parchment chrome, the minimap LOD zoomed and panned UNDER the
	// panel's feathered open area (see .claude/design/decisions/map-windows.md)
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

		void on_open(screen_context& ctx) override; // fit above the action bar + centre there
		void set_dock_floor(int logical_y) override { m_dock_floor = logical_y; } // the bar's top, at any bar scale

	protected:
		[[nodiscard]] bool draws_content_box_chrome() const override { return false; } // draws its own chrome
		[[nodiscard]] bool can_close() const override { return false; } // its own close button + Escape/right-click
		[[nodiscard]] bool blocks_world_input() const override { return false; } // no veil: you can still move
		[[nodiscard]] bool scales_with_ui_scale() const override { return false; } // full-screen: ignore the UI scale
		[[nodiscard]] int page_content_height(int /*page*/) const override { return 0; }
		// keep events mid-pan, and while the X is held so its release always arrives
		[[nodiscard]] bool page_is_capturing() const override { return m_panning || m_close.armed(); }
		void layout_page(int /*page*/, const rect& /*area*/, int /*top_y*/, screen_context& /*ctx*/) override {}
		void render_background(renderer& target, screen_context& ctx) override;
		void render_contents(renderer& /*t*/, int /*p*/, const rect& /*a*/, screen_context& /*c*/) override {}
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
		void cancel_page_press() override; // a modal took the pointer: no pan and no armed X left behind

	private:
		// re-fits the panel to the view (keeping its centre once placed) and remembers the art scale; per frame
		void refit_panel(screen_context& ctx);
		// derived from the panel art's own pixels times the fitted scale, so they track position + resolution
		[[nodiscard]] rect open_area_rect() const;
		[[nodiscard]] rect close_button_rect(screen_context& ctx, std::size_t state_frame) const;
		void draw_header_banner(renderer& target, screen_context& ctx, const std::string& text) const;

		void clamp_camera(const rect& open_area); // keep the view over the map at the current zoom
		[[nodiscard]] double fit_zoom(const rect& open_area) const; // px/tile that fits the whole map (min zoom)
		[[nodiscard]] double clamp_zoom(const rect& open_area, double zoom) const; // into [fit .. min(max, finest LOD)]
		void zoom_about(const rect& open_area, int cursor_x, int cursor_y, double factor); // zoom toward the cursor

		// the close button's look: normal, hover or pressed (the bigmap sheet has no disabled frame)
		[[nodiscard]] ui_widgets::widget_state close_look() const;

		// the bar at 100% (in_game_screen's), the floor until the manager hands over the real one
		static constexpr int action_bar_height = 82;

		// where the map draws, in the panel ART's own pixels (807x516): the part that is not fully opaque, found by a
		// flood fill from the centre at alpha < 255 (HB-0295), so the feathered rim always has map under it
		static constexpr int open_area_source_x = 37;
		static constexpr int open_area_source_y = 30;
		static constexpr int open_area_source_w = 736;
		static constexpr int open_area_source_h = 452;
		// the user's cap (HB-0295): the panel never draws larger than twice the art's own pixel size
		static constexpr double max_art_magnification = 2.0;

		static constexpr int banner_text_pad = 14;  // horizontal padding around the map name inside the 3-slice banner
		static constexpr int banner_top_offset = 2; // px the banner sits below the panel's top edge (straddles the band)
		// the close button's seat in the panel ART's pixels: the top-right rim curls away, so the button sits low in
		// the band and pulled in, where the parchment under it is solid (HB-0295)
		static constexpr int close_top_source = 7;
		static constexpr int close_right_inset_source = 6;

		static constexpr double zoom_step = 1.2;                // wheel notch zoom factor
		static constexpr double max_zoom_px_per_tile = 6.0;    // close-in ceiling (clamped against blur vs LOD0)
		static constexpr double degrees_per_facing_step = 45.0; // 8 facings, 45 deg each (matches the minimap marker)
		static constexpr double tile_centre = 0.5;              // a tile index + this = the tile's centre
		static constexpr double unfitted_zoom = 1.0;            // px/tile before a map is loaded

		minimap* m_minimap = nullptr; // non-owning; the screen owns the LOD pyramid
		double m_art_scale = 1.0;     // logical px per panel-art px, from the last refit
		bool m_placed = false;        // centred once per open; later refits keep the window's centre
		int m_dock_floor = dialog_view_height - action_bar_height; // the view's bottom: the action bar's top
		int m_fitted_floor = dialog_view_height - action_bar_height; // the floor the last placement fitted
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
		// the window's own close X: the kit's press_state (a move only redraws a held press, never disarms it, HB-0189)
		press_state m_close;
	};

} // namespace hb::client
