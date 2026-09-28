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
	namespace
	{

		constexpr int view_height = 480;  // the UI view is 480 tall; the window centres vertically in it
		constexpr int panel_width = 240;
		constexpr int panel_height = 120;
		// the scroll content height: kept comfortably UNDER the panel's interior viewport so the scroll_view never
		// reports overflow (no scrollbar). content_rect is always the viewport, so the button still bottom-anchors.
		constexpr int content_region_height = panel_height - 44;
		constexpr int line_gap = 2;       // extra px between wrapped message lines
		constexpr int message_top_pad = 8;
		constexpr int revive_btn_w = 74;  // kit_btn_l
		constexpr int revive_btn_h = 17;
		constexpr int btn_bottom_pad = 8;

	} // namespace

	revive_dialog::revive_dialog(std::function<void()> on_revive)
		: dialog(dialog_id::revive, std::string(lang::get("world.death_title")), dialog_tier::normal),
		  m_on_revive(std::move(on_revive))
	{
		set_size(panel_width, panel_height);
	}

	void revive_dialog::on_open(screen_context& ctx)
	{
		// centre in the live window width before the first render (the in-game screen fills the window, so centre
		// against ui_width rather than a fixed 640, which would sit left of centre when the window is wide)
		center_in(ctx.target.ui_width(), view_height);
	}

	int revive_dialog::page_content_height(int /*page*/) const
	{
		return content_region_height; // under the viewport so it never overflows -> no scrollbar
	}

	void revive_dialog::layout_page(int /*page*/, const rect& area, int /*top_y*/, screen_context& /*ctx*/)
	{
		const int bx = area.x + (area.width - revive_btn_w) / 2;
		const int by = area.y + area.height - revive_btn_h - btn_bottom_pad;
		m_revive_rect = rect{bx, by, revive_btn_w, revive_btn_h};
	}

	void revive_dialog::render_contents(renderer& target, int /*page*/, const rect& area, screen_context& ctx)
	{
		font& body = ctx.dialog_font_regular;
		const std::vector<std::string> lines = body.wrap_text(std::string(lang::get("world.death_message")), area.width);
		const int line_step = body.get_line_height() + line_gap;
		int y = area.y + message_top_pad;
		for (const std::string& line : lines)
		{
			body.draw_text_centered(target, line, area.x, area.width, y, ui_colors::panel_body);
			y += line_step;
		}
		draw_kit_button(target, ctx.ui_widgets[ui_widgets::buttons], ctx.dialog_font_label, m_revive_rect,
		                lang::get("world.revive"), ui_widgets::kit_btn_l_normal, m_revive_hover, false);
	}

	bool revive_dialog::handle_page_event(const event& incoming, int /*page*/, screen_context& ctx)
	{
		if (incoming.type == event_type::mouse_move)
		{
			m_revive_hover = m_revive_rect.contains(incoming.x, incoming.y);
			return false;
		}
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left &&
		    m_revive_rect.contains(incoming.x, incoming.y))
		{
			ctx.audio.play_ui_click();
			if (m_on_revive)
			{
				m_on_revive();
			}
			return true;
		}
		return false;
	}

#ifdef DEF_CLAUDE_TESTING
	void revive_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
	{
		static_cast<void>(ctx);
		// This window has no close button and ignores Escape, so Revive is the ONLY way out of the dead
		// state short of leaving the world - which makes it the one control a death test cannot do without.
		add_widget(out, "revive", widget_kind::button, lang::get("world.revive"), m_revive_rect);
	}
#endif

} // namespace hb::client
