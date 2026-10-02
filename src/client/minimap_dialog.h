#pragma once

#include "dialog.h"

#include <functional>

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
		// invoked when a wheel zooms the map, so the owner can mirror the zoom into the Settings Debug tab
		void set_zoom_changed_handler(std::function<void()> handler) { m_on_zoom_changed = std::move(handler); }

		[[nodiscard]] bool dismissable() const override { return false; } // a persistent HUD widget: Escape skips it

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

	private:
		// seats the SCALED footprint flush in a corner (the window scales about its centre, so offset by the scale)
		void snap_to_corner(bool to_right, bool to_bottom);
		// re-flushes the corner the panel centre occupies, per non-drag frame and on drag release
		void reseat_in_corner();

		static constexpr int frame_size = 168;   // the framed minimap widget (ui_widgets::minimap_frame art)
		static constexpr int border = 13;        // the frame's border thickness; the map shows in the inner hole
		static constexpr int overlap = 2;        // grow the map under the frame's inner edge so there is no seam
		static constexpr int content_inset = border - overlap;
		static constexpr int content_size = frame_size - 2 * content_inset;
		static constexpr int corner_margin = 0;  // flush to the corner (the classic minimap seats flush)
		static constexpr int default_ui_width = dialog_classic_view_width; // until on_open reads the real width
		static constexpr double degrees_per_facing_step = 45.0; // 8 facings, 45 deg each

		minimap* m_minimap = nullptr; // non-owning; the screen owns it (it loads the per-map LOD pyramid)
		double m_player_x = 0.0;
		double m_player_y = 0.0;
		int m_facing = 0;
		int m_ui_width = default_ui_width; // last seen UI width (for corner snapping; refreshed each frame)
		float m_scale = 1.0f; // last seen dialog UI scale (the window renders scaled about its centre by this)
		std::function<void()> m_on_zoom_changed;
	};

} // namespace hb::client
