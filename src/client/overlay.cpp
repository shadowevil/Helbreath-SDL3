#include "overlay.h"

#include "asset_ids.h"
#include "content_box.h"
#include "lang.h"
#include "screen.h" // screen_context, waiting_popup_cancel_delay_seconds
#include "sound_manager.h"
#include "sprite.h"
#include "ui_colors.h"

#include <cstddef>
#include <utility>

namespace hb::client
{
	overlay::overlay(screen_context& context)
		: m_context(context)
	{
		// the button blits at its frame's native size, so its rect IS that size
		const auto frame = m_context.ui_widgets[ui_widgets::buttons].get_frame(ui_widgets::kit_btn_l_normal);
		m_button_width = frame.logical_width();
		m_button_height = frame.logical_height();
		sprite& box = m_context.ui_widgets[ui_widgets::content_box];
		m_border_height = box.get_frame(ui_widgets::cb_thick_bl).logical_height();
		m_header_rise = content_box_header_rise(box, label_header_style);
	}

	rect overlay::panel_area() const
	{
		const int view_width = m_context.target.ui_width();
		const int view_height = m_context.target.ui_height();
		const int box_height = m_header_rise + panel_height;
		return rect{(view_width - panel_width) / 2, (view_height - box_height) / 2 + m_header_rise, panel_width,
		            panel_height};
	}

	rect overlay::button_rect() const
	{
		const rect area = panel_area();
		return rect{area.x + (area.width - m_button_width) / 2,
		            area.y + area.height - m_border_height - content_gap - m_button_height, m_button_width,
		            m_button_height};
	}

	void overlay::show(state new_state, std::string_view title, std::string_view text, std::function<void()> action)
	{
		// a wait that only changes its stage (Connecting -> Waiting for response) is the same wait: its Cancel
		// delay keeps counting from the start
		if (new_state != state::busy || m_state != state::busy)
		{
			m_elapsed = 0.0;
		}
		m_state = new_state;
		m_title = title;
		// the panel never resizes while shown, so the wrap happens once here, not per frame
		m_lines = m_context.font_general.wrap_text(text, panel_width - text_side_margin * 2);
		m_action = std::move(action);
	}

	void overlay::show_busy(std::string_view title, std::string_view text, std::function<void()> on_cancel)
	{
		show(state::busy, title, text, std::move(on_cancel));
	}

	void overlay::show_message(std::string_view title, std::string_view text,
	                           std::function<void()> on_dismiss)
	{
		show(state::message, title, text, std::move(on_dismiss));
	}

	void overlay::hide()
	{
		m_state = state::hidden;
		m_title.clear();
		m_lines.clear();
		m_action = {};
	}

	bool overlay::button_visible() const
	{
		if (m_state == state::message)
		{
			return true;
		}
		return m_state == state::busy && m_action && m_elapsed >= waiting_popup_cancel_delay_seconds;
	}

	void overlay::activate()
	{
		// hide() before the callback: the callback may show a new overlay or switch screens
		const std::function<void()> action = std::move(m_action);
		hide();
		if (action)
		{
			action();
		}
	}

	bool overlay::handle_event(const event& incoming)
	{
		if (m_state == state::hidden)
		{
			return false;
		}
		const bool shown = button_visible();
		const bool left_down = incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left;
		const bool on_button = left_down && shown && button_rect().contains(incoming.x, incoming.y);
		const bool escape = incoming.type == event_type::key_down && incoming.key == key_code::escape;
		if (m_state == state::message)
		{
			// a message is one action, so its OK, a click anywhere, Enter and Escape all dismiss it (the bridge
			// flows dismiss with a click on a point no widget covers)
			const bool enter = incoming.type == event_type::key_down && incoming.key == key_code::enter;
			if (left_down || enter || escape)
			{
				if (on_button)
				{
					m_context.audio.play_ui_click();
				}
				activate();
			}
			return true;
		}
		// a wait: only its Cancel gives it up, by click or Escape, and only once the shared delay has shown it
		if (on_button || (escape && shown))
		{
			if (on_button)
			{
				m_context.audio.play_ui_click();
			}
			activate();
		}
		return true; // modal: active overlay consumes everything
	}

