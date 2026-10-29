#include "revive_dialog.h"

#include "ui_slots.h"
#include "sound_manager.h"
#include "content_box.h" // kit_button
#include "font.h"
#include "lang.h"
#include "screen.h"
#include "sprite.h"
#include "ui_colors.h"

#include <string>
#include <utility>
#include <vector>

namespace hb::client
{

	revive_dialog::revive_dialog(std::function<void()> on_revive)
		: dialog(dialog_id::revive, std::string(lang::get("world.death_title")), dialog_tier::normal),
		  m_on_revive(std::move(on_revive))
	{
		set_size(placeholder_width, placeholder_height);
	}

	void revive_dialog::on_open(screen_context& ctx)
	{
		m_body.fit(lang::get("world.death_message"), {}, ctx.dialog_font_regular, message_popup_body::message_width);
		set_content_size(message_popup_body::message_width, page_content_height(0), ctx);
	}

	int revive_dialog::page_content_height(int /*page*/) const
	{
		return m_body.content_height(0, m_revive.frame_size().height); // fitted in on_open; never scrolls
	}

	void revive_dialog::layout_page(int /*page*/, const rect& area, int /*top_y*/, screen_context& /*ctx*/)
	{
		const rect size = m_revive.frame_size();
		m_revive.place(area.x + (area.width - size.width) / 2, message_popup_body::button_row_y(area, size.height));
	}

	void revive_dialog::render_contents(renderer& target, int /*page*/, const rect& area, screen_context& ctx)
	{
		m_body.draw(target, lang::get("world.death_message"), {}, ctx.dialog_font_regular, area);
		// Revive is the action the window asks for (bold)
		m_revive.render(target, ctx.ui_widgets[ui_widgets::buttons], ctx.dialog_button_faces(),
		                lang::get("world.revive"));
	}

	bool revive_dialog::handle_page_event(const event& incoming, int /*page*/, screen_context& ctx)
	{
		bool activated = false;
		if (!m_revive.handle_event(incoming, ctx.audio, activated))
		{
			return false;
		}
		if (activated && m_on_revive)
		{
			m_on_revive();
		}
		return true;
	}

#ifdef DEF_CLAUDE_TESTING
	void revive_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
	{
		static_cast<void>(ctx);
		// with no close button and Escape ignored, Revive is a death test's only way out short of leaving the world
		add_widget(out, "revive", widget_kind::button, lang::get("world.revive"), m_revive.bounds());
	}
#endif

	void revive_dialog::cancel_page_press()
	{
		m_revive.cancel_press();
	}

} // namespace hb::client
