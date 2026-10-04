#pragma once

#include "dialog.h"

#include <functional>
#include <string>
#include <vector>

namespace hb::client
{

	struct screen_context;
	class minimap;

	// The corner minimap as a draggable chromeless dialog: wheel zoom, corner snap on release; the screen owns the
	// minimap and feeds it the player each frame (see .claude/design/decisions/map-windows.md)
	class minimap_dialog : public dialog
	{
	public:
		minimap_dialog();

		void set_minimap(minimap* mm) { m_minimap = mm; }
		// the player's fractional tile (its glide position), so the map scrolls with the slide
		void set_player(double tile_x, double tile_y)
		{
			m_player_x = tile_x;
			m_player_y = tile_y;
		}
		void set_facing(int direction) { m_facing = direction; }
		// the player's tile, shown in the coordinates tab hanging under the frame
		void set_coordinates(int tile_x, int tile_y)
		{
			m_tile_x = tile_x;
			m_tile_y = tile_y;
		}
		// invoked when a wheel zooms the map, so the owner can mirror the zoom into the Settings Debug tab
		void set_zoom_changed_handler(std::function<void()> handler) { m_on_zoom_changed = std::move(handler); }

		[[nodiscard]] bool dismissable() const override { return false; } // a persistent HUD widget: Escape skips it
		void set_dock_floor(int logical_y) override { m_dock_floor = logical_y; } // a bottom dock rests on the bar

		void on_open(screen_context& ctx) override; // seat flush in a corner BEFORE the first render (no flash)

	protected:
		[[nodiscard]] bool draws_content_box_chrome() const override { return false; } // draws its own frame
		[[nodiscard]] bool can_close() const override { return false; }                 // always shown
		[[nodiscard]] int page_content_height(int /*page*/) const override { return 0; }
		void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
		void render_background(renderer& target, screen_context& ctx) override;
		void render_contents(renderer& /*t*/, int /*p*/, const rect& /*a*/, screen_context& /*c*/) override {}
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
		void on_window_drag_end() override; // snap to the nearest corner
		// the coordinates tab hangs outside the panel but is part of the window: a click on it never reaches the world
		[[nodiscard]] rect ornament_hit_rect() const override { return m_tab_shown ? coordinates_tab_rect() : rect{}; }
#ifdef DEF_CLAUDE_TESTING
		void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;
#endif

	private:
		// re-measures the coordinates tab when the tile or the UI scale changed (measured once per change)
		void refresh_coordinates_tab(screen_context& ctx);
		// docked in a bottom corner, the tab stands ABOVE the frame (the up art), else it hangs under it (HB-0292)
		[[nodiscard]] bool tab_above() const;
		// the tab centred on the frame and tucked under its lip, above or below (window-local, unscaled)
		[[nodiscard]] rect coordinates_tab_rect() const;
		// the tab's 3-slice art (hud_coords_*) and the coordinates centred in its visible part
		void render_coordinates_tab(renderer& target, screen_context& ctx);

		// seats the SCALED footprint flush in a corner (the window scales about its centre, so offset by the scale)
		void snap_to_corner(bool to_right, bool to_bottom);
		// re-flushes the corner the panel centre occupies, per non-drag frame and on drag release
		void reseat_in_corner();

		static constexpr int frame_size = 168;   // the framed minimap widget: the 8-slice frame drawn around it
		static constexpr int overlap = 2;        // grow the map under the frame's inner edge so there is no seam
		static constexpr int corner_margin = 0;  // flush to the corner (the classic minimap seats flush)
		static constexpr int default_ui_width = dialog_classic_view_width; // until on_open reads the real width
		static constexpr double degrees_per_facing_step = 45.0; // 8 facings, 45 deg each
		// the coordinates tab: the small overlay face (the 1999 minimap coordinate role) at its pinned 10px size
		static constexpr float coordinates_text_px = 10.0f;
		static constexpr int coordinates_tab_tuck = 4;      // px of the tab's attached end hidden under the frame's lip
		static constexpr int coordinates_label_pad = 6;     // air between the text and each end cap
		static constexpr int unmeasured_tile = -1;          // no tile is negative, so the first refresh always measures

		minimap* m_minimap = nullptr; // non-owning; the screen owns it (it loads the per-map LOD pyramid)
		double m_player_x = 0.0;
		double m_player_y = 0.0;
		int m_facing = 0;
		int m_tile_x = 0;
		int m_tile_y = 0;

		// the coordinates tab, measured for the tile and scale it was last laid out at
		std::string m_coordinates_text;
		int m_coordinates_text_width = 0;
		int m_coordinates_tab_width = 0;
		int m_coordinates_tab_height = 0;
		bool m_tab_shown = false; // drawn this frame (a map is loaded), so it takes clicks
		int m_measured_tile_x = unmeasured_tile;
		int m_measured_tile_y = unmeasured_tile;
		float m_measured_scale = 0.0f;

		int m_ui_width = default_ui_width; // last seen UI width (for corner snapping; refreshed each frame)
		float m_scale = 1.0f; // last seen dialog UI scale (the window renders scaled about its centre by this)
		int m_dock_floor = dialog_view_height; // the bottom edge a bottom dock rests on (the action bar's top)
		std::function<void()> m_on_zoom_changed;
	};

} // namespace hb::client
