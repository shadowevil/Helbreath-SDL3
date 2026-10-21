#include "bigmap_dialog.h"

#include "ui_slots.h"
#include "content_box.h" // draw_three_slice_h - the name banner
#include "font.h"
#include "lang.h"
#include "minimap.h"
#include "screen.h"
#include "sound_manager.h"
#include "sprite.h"
#include "ui_colors.h"

#include "shared/game/sprite_sheet.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace hb::client
{

	bigmap_dialog::bigmap_dialog()
		: dialog(dialog_id::big_map, std::string{}, dialog_tier::normal)
	{
	}

	void bigmap_dialog::on_open(screen_context& ctx)
	{
		// fit + centre in the area above the action bar BEFORE the first render (no flash)
		m_placed = false;
		refit_panel(ctx);
		m_centred_on_open = false; // auto-centre the camera on the player on the first render with a live tile
	}

	void bigmap_dialog::refit_panel(screen_context& ctx)
	{
		// the panel fills the view above the bar, keeping the art's aspect, and never exceeds twice its pixel size
		const hb::shared::sprite_sheet::sprite_frame panel =
			ctx.ui_widgets[ui_widgets::bigmap].get_frame(ui_widgets::bigmap_panel_frame);
		if (panel.width == 0 || panel.height == 0)
		{
			return;
		}
		const int view_w = ctx.target.ui_width();
		// the bar resizes with its own scale: a moved floor re-centres the panel above it
		if (m_dock_floor != m_fitted_floor)
		{
			m_fitted_floor = m_dock_floor;
			m_placed = false;
		}
		const int view_h = m_fitted_floor;
		const double pixels_per_logical = std::max(static_cast<double>(ctx.target.logical_scale()), 1.0e-3);
		m_art_scale = std::min({static_cast<double>(view_w) / panel.width, static_cast<double>(view_h) / panel.height,
		                        max_art_magnification / pixels_per_logical});
		const int width = static_cast<int>(std::floor(panel.width * m_art_scale));
		const int height = static_cast<int>(std::floor(panel.height * m_art_scale));
		if (!m_placed)
		{
			set_size(width, height);
			center_in(view_w, view_h);
			m_placed = true;
			return;
		}
		if (width != m_panel.width || height != m_panel.height)
		{
			// a resolution change while open: keep the window's centre, take the new size
			const int centre_x = m_panel.x + m_panel.width / 2;
			const int centre_y = m_panel.y + m_panel.height / 2;
			set_size(width, height);
			set_position(centre_x - width / 2, centre_y - height / 2);
		}
	}

	// (see .claude/design/decisions/art-derivations.md)
	rect bigmap_dialog::open_area_rect() const
	{
		return rect{m_panel.x + static_cast<int>(std::lround(open_area_source_x * m_art_scale)),
		            m_panel.y + static_cast<int>(std::lround(open_area_source_y * m_art_scale)),
		            static_cast<int>(std::lround(open_area_source_w * m_art_scale)),
		            static_cast<int>(std::lround(open_area_source_h * m_art_scale))};
	}

	rect bigmap_dialog::close_button_rect(screen_context& ctx, std::size_t state_frame) const
	{
		// the button's art scales with the panel (the user: "scale to fit should happen in the client"), seated in
		// the top band at the open area's right edge; each state keeps its own art size
		const hb::shared::sprite_sheet::sprite_frame btn = ctx.ui_widgets[ui_widgets::bigmap].get_frame(state_frame);
		const int w = std::max(1, static_cast<int>(std::lround(btn.width * m_art_scale)));
		const int h = std::max(1, static_cast<int>(std::lround(btn.height * m_art_scale)));
		const int right = m_panel.x + static_cast<int>(std::lround(
			(open_area_source_x + open_area_source_w - close_right_inset_source) * m_art_scale));
		const int top = m_panel.y + static_cast<int>(std::lround(close_top_source * m_art_scale));
		return rect{right - w, top, w, h};
	}

	void bigmap_dialog::draw_header_banner(renderer& target, screen_context& ctx, const std::string& text) const
	{
		sprite& chrome = ctx.ui_widgets[ui_widgets::bigmap];
		// unscaled, so the screen-density face: bake density must equal draw density (decisions/fonts-and-text.md)
		font& f = ctx.font_bold;
		const hb::shared::sprite_sheet::sprite_frame left = chrome.get_frame(ui_widgets::bigmap_header_frame(ui_widgets::three_slice::left));
		const hb::shared::sprite_sheet::sprite_frame right = chrome.get_frame(ui_widgets::bigmap_header_frame(ui_widgets::three_slice::right));
		const int header_h = left.logical_height();
		const int text_w = f.measure_text(text);
		const int inner = text_w + banner_text_pad * 2; // the tiled mid spans the text + padding
		const int banner_w = left.logical_width() + inner + right.logical_width();
		const int banner_x = m_panel.x + (m_panel.width - banner_w) / 2;
		const int banner_y = m_panel.y + banner_top_offset;
		draw_three_slice_h(target, chrome, ui_widgets::bigmap_header_frame(ui_widgets::three_slice::left),
		                   ui_widgets::bigmap_header_frame(ui_widgets::three_slice::mid),
		                   ui_widgets::bigmap_header_frame(ui_widgets::three_slice::right),
		                   rect{banner_x, banner_y, banner_w, header_h});
		f.draw_text_shadowed(target, text, banner_x + left.logical_width() + (inner - text_w) / 2,
		                     banner_y + (header_h - f.get_line_height()) / 2, ui_colors::button_label,
		                     ui_colors::button_label_shadow);
	}

	void bigmap_dialog::render_background(renderer& target, screen_context& ctx)
	{
		refit_panel(ctx);
		sprite& chrome = ctx.ui_widgets[ui_widgets::bigmap];
		const rect open_area = open_area_rect();
		// the open area is bare in the art: back it with the rim's parchment, so a map narrower than the wide panel
		// leaves paper beside it, never the world
		target.fill_rect(open_area, ui_colors::bigmap_backing);
		// the map first: the panel's feathered rim then fades it into the parchment (the overlay is retired)
		if (m_minimap != nullptr && !m_minimap->is_empty())
		{
			if (!m_centred_on_open)
			{
				m_zoom_px_per_tile = fit_zoom(open_area); // open fully zoomed out (whole map)
				m_centre_tile_x = m_player_x + tile_centre;
				m_centre_tile_y = m_player_y + tile_centre;
				m_centred_on_open = true;
			}
			clamp_camera(open_area);
			const double view_w_tiles = open_area.width / m_zoom_px_per_tile;
			const double view_h_tiles = open_area.height / m_zoom_px_per_tile;
			m_minimap->draw_view(target, open_area, m_centre_tile_x - view_w_tiles / 2.0,
			                     m_centre_tile_y - view_h_tiles / 2.0, view_w_tiles, view_h_tiles,
			                     &ctx.ui_widgets[ui_widgets::minimap], m_player_x, m_player_y,
			                     static_cast<double>(m_facing) * degrees_per_facing_step,
			                     ui_widgets::minimap_marker_frame);
		}
		chrome.draw_scaled(target, ui_widgets::bigmap_panel_frame, m_panel);

		draw_header_banner(target, ctx,
		                   m_map_name.empty() ? std::string(lang::get("world.bigmap_unnamed_title")) : m_map_name);
		const std::size_t close_frame = ui_widgets::bigmap_close_frame(close_look());
		chrome.draw_scaled(target, close_frame, close_button_rect(ctx, close_frame));
	}

	ui_widgets::widget_state bigmap_dialog::close_look() const
	{
		if (m_close.pressed())
		{
			return ui_widgets::widget_state::pressed;
		}
		return m_close.hot() ? ui_widgets::widget_state::hover : ui_widgets::widget_state::normal;
	}

	bool bigmap_dialog::handle_page_event(const event& incoming, int /*page*/, screen_context& ctx)
	{
		const rect close_rect = close_button_rect(ctx, ui_widgets::bigmap_close_first);
		const rect open_area = open_area_rect();
		// the X: the kit's pointer convention, firing on a release inside its own press
		bool close_fired = false;
		const bool close_took = m_close.handle(incoming, close_rect.contains(incoming.x, incoming.y), true, close_fired);
		if (close_fired)
		{
			ctx.audio.play_ui_click();
			request_close();
		}
		if (incoming.type == event_type::mouse_move)
		{
			if (m_panning)
			{
				const double inv = m_zoom_px_per_tile > 0.0 ? 1.0 / m_zoom_px_per_tile : 0.0;
				m_centre_tile_x -= (incoming.x - m_pan_last_x) * inv;
				m_centre_tile_y -= (incoming.y - m_pan_last_y) * inv;
				m_pan_last_x = incoming.x;
				m_pan_last_y = incoming.y;
				clamp_camera(open_area);
				return true;
			}
			return m_close.armed(); // a held X keeps the move (pressed over it, normal off it; the release decides)
		}
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
		{
			if (close_took)
			{
				return true;
			}
			if (open_area.contains(incoming.x, incoming.y))
			{
				m_panning = true; // a press in the open area pans the map; consume so the base never drags
				m_pan_last_x = incoming.x;
				m_pan_last_y = incoming.y;
				return true;
			}
			return false; // a press on the chrome (banner / border) falls through so the base MOVES the window
		}
		if (incoming.type == event_type::mouse_button_up && incoming.button == mouse_button::left)
		{
			// only a release whose press this window took is its own: a world press made beside the map must get its
			// release back, or the world's button stays held (HB-0362)
			const bool owned = close_took || m_panning;
			m_panning = false;
			return owned;
		}
		if (incoming.type == event_type::mouse_wheel && incoming.wheel != 0 &&
		    m_panel.contains(incoming.x, incoming.y))
		{
			zoom_about(open_area, incoming.x, incoming.y, incoming.wheel > 0 ? zoom_step : 1.0 / zoom_step);
			return true;
		}
		return false;
	}

	double bigmap_dialog::fit_zoom(const rect& open_area) const
	{
		if (m_minimap == nullptr)
		{
			return unfitted_zoom;
		}
		const int tw = m_minimap->map_tiles_w();
		const int th = m_minimap->map_tiles_h();
		if (tw <= 0 || th <= 0)
		{
			return unfitted_zoom;
		}
		return std::min(open_area.width / static_cast<double>(tw), open_area.height / static_cast<double>(th));
	}

	double bigmap_dialog::clamp_zoom(const rect& open_area, double zoom) const
	{
		const double lo = fit_zoom(open_area); // fully out = the whole map fits
		const double finest = m_minimap != nullptr ? m_minimap->finest_px_per_tile() : 0.0;
		// cap the close-in zoom at the sharpest LOD (so it never upsamples) but never below the fit-whole-map zoom
		const double hi = std::max(lo, finest > 0.0 ? std::min(max_zoom_px_per_tile, finest) : max_zoom_px_per_tile);
		return std::clamp(zoom, lo, hi);
	}

	void bigmap_dialog::clamp_camera(const rect& open_area)
	{
		m_zoom_px_per_tile = clamp_zoom(open_area, m_zoom_px_per_tile);
		const double half_w = (open_area.width / m_zoom_px_per_tile) / 2.0;
		const double half_h = (open_area.height / m_zoom_px_per_tile) / 2.0;
		const double tw = m_minimap != nullptr ? m_minimap->map_tiles_w() : 0.0;
		const double th = m_minimap != nullptr ? m_minimap->map_tiles_h() : 0.0;
		// a map smaller than the view on an axis pins to its centre; otherwise the half-view never leaves the map
		m_centre_tile_x = (tw <= 2.0 * half_w) ? tw / 2.0 : std::clamp(m_centre_tile_x, half_w, tw - half_w);
		m_centre_tile_y = (th <= 2.0 * half_h) ? th / 2.0 : std::clamp(m_centre_tile_y, half_h, th - half_h);
	}

	void bigmap_dialog::zoom_about(const rect& open_area, int cursor_x, int cursor_y, double factor)
	{
		const double before = m_zoom_px_per_tile;
		const double after = clamp_zoom(open_area, before * factor);
		if (after == before || before <= 0.0)
		{
			return;
		}
		// keep the tile under the cursor fixed across the zoom: solve for the new centre.
		const double ox = open_area.x + open_area.width / 2.0;
		const double oy = open_area.y + open_area.height / 2.0;
		const double cursor_tile_x = m_centre_tile_x + (cursor_x - ox) / before;
		const double cursor_tile_y = m_centre_tile_y + (cursor_y - oy) / before;
		m_zoom_px_per_tile = after;
		m_centre_tile_x = cursor_tile_x - (cursor_x - ox) / after;
		m_centre_tile_y = cursor_tile_y - (cursor_y - oy) / after;
		clamp_camera(open_area);
	}

	void bigmap_dialog::cancel_page_press()
	{
		m_panning = false;
		m_close.disarm();
	}

} // namespace hb::client
