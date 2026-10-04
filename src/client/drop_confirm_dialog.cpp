#include "drop_confirm_dialog.h"

#include "asset_ids.h"
#include "sound_manager.h"
#include "content_box.h" // draw_kit_button
#include "lang.h"
#include "renderer.h"
#include "screen.h" // screen_context
#include "sprite.h"
#include "ui_colors.h"

#include <string>
#include <utility>
#include <vector>

namespace hb::client
{

	drop_confirm_dialog::drop_confirm_dialog(std::function<void(bool, bool)> on_result)
		: notification_dialog(dialog_id::drop_confirm, std::string(lang::get("world.drop_confirm_title"))),
		  m_on_result(std::move(on_result))
	{
		set_size(placeholder_width, placeholder_height);
		center_in(dialog_classic_view_width, dialog_view_height); // re-centred to the live window in on_open
	}

	void drop_confirm_dialog::on_open(screen_context& ctx)
	{
		// fit the message, the checkbox row and the button row (the widest fixed element)
		const int line = ctx.dialog_font_regular.get_line_height();
		m_content_h = content_top_pad + message_lines * line + message_to_checkbox_gap + checkbox_h +
		              checkbox_to_button_gap + btn_h + btn_bottom_pad;
		set_content_size(btn_w * 2 + btn_gap, m_content_h, ctx);
		center_in(ctx.target.ui_width(), dialog_view_height); // the whole window (the ctor centred in 640)
	}

	int drop_confirm_dialog::page_content_height(int /*page*/) const
	{
		return m_content_h; // fitted in on_open; never scrolls
	}

	void drop_confirm_dialog::layout_page(int /*page*/, const rect& area, int /*top_y*/, screen_context& /*ctx*/)
	{
		const int by = area.y + area.height - btn_h - btn_bottom_pad;
		const int bx = area.x + (area.width - (btn_w * 2 + btn_gap)) / 2;
		m_drop_rect = rect{bx, by, btn_w, btn_h};
		m_cancel_rect = rect{bx + btn_w + btn_gap, by, btn_w, btn_h};
		// the "Don't ask again" checkbox row sits just above the buttons, left-aligned in the content
		m_checkbox_rect = rect{area.x + checkbox_side_inset, by - checkbox_h - checkbox_to_button_gap,
		                       area.width - 2 * checkbox_side_inset, checkbox_h};
	}

	void drop_confirm_dialog::render_contents(renderer& target, int /*page*/, const rect& area, screen_context& ctx)
	{
		font& body = ctx.dialog_font_regular;
		int y = area.y + content_top_pad;
		for (const std::string& line : body.wrap_text(m_message, area.width))
		{
			body.draw_text_centered(target, line, area.x, area.width, y, ui_colors::panel_body);
			y += body.get_line_height() + message_line_gap;
		}

		// the "Don't ask again" checkbox: the kit checkbox (shared with the settings toggles), label right
		const int box_y = m_checkbox_rect.y + (m_checkbox_rect.height - checkbox_size) / 2;
		draw_checkbox(target, checkbox_font(ctx.fonts, window_scale(ctx)), m_checkbox_rect.x, box_y, m_dont_ask,
		              m_checkbox_hover ? checkbox_look::hover : checkbox_look::normal);
		const int text_x = m_checkbox_rect.x + checkbox_size + checkbox_label_gap;
		const int text_y =
			m_checkbox_rect.y + (m_checkbox_rect.height - ctx.dialog_font_label.get_line_height()) / 2;
		ctx.dialog_font_label.draw_text_shadowed(target, lang::get("world.drop_confirm_dont_ask"), text_x, text_y,
		                                         ui_colors::panel_body, ui_colors::text_shadow);

		// the Drop / Cancel buttons: Drop is the action asked for (bold)
		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		draw_kit_button(target, buttons, ctx.dialog_button_faces(), m_drop_rect, lang::get("world.drop_confirm_yes"),
		                ui_widgets::kit_btn_l_normal, m_drop_hover, false, kit_button_role::primary);
		draw_kit_button(target, buttons, ctx.dialog_button_faces(), m_cancel_rect, lang::get("world.drop_confirm_no"),
		                ui_widgets::kit_btn_l_normal, m_cancel_hover, false, kit_button_role::secondary);
	}

	bool drop_confirm_dialog::handle_page_event(const event& incoming, int /*page*/, screen_context& ctx)
	{
		if (incoming.type == event_type::mouse_move)
		{
			m_drop_hover = m_drop_rect.contains(incoming.x, incoming.y);
			m_cancel_hover = m_cancel_rect.contains(incoming.x, incoming.y);
			m_checkbox_hover = m_checkbox_rect.contains(incoming.x, incoming.y);
			return false;
		}
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
		{
			if (m_checkbox_rect.contains(incoming.x, incoming.y))
			{
				m_dont_ask = !m_dont_ask;
				return true;
			}
			if (m_drop_rect.contains(incoming.x, incoming.y))
			{
				answer(true, ctx);
				return true;
			}
			if (m_cancel_rect.contains(incoming.x, incoming.y))
			{
				answer(false, ctx);
				return true;
			}
		}
		if (incoming.type == event_type::key_down && incoming.key == key_code::escape)
		{
			answer(false, ctx); // Escape is Cancel
			return true;
		}
		return false;
	}

	void drop_confirm_dialog::answer(bool drop, screen_context& ctx)
	{
		ctx.audio.play_ui_click();
		if (m_on_result)
		{
			m_on_result(drop, drop && m_dont_ask); // don't-ask-again applies only to a confirmed drop, not a cancel
		}
		request_close();
	}

#ifdef DEF_CLAUDE_TESTING
	void drop_confirm_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
	{
		static_cast<void>(ctx);
		add_widget(out, "drop", widget_kind::button, lang::get("world.drop_confirm_yes"), m_drop_rect);
		add_widget(out, "cancel", widget_kind::button, lang::get("world.drop_confirm_no"), m_cancel_rect);
		add_widget_value(out, "dont_ask", widget_kind::checkbox, lang::get("world.drop_confirm_dont_ask"),
		                 m_checkbox_rect, std::string(checkbox_value(m_dont_ask)));
	}
#endif

} // namespace hb::client
