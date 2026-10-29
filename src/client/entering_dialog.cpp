#include "entering_dialog.h"

#include "ui_slots.h"
#include "content_box.h" // kit_button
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
	}

	void entering_dialog::show_failure(std::string message)
	{
		m_message = std::move(message);
		m_failed = true;
		m_button.set_width(back_width);
		m_button.set_role(kit_button_role::primary);
		m_button.clear_hover();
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
		m_row_h = std::max(kit_button::frame_size(cancel_width).height,
		                   kit_button::frame_size(back_width).height);
		m_body.fit(m_message, {}, ctx.dialog_font_regular, content_width, reserved_lines);
		m_sized_height = page_content_height(0);
		set_content_size(content_width, m_sized_height, ctx);
	}

	int entering_dialog::page_content_height(int /*page*/) const
	{
		// the button row is reserved from the start, so the panel never grows when the Cancel appears
		return m_body.content_height(0, m_row_h);
	}

	void entering_dialog::layout_page(int /*page*/, const rect& area, int /*top_y*/, screen_context& ctx)
	{
		// a failure swaps the message: fit re-wraps only on that change; a reason longer than the reserved band
		// re-sizes the panel once (the manager re-centres it before the draw)
		m_body.fit(m_message, {}, ctx.dialog_font_regular, area.width, reserved_lines);
		if (const int height = page_content_height(0); height != m_sized_height)
		{
			m_sized_height = height;
			set_content_size(content_width, height, ctx);
		}
		if (!offers_leave())
		{
			m_button.unplace(); // a wait shows no button until the shared delay has passed
			return;
		}
		const rect size = m_button.frame_size();
		const int row_y = message_popup_body::button_row_y(area, m_row_h);
		m_button.place(area.x + (area.width - size.width) / 2, row_y + (m_row_h - size.height) / 2);
	}

	std::string_view entering_dialog::button_label() const
	{
		return lang::get(m_failed ? "world.enter_failed_back" : "world.entering_cancel");
	}

	void entering_dialog::render_contents(renderer& target, int /*page*/, const rect& area, screen_context& ctx)
	{
		m_body.draw(target, m_message, {}, ctx.dialog_font_regular, area);
		if (!offers_leave())
		{
			return; // a wait shows no button until the shared delay has passed
		}
		// a failure's way back is the action it asks for (bold); a wait's Cancel only gives up (regular)
		m_button.render(target, ctx.ui_widgets[ui_widgets::buttons], ctx.dialog_button_faces(), button_label());
	}

	bool entering_dialog::handle_page_event(const event& incoming, int /*page*/, screen_context& ctx)
	{
		bool activated = false;
		if (offers_leave() && m_button.handle_event(incoming, ctx.audio, activated))
		{
			if (activated)
			{
				leave();
			}
			return true;
		}
		return false;
	}

	void entering_dialog::leave()
	{
		if (m_left)
		{
			return;
		}
		m_left = true;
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
			add_widget(out, "back", widget_kind::button, button_label(), m_button.bounds());
		}
		else
		{
			add_widget(out, "cancel", widget_kind::button, button_label(), m_button.bounds());
		}
	}
#endif

	void entering_dialog::cancel_page_press()
	{
		m_button.cancel_press();
	}

} // namespace hb::client
