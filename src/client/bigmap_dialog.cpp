#include "bigmap_dialog.h"

#include "asset_ids.h"
#include "minimap.h"
#include "screen.h"
#include "sprite.h"
#include "ui_colors.h"

#include "shared/game/sprite_sheet.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace hb::client
{
	namespace
	{

		// the in-game UI view + action bar (mirrors in_game_screen): the big map fills the area ABOVE the bar.
		constexpr int ui_view_height = 480;
		constexpr int action_bar_height = 82;

		// the bigmap.png open area (the transparent interior where the map renders), in SOURCE pixels of the
		// 516x516 frame (center flood-fill verified); scaled to logical at runtime by panel.logical_width() / 516.
		constexpr int source_panel_width = 516;
		constexpr int open_area_source_x = 40;
		constexpr int open_area_source_y = 40;
		constexpr int open_area_source_w = 438;
		constexpr int open_area_source_h = 438;

		constexpr int banner_text_pad = 14;  // horizontal padding around the map name inside the 3-slice banner
		constexpr int banner_top_offset = 2; // px the banner sits below the panel's top edge (straddles the band)
		constexpr int close_right_inset = 2; // px the close button pulls in from the open area's right edge

		// the feather overlay grows this many logical px past the open area on every side (from the centre), so its
		// torn-parchment fringe bleeds over the frame's inner lip and hides the sub-pixel AA seam left where the
		// scaled map meets the frame's hole.
		constexpr int overlay_bleed = 1;

		constexpr double zoom_step = 1.2;               // wheel notch zoom factor
		constexpr double max_zoom_px_per_tile = 6.0;    // close-in ceiling (clamped against blur in step 3 vs LOD0)
		constexpr double degrees_per_facing_step = 45.0; // 8 facings, 45 deg each (matches the minimap marker)

	} // namespace

	bigmap_dialog::bigmap_dialog()
		: dialog(dialog_id::big_map, std::string{}, dialog_tier::normal)
	{
	}

	void bigmap_dialog::on_open(screen_context& ctx)
	{
		// size to the baked chrome + centre in the area above the action bar, BEFORE the first render (no flash).
		const hb::shared::sprite_sheet::sprite_frame panel =
			ctx.ui_widgets[ui_widgets::bigmap].get_frame(ui_widgets::bigmap_panel);
		set_size(panel.logical_width(), panel.logical_height());
		center_in(ctx.target.ui_width(), ui_view_height - action_bar_height);
		m_centred_on_open = false; // auto-centre the camera on the player on the first render with a live tile
	}

	rect bigmap_dialog::open_area_rect(screen_context& ctx) const
	{
		const hb::shared::sprite_sheet::sprite_frame panel =
			ctx.ui_widgets[ui_widgets::bigmap].get_frame(ui_widgets::bigmap_panel);
		const double to_logical = panel.logical_width() / static_cast<double>(source_panel_width);
		return rect{m_panel.x + static_cast<int>(std::lround(open_area_source_x * to_logical)),
		            m_panel.y + static_cast<int>(std::lround(open_area_source_y * to_logical)),
		            static_cast<int>(std::lround(open_area_source_w * to_logical)),
		            static_cast<int>(std::lround(open_area_source_h * to_logical))};
	}

	rect bigmap_dialog::close_button_rect(screen_context& ctx) const
	{
		const hb::shared::sprite_sheet::sprite_frame btn =
			ctx.ui_widgets[ui_widgets::bigmap].get_frame(ui_widgets::bigmap_close_normal);
		const rect open = open_area_rect(ctx);
		const int band = open.y - m_panel.y; // the top border thickness (the open area's top inset)
		return rect{open.x + open.width - btn.logical_width() - close_right_inset,
		            m_panel.y + (band - btn.logical_height()) / 2, btn.logical_width(), btn.logical_height()};
	}

	void bigmap_dialog::draw_header_banner(renderer& target, screen_context& ctx, const std::string& text) const
	{
		sprite& chrome = ctx.ui_widgets[ui_widgets::bigmap];
		// this dialog opts out of the UI scale (scales_with_ui_scale() == false), so it renders at the SCREEN
		// density - hence the screen-density face, not dialog_font_bold. Glyph atlases are NEAREST-sampled: text
		// is only crisp when its bake density equals the density it is drawn at, and the dialog set (baked at
		// screen * effective_ui_scale) would never match here at any UI-scale setting.
		font& f = ctx.font_bold;
		const hb::shared::sprite_sheet::sprite_frame left = chrome.get_frame(ui_widgets::bigmap_header_left);
		const hb::shared::sprite_sheet::sprite_frame right = chrome.get_frame(ui_widgets::bigmap_header_right);
		const int header_h = left.logical_height();
		const int text_w = f.measure_text(text);
		const int inner = text_w + banner_text_pad * 2; // the tiled mid spans the text + padding
		const int banner_w = left.logical_width() + inner + right.logical_width();
		const int banner_x = m_panel.x + (m_panel.width - banner_w) / 2;
		const int banner_y = m_panel.y + banner_top_offset;
		chrome.draw(target, ui_widgets::bigmap_header_left, banner_x, banner_y);
		chrome.draw_scaled(target, ui_widgets::bigmap_header_mid,
		                   rect{banner_x + left.logical_width(), banner_y, inner, header_h});
		chrome.draw(target, ui_widgets::bigmap_header_right, banner_x + left.logical_width() + inner, banner_y);
		f.draw_text_shadowed(target, text, banner_x + left.logical_width() + (inner - text_w) / 2,
		                     banner_y + (header_h - f.get_line_height()) / 2, ui_colors::button_label,
		                     ui_colors::button_label_shadow);
	}

	void bigmap_dialog::render_background(renderer& target, screen_context& ctx)
	{
		sprite& chrome = ctx.ui_widgets[ui_widgets::bigmap];
		chrome.draw(target, ui_widgets::bigmap_panel, m_panel.x, m_panel.y);

		const rect open_area = open_area_rect(ctx);
		if (m_minimap != nullptr && !m_minimap->is_empty())
		{
			if (!m_centred_on_open)
			{
				m_zoom_px_per_tile = fit_zoom(open_area); // open fully zoomed out (whole map)
				m_centre_tile_x = m_player_x + 0.5;
				m_centre_tile_y = m_player_y + 0.5;
				m_centred_on_open = true;
			}
			clamp_camera(open_area);
			// the live map LOD scaled + panned into the open area (the sanctioned live transform), with the player
			// marker; then the feather overlay ON TOP, filling the open area, to blend the map into the frame.
			const double view_w_tiles = open_area.width / m_zoom_px_per_tile;
			const double view_h_tiles = open_area.height / m_zoom_px_per_tile;
			m_minimap->draw_view(target, open_area, m_centre_tile_x - view_w_tiles / 2.0,
			                     m_centre_tile_y - view_h_tiles / 2.0, view_w_tiles, view_h_tiles,
			                     &ctx.ui_widgets[ui_widgets::player_marker], m_player_x, m_player_y,
			                     static_cast<double>(m_facing) * degrees_per_facing_step,
			                     ui_widgets::hud_player_marker);
			// the feather overlay drawn AT the map area (grown 1px past it on every side), blending the rendered map
			// seamlessly into the bigmap frame and covering the sub-pixel AA seam at the hole's edge.
			const rect overlay_dest{open_area.x - overlay_bleed, open_area.y - overlay_bleed,
			                        open_area.width + overlay_bleed * 2, open_area.height + overlay_bleed * 2};
			chrome.draw_scaled(target, ui_widgets::bigmap_overlay, overlay_dest);
		}

		draw_header_banner(target, ctx, m_map_name.empty() ? std::string("Map") : m_map_name);
		chrome.draw(target, ui_widgets::bigmap_close_normal + static_cast<std::size_t>(m_close_state),
		            close_button_rect(ctx).x, close_button_rect(ctx).y);
	}

	bool bigmap_dialog::handle_page_event(const event& incoming, int /*page*/, screen_context& ctx)
	{
		const rect close_rect = close_button_rect(ctx);
		const rect open_area = open_area_rect(ctx);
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
			m_close_state = close_rect.contains(incoming.x, incoming.y) ? 1 : 0;
			return false;
		}
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
		{
			if (close_rect.contains(incoming.x, incoming.y))
			{
				m_close_state = 2;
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
			if (m_close_state == 2 && close_rect.contains(incoming.x, incoming.y))
			{
				request_close();
			}
			m_close_state = 0;
			m_panning = false;
			return true;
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
			return 1.0;
		}
		const int tw = m_minimap->map_tiles_w();
		const int th = m_minimap->map_tiles_h();
		if (tw <= 0 || th <= 0)
		{
			return 1.0;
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
		// when the map is smaller than the view on an axis (fully zoomed out), pin the centre to the map centre;
		// otherwise clamp so the half-view never leaves the map.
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

} // namespace hb::client
