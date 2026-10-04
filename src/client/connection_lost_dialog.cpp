#include "connection_lost_dialog.h"

#include "asset_ids.h"
#include "content_box.h" // draw_kit_button
#include "lang.h"
#include "screen.h" // screen_context
#include "sound_manager.h"
#include "sprite.h"
#include "ui_colors.h"

#include <string>
#include <utility>
#include <vector>

namespace hb::client
{

	connection_lost_dialog::connection_lost_dialog(std::function<void()> on_acknowledge)
		: notification_dialog(dialog_id::connection_lost, std::string(lang::get("world.connection_lost_title"))),
		  m_on_acknowledge(std::move(on_acknowledge))
	{
	}

	void connection_lost_dialog::on_open(screen_context& ctx)
	{
		// the button blits at its frame's native size, so its rect IS that size
		const auto frame = ctx.ui_widgets[ui_widgets::buttons].get_frame(ui_widgets::kit_btn_l_normal);
		m_button_w = frame.logical_width();
		m_button_h = frame.logical_height();
		font& body = ctx.dialog_font_regular;
		m_lines = body.wrap_text(lang::get("world.connection_lost"), content_width);
		const int line_step = body.get_line_height() + line_gap;
		m_block_height = m_lines.empty() ? 0 : static_cast<int>(m_lines.size()) * line_step - line_gap;
		set_content_size(content_width, page_content_height(0), ctx);
		center_in(ctx.target.ui_width(), dialog_view_height);
	}

	std::optional<color> connection_lost_dialog::modal_backdrop() const
	{
		return ui_colors::connection_lost_scrim;
	}

	int connection_lost_dialog::page_content_height(int /*page*/) const
	{
		return message_band_height + button_gap + m_button_h + bottom_gap;
	}

	void connection_lost_dialog::layout_page(int /*page*/, const rect& area, int /*top_y*/, screen_context& /*ctx*/)
	{
		m_ok_rect = rect{area.x + (area.width - m_button_w) / 2, area.y + area.height - bottom_gap - m_button_h,
		                 m_button_w, m_button_h};
	}

	void connection_lost_dialog::render_contents(renderer& target, int /*page*/, const rect& area, screen_context& ctx)
	{
		font& body = ctx.dialog_font_regular;
		const int line_step = body.get_line_height() + line_gap;
		int y = area.y + (message_band_height - m_block_height) / 2;
		for (const std::string& line : m_lines)
		{
			body.draw_text_centered(target, line, area.x, area.width, y, ui_colors::panel_body);
			y += line_step;
		}
		// OK is the action the notice asks for (bold)
		draw_kit_button(target, ctx.ui_widgets[ui_widgets::buttons], ctx.dialog_button_faces(), m_ok_rect,
		                lang::get("world.connection_lost_ok"), ui_widgets::kit_btn_l_normal, m_ok_hover, false,
		                kit_button_role::primary);
	}

	bool connection_lost_dialog::handle_page_event(const event& incoming, int /*page*/, screen_context& ctx)
	{
		if (incoming.type == event_type::mouse_move)
		{
			m_ok_hover = m_ok_rect.contains(incoming.x, incoming.y);
			return false;
		}
		const bool clicked_ok = incoming.type == event_type::mouse_button_down &&
		                        incoming.button == mouse_button::left && m_ok_rect.contains(incoming.x, incoming.y);
		const bool key_ok = incoming.type == event_type::key_down &&
		                    (incoming.key == key_code::enter || incoming.key == key_code::escape);
		if (clicked_ok || key_ok)
		{
			acknowledge(ctx);
			return true;
		}
		return false;
	}

	void connection_lost_dialog::acknowledge(screen_context& ctx)
	{
		if (m_acknowledged)
		{
			return;
		}
		m_acknowledged = true;
		ctx.audio.play_ui_click();
		if (m_on_acknowledge)
		{
			m_on_acknowledge();
		}
	}

#ifdef DEF_CLAUDE_TESTING
	void connection_lost_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& /*ctx*/)
	{
		add_widget(out, "ok", widget_kind::button, lang::get("world.connection_lost_ok"), m_ok_rect);
	}
#endif

} // namespace hb::client
