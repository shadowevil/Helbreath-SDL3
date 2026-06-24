#include "exit_screen.h"

#include "asset_ids.h"
#include "content_box.h"
#include "lang.h"
#include "sprite.h"
#include "ui_colors.h"

#include <algorithm>
#include <cstddef>
#include <string_view>
#include <vector>

namespace hb::client
{
namespace
{

constexpr color background_color{0, 0, 0, 255};
constexpr int view_width = 640;  // the 640x480 logical view (the HD backdrop scales to fill it)
constexpr int view_height = 480;

// a plain, semi-transparent darkened panel (no header / title / ornaments), matching
// the create/select screens, auto-sized around the centered farewell text
constexpr float panel_fill_opacity = 0.75f; // 25% transparent, like create/select
constexpr float panel_fill_darken = 0.50f;  // then darkened 50%
constexpr int panel_frame = 16;             // the thick frame thickness
constexpr int panel_pad_x = 34;             // gap from the text to the frame, horizontally
constexpr int panel_pad_y = 26;             // and vertically
constexpr int line_gap = 8;                 // extra space between message lines
constexpr color text_color = ui_colors::panel_body; // light text on the dark panel fill
constexpr color text_shadow = ui_colors::text_shadow;

// original timing: the window destroys itself at frame count 100 (Game.cpp:25524+)
constexpr double auto_quit_seconds = 100.0 / 60.0;

// the farewell message split into its lines (on '\n'), each centered in the panel
std::vector<std::string_view> message_lines(std::string_view text)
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

} // namespace

exit_screen::exit_screen(screen_context& context)
	: screen(context)
{
	// measure the farewell text + its auto-sized, centered panel once (the message never changes)
	m_lines = message_lines(lang::get("exit.message"));
	font& text_font = m_context.font_regular;
	const int line_count = static_cast<int>(m_lines.size());
	int max_width = 0;
	for (const std::string_view line : m_lines)
	{
		max_width = std::max(max_width, text_font.measure_text(line));
	}
	m_block_height = line_count * text_font.get_line_height() + (line_count - 1) * line_gap;
	const int panel_width = max_width + 2 * (panel_frame + panel_pad_x);
	const int panel_height = m_block_height + 2 * (panel_frame + panel_pad_y);
	m_panel = rect{(640 - panel_width) / 2, (480 - panel_height) / 2, panel_width, panel_height};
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
	target.clear(background_color);
	// 16:9 backdrop, cover-fit to fill the whole window (full image at 16:9, central 4:3 region at 4:3)
	m_context.ui_screens[ui_screens::quit].draw_screen_cover(target, ui_screens::quit_page);

	sprite& box = m_context.ui_widgets[ui_widgets::content_box];
	draw_content_box(target, box, m_panel,
	                 content_box_style{.thick_frame = true,
	                                   .header = 0,
	                                   .bottom_ornament = false,
	                                   .fill_opacity = panel_fill_opacity,
	                                   .fill_darken = panel_fill_darken});

	font& text_font = m_context.font_regular;
	const int line_height = text_font.get_line_height();
	int y = m_panel.y + (m_panel.height - m_block_height) / 2;
	for (const std::string_view line : m_lines)
	{
		const int x = m_panel.x + (m_panel.width - text_font.measure_text(line)) / 2;
		text_font.draw_text_shadowed(target, line, x, y, text_color, text_shadow);
		y += line_height + line_gap;
	}
}

} // namespace hb::client
