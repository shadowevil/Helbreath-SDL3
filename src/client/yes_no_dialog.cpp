#include "yes_no_dialog.h"

#include "asset_ids.h"
#include "sound_manager.h"
#include "content_box.h" // kit_button
#include "lang.h"
#include "renderer.h"
#include "screen.h" // screen_context
#include "sprite.h"
#include "ui_colors.h"

#include <algorithm>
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
		fit_content(ctx);
	}

	void yes_no_dialog::fit_content(screen_context& ctx)
	{
		// fit the wrapped message, the optional checkbox row and the button row (the widest fixed element); only when
		// the message, the line height or the UI scale changed, never per frame
		const int line = ctx.dialog_font_regular.get_line_height();
		const float scale = window_scale(ctx);
		if (m_fitted && line == m_fitted_line && scale == m_fitted_scale)
		{
			return;
		}
		m_fitted = true;
		m_fitted_line = line;
		m_fitted_scale = scale;
		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		const int content_w = kit_button::pair_width(buttons, m_yes, m_no);
		// the same layout draw_centred runs (same face set and width), so render_contents reuses this cached block
		const rich_text::faces face_set{ctx.dialog_font_regular, nullptr, nullptr, nullptr, 1.0f, message_line_gap};
		const int wrapped_h = m_body.layout(m_message, m_arguments, rich_text::all_syntax, face_set, content_w).height;
		const int body_h = std::max(wrapped_h, message_lines * line);
		const int checkbox_row = has_dont_ask() ? checkbox_h + checkbox_to_button_gap : 0;
		const rect button = kit_button::frame_size(buttons, answer_width);
		m_content_h = content_top_pad + body_h + message_to_checkbox_gap + checkbox_row + button.height + btn_bottom_pad;
		set_content_size(content_w, m_content_h, ctx); // the manager re-centres a changed popup before the draw
	}

	int yes_no_dialog::page_content_height(int /*page*/) const
	{
		return m_content_h; // fitted in fit_content; never scrolls
	}

	void yes_no_dialog::layout_page(int /*page*/, const rect& area, int /*top_y*/, screen_context& ctx)
	{
		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		const rect button = m_yes.frame_size(buttons);
		const int by = area.y + area.height - button.height - btn_bottom_pad;
		kit_button::place_centred_pair(buttons, m_yes, m_no, area, by);
		// the "Don't ask again" checkbox row sits just above the buttons, left-aligned in the content
		m_dont_ask.set_bounds(rect{area.x + checkbox_side_inset, by - checkbox_h - checkbox_to_button_gap,
		                           area.width - 2 * checkbox_side_inset, checkbox_h});
	}

	void yes_no_dialog::render_contents(renderer& target, int /*page*/, const rect& area, screen_context& ctx)
	{
		font& body = ctx.dialog_font_regular;
		rich_text::draw_centred(target, m_body, m_message, m_arguments, rich_text::all_syntax, body, message_line_gap,
		                        area.x, area.width, area.y + content_top_pad, ui_colors::panel_body);

		// the "Don't ask again" checkbox: the kit checkbox (shared with the settings toggles), label right
		if (has_dont_ask())
		{
			m_dont_ask.render(target, checkbox_font(ctx.fonts, window_scale(ctx)), ctx.dialog_font_label,
			                  lang::get(m_spec.dont_ask_id));
		}

		// Yes is the action asked for (bold); No backs out
		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		m_yes.render(target, buttons, ctx.dialog_button_faces(), lang::get(m_spec.yes_id));
		m_no.render(target, buttons, ctx.dialog_button_faces(), lang::get(m_spec.no_id));
	}

	bool yes_no_dialog::handle_page_event(const event& incoming, int /*page*/, screen_context& ctx)
	{
		bool activated = false;
		if (m_yes.handle_event(incoming, ctx.audio, activated))
		{
			if (activated)
			{
				answer(true);
			}
			return true;
		}
		if (m_no.handle_event(incoming, ctx.audio, activated))
		{
			if (activated)
			{
				answer(false);
			}
			return true;
		}
		bool changed = false;
		if (has_dont_ask() && m_dont_ask.handle_event(incoming, changed))
		{
			return true;
		}
		if (incoming.type == event_type::key_down && incoming.key == key_code::escape)
		{
			ctx.audio.play_ui_click();
			answer(false); // Escape is No
			return true;
		}
		return false;
	}

	void yes_no_dialog::answer(bool confirmed)
	{
		if (m_on_result)
		{
			m_on_result(confirmed, confirmed && m_dont_ask.value()); // don't-ask-again applies only to a confirm, not a No
		}
		request_close();
	}

#ifdef DEF_CLAUDE_TESTING
	void yes_no_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
	{
		static_cast<void>(ctx);
		// the drop confirm keeps its long-standing widget ids (drop / cancel) for the tracked flows
		const bool is_drop = m_spec.id == dialog_id::drop_confirm;
		add_widget(out, is_drop ? "drop" : "yes", widget_kind::button, lang::get(m_spec.yes_id), m_yes.bounds());
		add_widget(out, is_drop ? "cancel" : "no", widget_kind::button, lang::get(m_spec.no_id), m_no.bounds());
		if (has_dont_ask())
		{
			add_widget_value(out, "dont_ask", widget_kind::checkbox, lang::get(m_spec.dont_ask_id), m_dont_ask.bounds(),
			                 std::string(checkbox_value(m_dont_ask.value())));
		}
	}
#endif

	void yes_no_dialog::cancel_page_press()
	{
		m_yes.cancel_press();
		m_no.cancel_press();
		m_dont_ask.cancel_press();
	}

} // namespace hb::client
