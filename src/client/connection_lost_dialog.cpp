#include "connection_lost_dialog.h"

#include "ui_slots.h"
#include "content_box.h" // kit_button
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

	connection_lost_dialog::connection_lost_dialog(std::function<void()> on_acknowledge, std::string body_id)
		: notification_dialog(dialog_id::connection_lost, std::string(lang::get("world.connection_lost_title"))),
		  m_on_acknowledge(std::move(on_acknowledge)),
		  m_body_id(std::move(body_id))
	{
	}

	void connection_lost_dialog::on_open(screen_context& ctx)
	{
		m_body.fit(lang::get(m_body_id), {}, ctx.dialog_font_regular, message_popup_body::message_width);
		set_content_size(message_popup_body::message_width, page_content_height(0), ctx);
	}

	std::optional<color> connection_lost_dialog::modal_backdrop() const
	{
		return ui_colors::connection_lost_scrim;
	}

	int connection_lost_dialog::page_content_height(int /*page*/) const
	{
		return m_body.content_height(0, m_ok.frame_size().height);
	}

	void connection_lost_dialog::layout_page(int /*page*/, const rect& area, int /*top_y*/, screen_context& /*ctx*/)
	{
		const rect size = m_ok.frame_size();
		m_ok.place(area.x + (area.width - size.width) / 2, message_popup_body::button_row_y(area, size.height));
	}

	void connection_lost_dialog::render_contents(renderer& target, int /*page*/, const rect& area, screen_context& ctx)
	{
		m_body.draw(target, lang::get(m_body_id), {}, ctx.dialog_font_regular, area);
		// OK is the action the notice asks for (bold)
		m_ok.render(target, ctx.ui_widgets[ui_widgets::buttons], ctx.dialog_button_faces(),
		            lang::get("world.connection_lost_ok"));
	}

	bool connection_lost_dialog::handle_page_event(const event& incoming, int /*page*/, screen_context& ctx)
	{
		bool activated = false;
		if (m_ok.handle_event(incoming, ctx.audio, activated))
		{
			if (activated)
			{
				acknowledge();
			}
			return true;
		}
		const bool key_ok = incoming.type == event_type::key_down &&
		                    (incoming.key == key_code::enter || incoming.key == key_code::escape);
		if (key_ok)
		{
			if (!m_acknowledged)
			{
				ctx.audio.play_ui_click();
			}
			acknowledge();
			return true;
		}
		return false;
	}

	void connection_lost_dialog::acknowledge()
	{
		if (m_acknowledged)
		{
			return;
		}
		m_acknowledged = true;
		if (m_on_acknowledge)
		{
			m_on_acknowledge();
		}
	}

#ifdef DEF_CLAUDE_TESTING
	void connection_lost_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& /*ctx*/)
	{
		add_widget(out, "ok", widget_kind::button, lang::get("world.connection_lost_ok"), m_ok.bounds());
	}
#endif

	void connection_lost_dialog::cancel_page_press()
	{
		m_ok.cancel_press();
	}

} // namespace hb::client
