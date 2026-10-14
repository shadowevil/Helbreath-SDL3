#include "yes_no_dialog.h"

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

	yes_no_dialog::yes_no_dialog(yes_no_spec spec, std::function<void(bool, bool)> on_result)
		: notification_dialog(spec.id, std::string(lang::get(spec.title_id))), m_spec(spec),
		  m_on_result(std::move(on_result))
	{
		set_size(placeholder_width, placeholder_height);
	}

	void yes_no_dialog::on_open(screen_context& ctx)
	{
		// fit the message, the optional checkbox row and the button row (the widest fixed element)
		const int line = ctx.dialog_font_regular.get_line_height();
		const int checkbox_row = has_dont_ask() ? checkbox_h + checkbox_to_button_gap : 0;
		m_content_h = content_top_pad + message_lines * line + message_to_checkbox_gap + checkbox_row + btn_h +
		              btn_bottom_pad;
		set_content_size(btn_w * 2 + btn_gap, m_content_h, ctx);
	}

	int yes_no_dialog::page_content_height(int /*page*/) const
	{
		return m_content_h; // fitted in on_open; never scrolls
	}

	void yes_no_dialog::layout_page(int /*page*/, const rect& area, int /*top_y*/, screen_context& /*ctx*/)
	{
		const int by = area.y + area.height - btn_h - btn_bottom_pad;
		const int bx = area.x + (area.width - (btn_w * 2 + btn_gap)) / 2;
		m_yes_rect = rect{bx, by, btn_w, btn_h};
		m_no_rect = rect{bx + btn_w + btn_gap, by, btn_w, btn_h};
		// the "Don't ask again" checkbox row sits just above the buttons, left-aligned in the content
		m_checkbox_rect = rect{area.x + checkbox_side_inset, by - checkbox_h - checkbox_to_button_gap,
		                       area.width - 2 * checkbox_side_inset, checkbox_h};
	}

	void yes_no_dialog::render_contents(renderer& target, int /*page*/, const rect& area, screen_context& ctx)
	{
		font& body = ctx.dialog_font_regular;
		rich_text::draw_centred(target, m_body, m_message, m_arguments, rich_text::all_syntax, body, message_line_gap,
		                        area.x, area.width, area.y + content_top_pad, ui_colors::panel_body);

		// the "Don't ask again" checkbox: the kit checkbox (shared with the settings toggles), label right
		if (has_dont_ask())
		{
			draw_dont_ask(target, ctx);
		}

		// Yes is the action asked for (bold); No backs out
		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		draw_kit_button(target, buttons, ctx.dialog_button_faces(), m_yes_rect, lang::get(m_spec.yes_id),
		                ui_widgets::kit_btn_l_normal, m_yes_hover, false, kit_button_role::primary);
		draw_kit_button(target, buttons, ctx.dialog_button_faces(), m_no_rect, lang::get(m_spec.no_id),
		                ui_widgets::kit_btn_l_normal, m_no_hover, false, kit_button_role::secondary);
	}

	void yes_no_dialog::draw_dont_ask(renderer& target, screen_context& ctx)
	{
		const int box_y = m_checkbox_rect.y + (m_checkbox_rect.height - checkbox_size) / 2;
		draw_checkbox(target, checkbox_font(ctx.fonts, window_scale(ctx)), m_checkbox_rect.x, box_y, m_dont_ask,
		              m_checkbox_hover ? checkbox_look::hover : checkbox_look::normal);
		const int text_x = m_checkbox_rect.x + checkbox_size + checkbox_label_gap;
		const int text_y =
			m_checkbox_rect.y + (m_checkbox_rect.height - ctx.dialog_font_label.get_line_height()) / 2;
		ctx.dialog_font_label.draw_text_shadowed(target, lang::get(m_spec.dont_ask_id), text_x, text_y,
		                                         ui_colors::panel_body, ui_colors::text_shadow);
	}

	bool yes_no_dialog::handle_page_event(const event& incoming, int /*page*/, screen_context& ctx)
	{
		if (incoming.type == event_type::mouse_move)
		{
			m_yes_hover = m_yes_rect.contains(incoming.x, incoming.y);
			m_no_hover = m_no_rect.contains(incoming.x, incoming.y);
			m_checkbox_hover = has_dont_ask() && m_checkbox_rect.contains(incoming.x, incoming.y);
			return false;
		}
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
		{
			if (has_dont_ask() && m_checkbox_rect.contains(incoming.x, incoming.y))
			{
				m_dont_ask = !m_dont_ask;
				return true;
			}
			if (m_yes_rect.contains(incoming.x, incoming.y))
			{
				answer(true, ctx);
				return true;
			}
			if (m_no_rect.contains(incoming.x, incoming.y))
			{
				answer(false, ctx);
				return true;
			}
		}
		if (incoming.type == event_type::key_down && incoming.key == key_code::escape)
		{
			answer(false, ctx); // Escape is No
			return true;
		}
		return false;
	}

	void yes_no_dialog::answer(bool confirmed, screen_context& ctx)
	{
		ctx.audio.play_ui_click();
		if (m_on_result)
		{
			m_on_result(confirmed, confirmed && m_dont_ask); // don't-ask-again applies only to a confirm, not a No
		}
		request_close();
	}

#ifdef DEF_CLAUDE_TESTING
	void yes_no_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
	{
		static_cast<void>(ctx);
		// the drop confirm keeps its long-standing widget ids (drop / cancel) for the tracked flows
		const bool is_drop = m_spec.id == dialog_id::drop_confirm;
		add_widget(out, is_drop ? "drop" : "yes", widget_kind::button, lang::get(m_spec.yes_id), m_yes_rect);
		add_widget(out, is_drop ? "cancel" : "no", widget_kind::button, lang::get(m_spec.no_id), m_no_rect);
		if (has_dont_ask())
		{
			add_widget_value(out, "dont_ask", widget_kind::checkbox, lang::get(m_spec.dont_ask_id), m_checkbox_rect,
			                 std::string(checkbox_value(m_dont_ask)));
		}
	}
#endif

} // namespace hb::client