	void overlay::update(double step_seconds)
	{
		if (m_state != state::hidden)
		{
			m_elapsed += step_seconds;
		}
	}

	void overlay::render(renderer& target)
	{
		if (m_state == state::hidden)
		{
			return;
		}

		// the WHOLE window, side strips included, so the cover-fit backdrop is fully veiled
		target.fill_output(veil_color);

		// the content-box panel (thick frame + header 2 label, no bottom ornament), centered
		sprite& box = m_context.ui_widgets[ui_widgets::content_box];
		font& title_font = m_context.font_title;
		font& body_font = m_context.font_general;
		const rect area = panel_area();
		// the plate stretches to the title it is about to carry (content_box.h), so a long one is never clipped
		draw_content_box(target, box, area,
		                 content_box_style{.thick_frame = true, .header = label_header_style, .show_label = true,
		                                   .label_min_width = content_box_title_plate_width(box, title_font, m_title),
		                                   .bottom_ornament = false});

		// the title on the header's label plate
		if (!m_title.empty())
		{
			draw_content_box_title(target, box, area, title_font, m_title);
		}

		// nothing escapes the panel even if a message is absurdly long
		target.push_clip(area);

		// body: the pre-wrapped lines, each centered, the block centered between the title and the button row; the
		// row is reserved even before a wait's Cancel shows, so the text never jumps when it appears
		const int line_height = body_font.get_line_height() + line_gap;
		const int content_top = area.y + body_top_offset;
		const rect button = button_rect();
		const int content_bottom = button.y - button_body_gap;
		const int block_height = static_cast<int>(m_lines.size()) * line_height - line_gap;
		int line_y = content_top + (content_bottom - content_top - block_height) / 2;

		for (std::size_t i = 0; i < m_lines.size(); ++i)
		{
			const std::string* shown = &m_lines[i];
			std::string with_dots;
			if (m_state == state::busy && i == m_lines.size() - 1)
			{
				// animated dots ride the last line; centering measures without them (no wobble)
				const int dots = 1 + static_cast<int>(m_elapsed / dot_interval_seconds) % dot_count;
				with_dots = m_lines[i] + std::string(static_cast<std::size_t>(dots), busy_dot);
				shown = &with_dots;
			}
			const int line_x = area.x + (area.width - body_font.measure_text(m_lines[i])) / 2;
			body_font.draw_text_shadowed(target, *shown, line_x, line_y, ui_colors::panel_body,
			                             ui_colors::text_shadow);
			line_y += line_height;
		}

		if (button_visible())
		{
			// a message's OK is the action it asks for (bold); a wait's Cancel is the way back (regular)
			const bool message = m_state == state::message;
			draw_kit_button(target, m_context.ui_widgets[ui_widgets::buttons], m_context.general_button_faces(),
			                button, lang::get(message ? "overlay.ok" : "overlay.cancel"),
			                ui_widgets::kit_btn_l_normal,
			                button.contains(m_context.mouse_x, m_context.mouse_y), false,
			                message ? kit_button_role::primary : kit_button_role::secondary);
		}

		target.pop_clip();
	}

#ifdef DEF_CLAUDE_TESTING
	void overlay::agent_widgets(std::vector<agent_widget>& out) const
	{
		if (!button_visible())
		{
			return;
		}
		std::vector<agent_widget> mine;
		if (m_state == state::message)
		{
			add_widget(mine, "overlay.ok", widget_kind::button, lang::get("overlay.ok"), button_rect());
		}
		else
		{
			add_widget(mine, "overlay.cancel", widget_kind::button, lang::get("overlay.cancel"), button_rect());
		}
		set_widget_owner(mine, 0, "overlay");
		// the report is front to back and the modal overlay is in front of the whole page, so it goes first
		out.insert(out.begin(), mine.begin(), mine.end());
	}
#endif

} // namespace hb::client
