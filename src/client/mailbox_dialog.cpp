#include "mailbox_dialog.h"

#include "asset_ids.h"
#include "content_box.h" // draw_kit_button
#include "font.h"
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

	mailbox_dialog::mailbox_dialog(std::function<void()> on_close_request)
		: dialog(dialog_id::mailbox, std::string(lang::get("world.mailbox.title")), dialog_tier::normal),
		  m_on_close_request(std::move(on_close_request))
	{
	}

	void mailbox_dialog::on_open(screen_context& ctx)
	{
		// the button blits at its frame's native size, so its rect IS that size
		const auto frame = ctx.ui_widgets[ui_widgets::buttons].get_frame(ui_widgets::kit_btn_l_normal);
		m_button_w = frame.logical_width();
		m_button_h = frame.logical_height();
		font& body = ctx.dialog_font_regular;
		const rich_text::block& laid =
			m_body.layout(lang::get("world.mailbox.placeholder"), {}, rich_text::all_syntax,
			              rich_text::faces{body, nullptr, nullptr, nullptr, 1.0f, line_gap}, content_width);
		m_block_height = laid.rows.empty() ? 0 : laid.height - line_gap;
		set_content_size(content_width, page_content_height(0), ctx);
		center_in(ctx.target.ui_width(), dialog_view_height);
	}

	void mailbox_dialog::dismiss()
	{
		if (m_close_requested)
		{
			return; // already asked; object_dialog_end closes the window
		}
		m_close_requested = true;
		if (m_on_close_request)
		{
			m_on_close_request();
		}
	}

	int mailbox_dialog::page_content_height(int /*page*/) const
	{
		return top_gap + m_block_height + button_gap + m_button_h + bottom_gap;
	}

	void mailbox_dialog::layout_page(int /*page*/, const rect& area, int top_y, screen_context& /*ctx*/)
	{
		m_close_rect = rect{area.x + (area.width - m_button_w) / 2,
		                    top_y + top_gap + m_block_height + button_gap, m_button_w, m_button_h};
	}

	void mailbox_dialog::render_contents(renderer& target, int /*page*/, const rect& area, screen_context& ctx)
	{
		font& body = ctx.dialog_font_regular;
		rich_text::draw_centred(target, m_body, lang::get("world.mailbox.placeholder"), {}, rich_text::all_syntax, body,
		                        line_gap, area.x, area.width, m_close_rect.y - button_gap - m_block_height,
		                        ui_colors::panel_body);
		// Close is the one action this window offers, so it carries the bold label (ui-kit.md sect. 14)
		draw_kit_button(target, ctx.ui_widgets[ui_widgets::buttons], ctx.dialog_button_faces(), m_close_rect,
		                lang::get("world.mailbox.close"), ui_widgets::kit_btn_l_normal, m_close_hover, false,
		                kit_button_role::primary);
	}

	bool mailbox_dialog::handle_page_event(const event& incoming, int /*page*/, screen_context& ctx)
	{
		if (incoming.type == event_type::mouse_move)
		{
			m_close_hover = m_close_rect.contains(incoming.x, incoming.y);
			return false;
		}
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left &&
		    m_close_rect.contains(incoming.x, incoming.y))
		{
			ctx.audio.play_ui_click();
			dismiss();
			return true;
		}
		return false;
	}

#ifdef DEF_CLAUDE_TESTING
	void mailbox_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& /*ctx*/)
	{
		add_widget(out, "close", widget_kind::button, lang::get("world.mailbox.close"), m_close_rect);
	}
#endif

} // namespace hb::client
