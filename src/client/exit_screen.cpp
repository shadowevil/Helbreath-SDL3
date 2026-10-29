#include "exit_screen.h"

#include "ui_slots.h"
#include "content_box.h"
#include "lang.h"
#include "sprite.h"

#include <algorithm>
#include <cstddef>
#include <string_view>
#include <vector>

namespace hb::client
{

	std::vector<std::string_view> exit_screen::message_lines(std::string_view text)
	{
		std::vector<std::string_view> lines;
		std::size_t start = 0;
		while (true)
		{
			const std::size_t newline = text.find('\n', start);
			if (newline == std::string_view::npos)
			{
				lines.push_back(text.substr(start));
				break;
			}
			lines.push_back(text.substr(start, newline - start));
			start = newline + 1;
		}
		return lines;
	}

	exit_screen::exit_screen(screen_context& context)
		: screen(context)
	{
		m_lines = message_lines(lang::get("exit.message"));
		font& text_font = m_context.font_general;
		const int line_count = static_cast<int>(m_lines.size());
		int max_width = 0;
		for (const std::string_view line : m_lines)
		{
			max_width = std::max(max_width, text_font.measure_text(line));
		}
		m_block_height = line_count * text_font.get_line_height() + (line_count - 1) * line_gap;
		const int panel_width = max_width + 2 * (panel_frame + panel_pad_x);
		const int panel_height = m_block_height + 2 * (panel_frame + panel_pad_y);
		m_panel = rect{(native_width - panel_width) / 2, (native_height - panel_height) / 2, panel_width, panel_height};
	}

	void exit_screen::quit_now()
	{
		if (!m_quit_sent && m_context.request_quit)
		{
			m_quit_sent = true;
			m_context.request_quit();
		}
	}

	void exit_screen::handle_event(const event& incoming)
	{
		// any key or click leaves immediately (original behavior)
		if (incoming.type == event_type::key_down ||
		    (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left))
		{
			quit_now();
		}
	}

	void exit_screen::update(double step_seconds)
	{
		m_elapsed += step_seconds;
		if (m_elapsed >= auto_quit_seconds)
		{
			quit_now();
		}
	}

	void exit_screen::render(renderer& target)
	{
		target.clear(ui_colors::screen_backdrop);
		m_context.ui_screens[ui_screens::quit].draw_screen_cover(target, only_frame);

		sprite& box = m_context.ui_widgets[ui_widgets::content_box];
		draw_content_box(target, box, m_panel,
		                 content_box_style{.thick_frame = true,
		                                   .header = 0,
		                                   .bottom_ornament = false,
		                                   .fill_opacity = panel_fill_opacity,
		                                   .fill_darken = panel_fill_darken});

		font& text_font = m_context.font_general;
		const int line_height = text_font.get_line_height();
		int y = m_panel.y + (m_panel.height - m_block_height) / 2;
		for (const std::string_view line : m_lines)
		{
			const int x = m_panel.x + (m_panel.width - text_font.measure_text(line)) / 2;
			text_font.draw_text_shadowed(target, line, x, y, ui_colors::panel_body, ui_colors::text_shadow);
			y += line_height + line_gap;
		}
	}

} // namespace hb::client
