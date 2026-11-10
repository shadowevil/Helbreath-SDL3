#include "minimap_dialog.h"

#include "ui_slots.h"
#include "content_box.h" // draw_three_slice_h / draw_eight_slice - the tab and the frame
#include "font.h"
#include "font_cache.h"
#include "graphics_settings.h" // min_ui_scale / max_ui_scale
#include "lang.h"
#include "minimap.h"
#include "screen.h"
#include "sprite.h"
#include "ui_colors.h"

#include <cmath>

namespace hb::client
{

	minimap_dialog::minimap_dialog()
		: dialog(dialog_id::minimap, std::string{}, dialog_tier::normal)
	{
		set_size(frame_size, frame_size);
	}

	void minimap_dialog::on_open(screen_context& ctx)
	{
		// top-right before the first render (no flash); the manager then restores the user's last corner
		m_ui_width = ctx.target.ui_width();
		m_scale = effective_ui_scale(ctx.graphics.ui_scale);
		set_size(frame_size, frame_size);
		frame_manifest names;
		static_cast<void>(names.load(ctx.archives, manifest_entry));
		for (std::size_t piece = 0; piece < frame_piece_names.size(); ++piece)
		{
			m_frame_pieces[piece] = names.resolve(frame_piece_names[piece]).value_or(piece);
		}
		snap_to_corner(true, false); // default corner; the user drags it anywhere, the manager remembers it
	}

	void minimap_dialog::layout_page(int /*page*/, const rect& /*area*/, int /*top_y*/, screen_context& ctx)
	{
		// the snapping inputs change with the window and the UI scale, so refresh them every frame
		m_ui_width = ctx.target.ui_width();
		m_scale = effective_ui_scale(ctx.graphics.ui_scale);
		m_panel.width = frame_size;
		m_panel.height = frame_size;
		// re-seat except mid-drag, so the dock hugs its edge across a resolution or fullscreen switch
		if (!is_capturing())
		{
			reseat_in_corner();
		}
		refresh_coordinates_tab(ctx);
	}

	void minimap_dialog::render_background(renderer& target, screen_context& ctx)
	{
		m_ui_width = ctx.target.ui_width(); // remember it for corner snapping after a drag
		m_scale = effective_ui_scale(ctx.graphics.ui_scale);
		if (m_minimap == nullptr)
		{
			return;
		}
		// the coordinates tab first, so the frame's lip covers its tucked end; then the map, then the frame
		m_tab_shown = !m_minimap->is_empty();
		if (m_tab_shown)
		{
			render_coordinates_tab(target, ctx);
		}
		// the map in the frame's hole (grown under its inner edge), then the 8-slice frame around it; the marker
		// points the facing, 0 = north
		sprite& frame = ctx.ui_widgets[ui_widgets::minimap];
		const int border = static_cast<int>(frame.get_frame(m_frame_pieces[static_cast<std::size_t>(ui_widgets::eight_slice::tl)]).logical_width());
		const int content_inset = border - overlap;
		const int content_size = frame_size - 2 * content_inset;
		const rect content{m_panel.x + content_inset, m_panel.y + content_inset, content_size, content_size};
		m_minimap->draw(target, content, m_player_x, m_player_y, &ctx.ui_widgets[ui_widgets::minimap],
		                static_cast<double>(m_facing) * degrees_per_facing_step, ui_widgets::minimap_marker_frame);
		if (m_tab_shown)
		{
			draw_eight_slice(target, frame, m_frame_pieces,
			                 rect{m_panel.x, m_panel.y, frame_size, frame_size});
			render_mail_badge(target, ctx);
		}
	}

	bool minimap_dialog::handle_page_event(const event& incoming, int /*page*/, screen_context& /*ctx*/)
	{
		// a wheel over the minimap zooms it; other presses fall through so the base can drag the widget
		if (incoming.type == event_type::mouse_wheel && incoming.wheel != 0 && m_minimap != nullptr &&
		    !m_minimap->is_empty() && m_panel.contains(incoming.x, incoming.y))
		{
			m_minimap->cycle_zoom(incoming.wheel > 0 ? 1 : -1); // wheel up = zoom in (toward zoomed-in)
			if (m_on_zoom_changed)
			{
				m_on_zoom_changed();
			}
			return true;
		}
		return false;
	}

	void minimap_dialog::refresh_coordinates_tab(screen_context& ctx)
	{
		const float scale = effective_ui_scale(ctx.graphics.ui_scale);
		if (m_tile_x == m_measured_tile_x && m_tile_y == m_measured_tile_y && scale == m_measured_scale)
		{
			return;
		}
		m_measured_tile_x = m_tile_x;
		m_measured_tile_y = m_tile_y;
		m_measured_scale = scale;
		m_coordinates_text =
			lang::format("world.coordinates", {std::to_string(m_tile_x), std::to_string(m_tile_y)});
		// drawn inside the window's scale scope, so the atlas is baked at that scale (the dialog density)
		font& face = ctx.fonts.at(font_face::overlay_small, coordinates_text_px, scale);
		m_coordinates_text_width = face.measure_text(m_coordinates_text);
		// the up and down art share one size, so either measures the tab
		sprite& hud = ctx.ui_widgets[ui_widgets::minimap];
		const std::size_t down_left =
			ui_widgets::minimap_coords_frame(ui_widgets::coords_tab::down, ui_widgets::three_slice::left);
		const std::size_t down_right =
			ui_widgets::minimap_coords_frame(ui_widgets::coords_tab::down, ui_widgets::three_slice::right);
		const int caps = hud.get_frame(down_left).logical_width() + hud.get_frame(down_right).logical_width();
		m_coordinates_tab_width = m_coordinates_text_width + coordinates_label_pad * 2 + caps;
		m_coordinates_tab_height = hud.get_frame(down_left).logical_height();
	}

