#pragma once

#include "dialog.h"

#include <functional>

namespace hb::client
{

	struct screen_context;
	class minimap;

	// The corner minimap as a draggable chromeless dialog: it draws the framed minimap (the map content with the
	// decorative frame on top) as its own panel, zooms on a wheel over it, and SNAPS to the nearest screen corner
	// when released, so the player can park it in any corner. The screen owns the minimap engine + map data (and
	// the +/- key / Settings-tab zoom) and feeds the live player position + facing each frame.
	class minimap_dialog : public dialog
	{
	public:
		minimap_dialog();

		void set_minimap(minimap* mm) { m_minimap = mm; }
		void set_player(int tile_x, int tile_y)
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
		// Places m_panel so the dialog's SCALED footprint sits flush in the given corner. The base scales the
		// window about its centre by the UI scale, so the logical panel edge is NOT the rendered edge - this
		// offsets by (frame/2)*(scale-1) so the on-screen minimap meets the window edge with no gap.
		void snap_to_corner(bool to_right, bool to_bottom);

		// Re-resolves the currently-occupied corner from the panel centre and re-flushes the widget there against
		// the live ui_width/scale. Called every non-drag frame (layout_page) so the dock tracks window-metric
		// changes - teleports, resolution switches, fullscreen toggles - instead of drifting off a stale position,
		// and on drag release so the drop snaps to the nearest corner.
		void reseat_in_corner();

		static constexpr int view_height = 480;  // the in-game UI view is 480 tall; its width fills the window
		static constexpr int frame_size = 168;   // the framed minimap widget (ui_widgets::minimap_frame art)
		static constexpr int border = 13;        // the frame's border thickness; the map shows in the inner hole
		static constexpr int overlap = 2;        // grow the map under the frame's inner edge so there is no seam
		static constexpr int content_inset = border - overlap;              // 11
		static constexpr int content_size = frame_size - 2 * content_inset; // 146
		static constexpr int corner_margin = 0;  // flush to the corner (the classic minimap seats flush)
		static constexpr int default_ui_width = 640; // pre-first-frame default, before on_open reads the real width
		static constexpr double degrees_per_facing_step = 45.0; // 8 facings, 45 deg each

		minimap* m_minimap = nullptr; // non-owning; the screen owns it (it loads the per-map LOD pyramid)
		int m_player_x = 0;
		int m_player_y = 0;
		int m_facing = 0;
		int m_ui_width = default_ui_width; // last seen UI width (for corner snapping; refreshed each frame)
		float m_scale = 1.0f; // last seen dialog UI scale (the window renders scaled about its centre by this)
		std::function<void()> m_on_zoom_changed;
	};

} // namespace hb::client
