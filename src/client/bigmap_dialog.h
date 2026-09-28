#pragma once

#include "dialog.h"

#include <string>

namespace hb::client
{

	struct screen_context;
	class minimap;

	// The near-full-screen world map, as a chromeless dialog: it draws its own bigmap.png parchment chrome, the
	// live minimap LOD scaled + panned into the frame's open area (the sanctioned live transform, like the corner
	// minimap), bigmap_overlay.png feathered over the map to blend it into the frame, a 3-slice name banner, a
	// close button, and the player marker with facing. Smooth wheel zoom (fit-whole-map .. close-in), click-drag
	// pan clamped to the map, auto-centred on the player on open. The screen owns the minimap engine + map data
	// and feeds the live player tile / facing / map name each frame. Sized + centred above the action bar in
	// on_open (so there is no top-left flash on first show).
	class bigmap_dialog : public dialog
	{
	public:
		bigmap_dialog();

		void set_minimap(minimap* mm) { m_minimap = mm; }
		void set_player(int tile_x, int tile_y)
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
		[[nodiscard]] bool blocks_world_input() const override { return false; } // a non-blocking overlay: no dim veil, the world behind stays clickable (you can still move while it is open); the panel's own handlers consume pan/zoom/close
		[[nodiscard]] bool scales_with_ui_scale() const override { return false; } // full-screen: ignore the UI scale
		[[nodiscard]] int page_content_height(int /*page*/) const override { return 0; }
		[[nodiscard]] bool page_is_capturing() const override { return m_panning; } // keep events mid-pan
		void layout_page(int /*page*/, const rect& /*area*/, int /*top_y*/, screen_context& /*ctx*/) override {}
		void render_background(renderer& target, screen_context& ctx) override;
		void render_contents(renderer& /*t*/, int /*p*/, const rect& /*a*/, screen_context& /*c*/) override {}
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;

	private:
		// the bigmap chrome's open area + close button, derived from the panel sprite's baked logical size each
		// frame (never cached), so they track the panel position + the UI scale.
		[[nodiscard]] rect open_area_rect(screen_context& ctx) const;
		[[nodiscard]] rect close_button_rect(screen_context& ctx) const;
		void draw_header_banner(renderer& target, screen_context& ctx, const std::string& text) const;

		void clamp_camera(const rect& open_area); // keep the view over the map at the current zoom
		[[nodiscard]] double fit_zoom(const rect& open_area) const; // px/tile that fits the whole map (min zoom)
		[[nodiscard]] double clamp_zoom(const rect& open_area, double zoom) const; // into [fit .. min(max, finest LOD)]
		void zoom_about(const rect& open_area, int cursor_x, int cursor_y, double factor); // zoom toward the cursor

		minimap* m_minimap = nullptr; // non-owning; the screen owns the LOD pyramid
		std::string m_map_name;
		int m_player_x = 0;
		int m_player_y = 0;
		int m_facing = 0;

		double m_centre_tile_x = 0.0;    // camera centre, in tile space
		double m_centre_tile_y = 0.0;
		double m_zoom_px_per_tile = 0.0; // continuous; clamped [fit_zoom, max]
		bool m_centred_on_open = false;  // auto-centre on the player exactly once per open

		bool m_panning = false;
		int m_pan_last_x = 0;
		int m_pan_last_y = 0;
		int m_close_state = 0; // 0 normal / 1 hover / 2 pressed
	};

} // namespace hb::client