	bool minimap_dialog::tab_above() const
	{
		return m_panel.y + frame_size / 2 >= dialog_view_height / 2;
	}

	rect minimap_dialog::coordinates_tab_rect() const
	{
		const int x = m_panel.x + (frame_size - m_coordinates_tab_width) / 2;
		const int y = tab_above() ? m_panel.y - m_coordinates_tab_height + coordinates_tab_tuck
		                          : m_panel.y + frame_size - coordinates_tab_tuck;
		return rect{x, y, m_coordinates_tab_width, m_coordinates_tab_height};
	}

	void minimap_dialog::render_coordinates_tab(renderer& target, screen_context& ctx)
	{
		const rect tab = coordinates_tab_rect();
		const bool above = tab_above();
		sprite& hud = ctx.ui_widgets[ui_widgets::minimap];
		const ui_widgets::coords_tab side = above ? ui_widgets::coords_tab::up : ui_widgets::coords_tab::down;
		draw_three_slice_h(target, hud, ui_widgets::minimap_coords_frame(side, ui_widgets::three_slice::left),
		                   ui_widgets::minimap_coords_frame(side, ui_widgets::three_slice::mid),
		                   ui_widgets::minimap_coords_frame(side, ui_widgets::three_slice::right), tab);
		font& face = ctx.fonts.at(font_face::overlay_small, coordinates_text_px, m_measured_scale);
		// centred in the part the frame leaves showing: the tucked end is the top below, the bottom above
		const int visible_h = tab.height - coordinates_tab_tuck;
		const int visible_top = above ? tab.y : tab.y + coordinates_tab_tuck;
		const int text_x = tab.x + (tab.width - m_coordinates_text_width) / 2;
		const int text_y = visible_top + (visible_h - face.get_line_height()) / 2;
		face.draw_text_shadowed(target, m_coordinates_text, text_x, text_y, ui_colors::button_label,
		                        ui_colors::button_label_shadow);
	}

	rect minimap_dialog::mail_badge_rect() const
	{
		const int width = m_mail_widget.width_for_height(mail_badge_height);
		// beside the frame on the screen-centre side (the corner side is the screen edge), level with the frame's
		// edge nearest its corner so it reads as part of the cluster; the coordinates tab keeps the centre line
		const bool docked_right = m_panel.x + frame_size / 2 >= m_ui_width / 2;
		const int x = docked_right ? m_panel.x - mail_badge_gap - width : m_panel.x + frame_size + mail_badge_gap;
		const int y = tab_above() ? m_panel.y + frame_size - mail_badge_height : m_panel.y;
		return rect{x, y, width, mail_badge_height};
	}

	void minimap_dialog::render_mail_badge(renderer& target, screen_context& ctx)
	{
		if (m_mail_unread <= 0)
		{
			return;
		}
		m_mail_widget.load(target, ctx.archives, ctx.resampler);
		m_mail_widget.draw(target, mail_badge_rect(), mail_widget::pulse_at(m_mail_pulse_seconds));
	}

#ifdef DEF_CLAUDE_TESTING
	void minimap_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
	{
		// the read-out carries no action: reported inert, with the text as drawn
		refresh_coordinates_tab(ctx);
		if (m_minimap != nullptr && !m_minimap->is_empty())
		{
			add_widget(out, "coordinates", widget_kind::button, m_coordinates_text, coordinates_tab_rect(), false);
			if (mail_badge_shown())
			{
				// the envelope carries no action: reported inert, with the unread count
				add_widget(out, "mail", widget_kind::button, std::to_string(m_mail_unread), mail_badge_rect(), false);
			}
		}
	}
#endif

	void minimap_dialog::snap_to_corner(bool to_right, bool to_bottom)
	{
		// the base renders the window scaled about its centre by m_scale, so the logical edge is not the rendered
		// edge: a near (left/top) edge is offset by half*(scale-1), a far edge by extent - half*(1+scale)
		const float half = static_cast<float>(frame_size) / 2.0f;
		const int near_off = static_cast<int>(std::lround(half * (m_scale - 1.0f)));
		const int far_x = m_ui_width - static_cast<int>(std::lround(half * (1.0f + m_scale)));
		const int far_y = m_dock_floor - static_cast<int>(std::lround(half * (1.0f + m_scale)));
		set_position(to_right ? far_x : near_off + corner_margin, to_bottom ? far_y : near_off + corner_margin);
	}

	void minimap_dialog::reseat_in_corner()
	{
		// the corner is the window quadrant the panel centre lands in
		const int centre_x = m_panel.x + frame_size / 2;
		const int centre_y = m_panel.y + frame_size / 2;
		snap_to_corner(centre_x >= m_ui_width / 2, centre_y >= dialog_view_height / 2);
	}

	void minimap_dialog::on_window_drag_end()
	{
		reseat_in_corner(); // snap to the nearest of the four screen corners where the user dropped it
	}

} // namespace hb::client
