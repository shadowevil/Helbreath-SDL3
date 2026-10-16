#include "resurrect_offer_dialog.h"

#include "asset_ids.h"
#include "content_box.h" // draw_kit_button
#include "lang.h"
#include "renderer.h"
#include "screen.h" // screen_context
#include "sound_manager.h"
#include "sprite.h"
#include "ui_colors.h"

#include "shared/util/units.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <string>
#include <utility>
#include <vector>

namespace hb::client
{

	resurrect_offer_dialog::resurrect_offer_dialog(std::function<void(bool)> on_answer)
		: notification_dialog(dialog_id::resurrect_offer,
		                      std::string(lang::get("world.resurrect_offer_title"))),
		  m_on_answer(std::move(on_answer))
	{
		set_size(placeholder_width, placeholder_height);
	}

	void resurrect_offer_dialog::fit(screen_context& ctx)
	{
		const int line = ctx.dialog_font_regular.get_line_height();
		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		m_content_h = content_pad + message_lines * line + countdown_gap + line + content_pad +
		              m_yes.frame_size(buttons).height + content_pad;
		set_content_size(kit_button::pair_width(buttons, m_yes, m_no), m_content_h, ctx);
	}

	void resurrect_offer_dialog::on_open(screen_context& ctx)
	{
		fit(ctx);
	}

	void resurrect_offer_dialog::set_offer(std::string caster_name, std::uint32_t caster_id,
	                                       std::uint32_t expires_ms, screen_context& ctx)
	{
		// the caster name is an argument (server content, inserted as data); the sentence around it is lang.json text
		m_caster_name[0] = std::move(caster_name);
		m_caster_id = caster_id;
		m_remaining = static_cast<double>(expires_ms) / hb::shared::units::milliseconds_per_second;
		m_answered = false; // a fresh prompt: without this, a still-open reply to a prior offer would arrive dead
		m_yes.clear_hover();
		m_no.clear_hover();
		fit(ctx); // the new name may wrap differently, and the panel is sized to its content
	}

	void resurrect_offer_dialog::update(double step_seconds)
	{
		dialog::update(step_seconds);
		if (m_answered || m_remaining <= 0.0)
		{
			return; // already answered, or already lapsed - either way there is no countdown left to run
		}
		m_remaining -= step_seconds;
		if (m_remaining <= 0.0)
		{
			// the lapse: m_on_answer is deliberately not called, since a timeout is not a "no" (class comment)
			m_remaining = 0.0;
			request_close();
		}
	}

	int resurrect_offer_dialog::page_content_height(int /*page*/) const
	{
		return m_content_h; // fitted in fit(); never scrolls
	}

	void resurrect_offer_dialog::layout_page(int /*page*/, const rect& area, int /*top_y*/, screen_context& ctx)
	{
		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		const int by = area.y + area.height - m_yes.frame_size(buttons).height - content_pad;
		kit_button::place_centred_pair(buttons, m_yes, m_no, area, by);
	}

	void resurrect_offer_dialog::render_contents(renderer& target, int /*page*/, const rect& area,
	                                             screen_context& ctx)
	{
		font& body = ctx.dialog_font_regular;
		int y = area.y + content_pad;
		y += rich_text::draw_centred(target, m_body, lang::get("world.resurrect_offer_body"), m_caster_name,
		                             rich_text::all_syntax, body, message_line_gap, area.x, area.width, y,
		                             ui_colors::panel_body);

		// the countdown as one substituted sentence, not a number glued to a label (lets translation reorder it);
		// ceil so the last whole second reads "1", not "0", for its whole duration
		const std::array<std::string, 1> seconds{std::to_string(std::max(0, static_cast<int>(std::ceil(m_remaining))))};
		rich_text::draw_centred(target, m_countdown, lang::get("world.resurrect_offer_countdown"), seconds,
		                        rich_text::all_syntax, body, 0, area.x, area.width, y + countdown_gap,
		                        ui_colors::gold_label);

		// Yes is the action the offer asks for (bold); No declines
		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		m_yes.render(target, buttons, ctx.dialog_button_faces(), lang::get("world.resurrect_offer_yes"));
		m_no.render(target, buttons, ctx.dialog_button_faces(), lang::get("world.resurrect_offer_no"));
	}

	void resurrect_offer_dialog::answer(bool accept)
	{
		if (m_answered)
		{
			return; // one answer per offer; a double click must not put two on the wire
		}
		m_answered = true;
		if (m_on_answer)
		{
			m_on_answer(accept);
		}
		request_close();
	}

	bool resurrect_offer_dialog::handle_page_event(const event& incoming, int /*page*/, screen_context& ctx)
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
		if (incoming.type == event_type::key_down && incoming.key == key_code::escape)
		{
			if (!m_answered)
			{
				ctx.audio.play_ui_click();
			}
			answer(false); // Escape is No
			return true;
		}
		return false;
	}

#ifdef DEF_CLAUDE_TESTING
	void resurrect_offer_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
	{
		static_cast<void>(ctx);
		add_widget(out, "yes", widget_kind::button, lang::get("world.resurrect_offer_yes"), m_yes.bounds());
		add_widget(out, "no", widget_kind::button, lang::get("world.resurrect_offer_no"), m_no.bounds());
	}
#endif

	void resurrect_offer_dialog::cancel_page_press()
	{
		m_yes.cancel_press();
		m_no.cancel_press();
	}

} // namespace hb::client
