#include "entering_dialog.h"

#include "asset_ids.h"
#include "content_box.h" // draw_kit_button
#include "lang.h"
#include "screen.h" // screen_context, waiting_popup_cancel_delay_seconds
#include "sound_manager.h"
#include "sprite.h"
#include "ui_colors.h"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace hb::client
{

	entering_dialog::entering_dialog(std::function<void()> on_leave)
		: dialog(dialog_id::entering, std::string(lang::get("world.title")), dialog_tier::normal),
		  m_on_leave(std::move(on_leave)), m_message(lang::get("world.entering"))
	{
		set_size(placeholder_width, placeholder_height);
		center_in(dialog_classic_view_width, dialog_view_height); // re-centred to the live window in on_open
	}

	void entering_dialog::show_failure(std::string message)
	{
		m_message = std::move(message);
		m_lines_stale = true;
		m_failed = true;
		m_button_hover = false;
	}

	bool entering_dialog::offers_leave() const
	{
		return m_failed || m_elapsed >= waiting_popup_cancel_delay_seconds;
	}

	void entering_dialog::update(double step_seconds)
	{
		dialog::update(step_seconds);
		m_elapsed += step_seconds;
	}

	void entering_dialog::on_open(screen_context& ctx)
	{
		// each button blits at its frame's native size, so its rect IS that size
		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		const auto cancel_frame = buttons.get_frame(ui_widgets::kit_btn_l_normal);
		const auto back_frame = buttons.get_frame(ui_widgets::kit_btn_xl_normal);
		m_cancel_w = cancel_frame.logical_width();
		m_cancel_h = cancel_frame.logical_height();
		m_back_w = back_frame.logical_width();
		m_back_h = back_frame.logical_height();
		m_row_h = std::max(m_cancel_h, m_back_h);
		set_content_size(content_width, page_content_height(0), ctx);
		center_in(ctx.target.ui_width(), dialog_view_height); // the live width, before the first render (no flash)
	}

	int entering_dialog::page_content_height(int /*page*/) const
	{
		// the button row is reserved from the start, so the panel never grows when the Cancel appears
		return message_band_height + button_gap + m_row_h + bottom_gap;
	}

	void entering_dialog::layout_page(int /*page*/, const rect& area, int /*top_y*/, screen_context& /*ctx*/)
	{
		const int row_y = area.y + area.height - bottom_gap - m_row_h;
		m_cancel_rect = rect{area.x + (area.width - m_cancel_w) / 2, row_y + (m_row_h - m_cancel_h) / 2, m_cancel_w,
		                     m_cancel_h};
		m_back_rect =
			rect{area.x + (area.width - m_back_w) / 2, row_y + (m_row_h - m_back_h) / 2, m_back_w, m_back_h};
	}

	std::string_view entering_dialog::button_label() const
	{
		return lang::get(m_failed ? "world.enter_failed_back" : "world.entering_cancel");
	}

	void entering_dialog::render_contents(renderer& target, int /*page*/, const rect& area, screen_context& ctx)
	{
		font& body = ctx.dialog_font_regular;
		if (m_lines_stale)
		{
			m_lines = body.wrap_text(m_message, area.width);
			m_lines_stale = false;
		}
		const int line_step = body.get_line_height() + line_gap;
		const int block_height = m_lines.empty() ? 0 : static_cast<int>(m_lines.size()) * line_step - line_gap;
		int y = area.y + (message_band_height - block_height) / 2; // centred in the message band
		for (const std::string& line : m_lines)
		{
			body.draw_text_centered(target, line, area.x, area.width, y, ui_colors::panel_body);
			y += line_step;
		}
		if (!offers_leave())
		{
			return; // a wait shows no button until the shared delay has passed
		}
		// a failure's way back is the action it asks for (bold); a wait's Cancel only gives up (regular)
		draw_kit_button(target, ctx.ui_widgets[ui_widgets::buttons], ctx.dialog_button_faces(),
		                m_failed ? m_back_rect : m_cancel_rect, button_label(),
		                m_failed ? ui_widgets::kit_btn_xl_normal : ui_widgets::kit_btn_l_normal, m_button_hover, false,
		                m_failed ? kit_button_role::primary : kit_button_role::secondary);
	}

	bool entering_dialog::handle_page_event(const event& incoming, int /*page*/, screen_context& ctx)
	{
		const rect& button = m_failed ? m_back_rect : m_cancel_rect;
		if (incoming.type == event_type::mouse_move)
		{
			m_button_hover = offers_leave() && button.contains(incoming.x, incoming.y);
			return false;
		}
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left &&
		    offers_leave() && button.contains(incoming.x, incoming.y))
		{
			leave(ctx);
			return true;
		}
		return false;
	}

	void entering_dialog::leave(screen_context& ctx)
	{
		if (m_left)
		{
			return;
		}
		m_left = true;
		ctx.audio.play_ui_click();
		if (m_on_leave)
		{
			m_on_leave();
		}
	}

#ifdef DEF_CLAUDE_TESTING
	void entering_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& /*ctx*/)
	{
		if (!offers_leave())
		{
			return; // not drawn yet, so not reported
		}
		if (m_failed)
		{
			add_widget(out, "back", widget_kind::button, button_label(), m_back_rect);
		}
		else
		{
			add_widget(out, "cancel", widget_kind::button, button_label(), m_cancel_rect);
		}
	}
#endif

} // namespace hb::client
