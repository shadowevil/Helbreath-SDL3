#include "resurrect_offer_dialog.h"

#include "asset_ids.h"
#include "content_box.h" // draw_kit_button
#include "lang.h"
#include "renderer.h"
#include "screen.h" // screen_context
#include "sound_manager.h"
#include "sprite.h"
#include "ui_colors.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <string>
#include <utility>
#include <vector>

namespace hb::client
{

	namespace
	{
		// The button row is the widest fixed element, exactly as it is on the drop confirmation - the two kit
		// buttons plus the gap between them set the panel's minimum width, and the message wraps inside it.
		constexpr int button_w = 74; // kit_btn_l
		constexpr int button_h = 17;
		constexpr int button_gap = 12;
		// How many wrapped lines the panel is sized for. Two is what the question needs with a name of any
		// reasonable length; a third would leave a blank band under every ordinary offer.
		constexpr int message_lines = 2;
		constexpr int content_pad = 6;
		constexpr int countdown_gap = 4;
		constexpr double milliseconds_per_second = 1000.0;
	} // namespace

	resurrect_offer_dialog::resurrect_offer_dialog(std::function<void(bool)> on_answer)
		: notification_dialog(dialog_id::resurrect_offer,
		                      std::string(lang::get("world.resurrect_offer_title"))),
		  m_on_answer(std::move(on_answer))
	{
		set_size(240, 140);  // a placeholder; fit() sizes the panel to its content once the offer arrives
		center_in(640, 480); // re-centred to the live window in fit()
	}

	void resurrect_offer_dialog::fit(screen_context& ctx)
	{
		const int line = ctx.dialog_font_regular.get_line_height();
		m_content_h = content_pad + message_lines * line + countdown_gap + line + content_pad + button_h +
		              content_pad;
		set_content_size(button_w * 2 + button_gap, m_content_h, ctx);
		// centre on the WHOLE window, never the 4:3 world view: this is a screen-anchored prompt and the
		// constructor could only centre in the 640 default.
		center_in(ctx.target.ui_width(), 480);
	}

	void resurrect_offer_dialog::on_open(screen_context& ctx)
	{
		fit(ctx);
	}

	void resurrect_offer_dialog::set_offer(std::string caster_name, std::uint32_t caster_id,
	                                       std::uint32_t expires_ms, screen_context& ctx)
	{
		// THE NAME IS SUBSTITUTED RAW. A character name is server-authored content: it travels as the internal
		// name and is shown as it arrived, never localized and never prettified. The SENTENCE around it is
		// client UI text and comes from lang.json, which is the localization split working in one line.
		m_message = std::vformat(lang::get("world.resurrect_offer_body"), std::make_format_args(caster_name));
		m_caster_id = caster_id;
		m_remaining = static_cast<double>(expires_ms) / milliseconds_per_second;
		// A REPLACEMENT IS A FRESH PROMPT. Clearing m_answered matters: without it a player who answered one
		// offer (and whose dialog is briefly still up) would have the next offer's buttons dead on arrival.
		m_answered = false;
		m_yes_hover = false;
		m_no_hover = false;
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
			// THE LAPSE, AND IT ANSWERS NOTHING. The server told us how long the offer stands and will say
			// nothing when it runs out, so closing ourselves is the only thing that takes this off a dead
			// player's screen. m_on_answer is deliberately NOT called: a timeout is the absence of an answer,
			// and sending a "no" for it would be the client inventing an intent the player never expressed.
			m_remaining = 0.0;
			request_close();
		}
	}

	int resurrect_offer_dialog::page_content_height(int /*page*/) const
	{
		return m_content_h; // fitted in fit(); never scrolls
	}

	void resurrect_offer_dialog::layout_page(int /*page*/, const rect& area, int /*top_y*/,
	                                         screen_context& /*ctx*/)
	{
		const int by = area.y + area.height - button_h - content_pad;
		const int bx = area.x + (area.width - (button_w * 2 + button_gap)) / 2;
		m_yes_rect = rect{bx, by, button_w, button_h};
		m_no_rect = rect{bx + button_w + button_gap, by, button_w, button_h};
	}

	void resurrect_offer_dialog::render_contents(renderer& target, int /*page*/, const rect& area,
	                                             screen_context& ctx)
	{
		font& body = ctx.dialog_font_regular;
		int y = area.y + content_pad;
		for (const std::string& line : body.wrap_text(m_message, area.width))
		{
			body.draw_text_centered(target, line, area.x, area.width, y, ui_colors::panel_body);
			y += body.get_line_height() + 2;
		}

		// THE COUNTDOWN, as one substituted sentence rather than a number glued to a label - the same rule the
		// settings revert countdown follows, so a translation can put the figure wherever its grammar wants it.
		// Ceil, so the last whole second is shown as "1" and not as "0" for its whole duration.
		const int seconds = std::max(0, static_cast<int>(std::ceil(m_remaining)));
		body.draw_text_centered(target,
		                        std::vformat(lang::get("world.resurrect_offer_countdown"),
		                                     std::make_format_args(seconds)),
		                        area.x, area.width, y + countdown_gap, ui_colors::gold_label);

		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		draw_kit_button(target, buttons, ctx.dialog_font_label, m_yes_rect,
		                lang::get("world.resurrect_offer_yes"), ui_widgets::kit_btn_l_normal, m_yes_hover,
		                false);
		draw_kit_button(target, buttons, ctx.dialog_font_label, m_no_rect,
		                lang::get("world.resurrect_offer_no"), ui_widgets::kit_btn_l_normal, m_no_hover, false);
	}

	void resurrect_offer_dialog::answer(bool accept, screen_context& ctx)
	{
		if (m_answered)
		{
			return; // one answer per offer; a double click must not put two on the wire
		}
		m_answered = true;
		ctx.audio.play_ui_click();
		if (m_on_answer)
		{
			m_on_answer(accept);
		}
		request_close();
	}

	bool resurrect_offer_dialog::handle_page_event(const event& incoming, int /*page*/, screen_context& ctx)
	{
		if (incoming.type == event_type::mouse_move)
		{
			m_yes_hover = m_yes_rect.contains(incoming.x, incoming.y);
			m_no_hover = m_no_rect.contains(incoming.x, incoming.y);
			return false;
		}
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
		{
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
		return false;
	}

#ifdef DEF_CLAUDE_TESTING
	void resurrect_offer_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
	{
		static_cast<void>(ctx);
		add_widget(out, "yes", widget_kind::button, lang::get("world.resurrect_offer_yes"), m_yes_rect);
		add_widget(out, "no", widget_kind::button, lang::get("world.resurrect_offer_no"), m_no_rect);
	}
#endif

} // namespace hb::client
