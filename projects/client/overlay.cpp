#include "overlay.h"

#include "lang.h"
#include "panel.h"
#include "ui_colors.h"

#include <utility>
#include <vector>

namespace hb::client
{
namespace
{

constexpr color veil_color{0, 0, 0, 140};

// fallback drawn-panel style (used only if the panel art is missing)
constexpr int fallback_width = 320;
constexpr int fallback_height = 96;

// layout inside the 315x171 stone panel
constexpr int title_top_offset = 26;
constexpr int hint_bottom_offset = 38;
constexpr int text_side_margin = 30; // clears the bronze frame and rivets
constexpr int line_gap = 3;

constexpr double dot_interval_seconds = 0.35;
constexpr int dot_count = 3;

} // namespace

overlay::overlay(font& body_font, font& title_font, sprite& panel_art)
	: m_body_font(body_font), m_title_font(title_font), m_panel_art(panel_art)
{
}

void overlay::show_busy(std::string_view title, std::string_view text)
{
	m_state = state::busy;
	m_title = title;
	m_text = text;
	m_on_dismiss = {};
	m_elapsed = 0.0;
}

void overlay::show_message(std::string_view title, std::string_view text,
                           std::function<void()> on_dismiss)
{
	m_state = state::message;
	m_title = title;
	m_text = text;
	m_on_dismiss = std::move(on_dismiss);
	m_elapsed = 0.0;
}

void overlay::hide()
{
	m_state = state::hidden;
	m_title.clear();
	m_text.clear();
	m_on_dismiss = {};
}

bool overlay::handle_event(const event& incoming)
{
	if (m_state == state::hidden)
	{
		return false;
	}
	if (m_state == state::message)
	{
		const bool dismissed =
			(incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left) ||
			(incoming.type == event_type::key_down &&
			 (incoming.key == key_code::enter || incoming.key == key_code::escape));
		if (dismissed)
		{
			// hide() before the callback: the callback may show a new overlay or
			// switch screens
			const std::function<void()> action = std::move(m_on_dismiss);
			hide();
			if (action)
			{
				action();
			}
		}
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

	target.fill_rect(rect{0, 0, 640, 480}, veil_color);

	// the original stone panel when its art is loaded; the drawn panel otherwise
	const bool sprite_panel = !m_panel_art.is_empty();
	int panel_x = 0, panel_y = 0, panel_width = 0, panel_height = 0;
	if (sprite_panel)
	{
		const hb::shared::pak::sprite_frame frame = m_panel_art.get_frame(0);
		panel_width = (frame.width > 0) ? frame.width : fallback_width;
		panel_height = (frame.height > 0) ? frame.height : fallback_height;
		panel_x = (640 - panel_width) / 2;
		panel_y = (480 - panel_height) / 2;
		m_panel_art.draw(target, 0, panel_x, panel_y);
	}
	else
	{
		panel_width = fallback_width;
		panel_height = fallback_height;
		panel_x = (640 - panel_width) / 2;
		panel_y = (480 - panel_height) / 2;
		draw_panel(target, rect{panel_x, panel_y, panel_width, panel_height});
	}

	// nothing escapes the panel even if a message is absurdly long
	target.push_clip(rect{panel_x, panel_y, panel_width, panel_height});

	int content_top = panel_y + title_top_offset;
	if (!m_title.empty())
	{
		// the original headline treatment: deep red over the warm emboss under-pass
		const int title_x = panel_x + (panel_width - m_title_font.measure_text(m_title)) / 2;
		m_title_font.draw_text_embossed(target, m_title, title_x, panel_y + title_top_offset,
		                                ui_colors::sprfont_headline,
		                                ui_colors::sprfont_headline_emboss);
		content_top += m_title_font.get_line_height() + line_gap;
	}

	// body: word-wrapped, every line centered, the block centered between the title
	// and the hint areas
	const int wrap_width = panel_width - text_side_margin * 2;
	const std::vector<std::string> lines = m_body_font.wrap_text(m_text, wrap_width);
	const int line_height = m_body_font.get_line_height() + line_gap;
	const int content_bottom = panel_y + panel_height - hint_bottom_offset;
	const int block_height = static_cast<int>(lines.size()) * line_height - line_gap;
	int line_y = content_top + (content_bottom - content_top - block_height) / 2;

	for (std::size_t i = 0; i < lines.size(); ++i)
	{
		std::string shown = lines[i];
		if (m_state == state::busy && i == lines.size() - 1)
		{
			// animated dots ride the last line; centering measures without them (no wobble)
			const int dots = 1 + static_cast<int>(m_elapsed / dot_interval_seconds) % dot_count;
			shown.append(static_cast<std::size_t>(dots), '.');
		}
		const int line_x = panel_x + (panel_width - m_body_font.measure_text(lines[i])) / 2;
		m_body_font.draw_text_shadowed(target, shown, line_x, line_y, ui_colors::panel_body,
		                               ui_colors::text_shadow);
		line_y += line_height;
	}

	if (m_state == state::message)
	{
		const std::string_view hint = lang::get("overlay.continue_hint");
		const int hint_x = panel_x + (panel_width - m_body_font.measure_text(hint)) / 2;
		m_body_font.draw_text_shadowed(target, hint, hint_x,
		                               panel_y + panel_height - hint_bottom_offset,
		                               ui_colors::panel_hint, ui_colors::text_shadow);
	}

	target.pop_clip();
}

} // namespace hb::client
