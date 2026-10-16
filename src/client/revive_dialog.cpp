#include "revive_dialog.h"

#include "asset_ids.h"
#include "sound_manager.h"
#include "content_box.h" // draw_kit_button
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
		set_size(panel_width, panel_height);
	}

	int revive_dialog::page_content_height(int /*page*/) const
	{
		return content_region_height; // under the viewport so it never overflows -> no scrollbar
	}

	void revive_dialog::layout_page(int /*page*/, const rect& area, int /*top_y*/, screen_context& ctx)
	{
		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		const rect size = m_revive.frame_size(buttons);
		m_revive.place(buttons, area.x + (area.width - size.width) / 2,
		               area.y + area.height - size.height - btn_bottom_pad);
	}

	void revive_dialog::render_contents(renderer& target, int /*page*/, const rect& area, screen_context& ctx)
	{
		font& body = ctx.dialog_font_regular;
		rich_text::draw_centred(target, m_body, lang::get("world.death_message"), {}, rich_text::all_syntax, body,
		                        line_gap, area.x, area.width, area.y + message_top_pad, ui_colors::panel_body);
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
