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

int overlay::panel_width() const
{
	if (!m_panel_art.is_empty())
	{
		const hb::shared::pak::sprite_frame frame = m_panel_art.get_frame(0);
		if (frame.width > 0)
		{
			return frame.width;
		}
	}
	return fallback_width;
}

int overlay::panel_height() const
{
	if (!m_panel_art.is_empty())
	{
		const hb::shared::pak::sprite_frame frame = m_panel_art.get_frame(0);
		if (frame.height > 0)
		{
			return frame.height;
		}
	}
	return fallback_height;
}

void overlay::show(state new_state, std::string_view title, std::string_view text,
                   std::function<void()> on_dismiss)
{
	m_state = new_state;
	m_title = title;
	// the panel never resizes while shown, so the wrap happens once here, not per frame
	m_lines = m_body_font.wrap_text(text, panel_width() - text_side_margin * 2);
	m_on_dismiss = std::move(on_dismiss);
	m_elapsed = 0.0;
}

void overlay::show_busy(std::string_view title, std::string_view text)
{
	show(state::busy, title, text, {});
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
	const int width = panel_width();
	const int height = panel_height();
	const int panel_x = (640 - width) / 2;
	const int panel_y = (480 - height) / 2;
	if (!m_panel_art.is_empty())
	{
		m_panel_art.draw(target, 0, panel_x, panel_y);
	}
	else
	{
		draw_panel(target, rect{panel_x, panel_y, width, height});
	}

	// nothing escapes the panel even if a message is absurdly long
	target.push_clip(rect{panel_x, panel_y, width, height});

	int content_top = panel_y + title_top_offset;
	if (!m_title.empty())
	{
		// the original headline treatment: deep red over the warm emboss under-pass
		const int title_x = panel_x + (width - m_title_font.measure_text(m_title)) / 2;
		m_title_font.draw_text_embossed(target, m_title, title_x, panel_y + title_top_offset,
		                                ui_colors::sprfont_headline,
		                                ui_colors::sprfont_headline_emboss);
		content_top += m_title_font.get_line_height() + line_gap;
	}

	// body: the pre-wrapped lines, each centered, the block centered between the
	// title and the hint areas
	const int line_height = m_body_font.get_line_height() + line_gap;
	const int content_bottom = panel_y + height - hint_bottom_offset;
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
			with_dots = m_lines[i] + std::string(static_cast<std::size_t>(dots), '.');
			shown = &with_dots;
		}
		const int line_x = panel_x + (width - m_body_font.measure_text(m_lines[i])) / 2;
		m_body_font.draw_text_shadowed(target, *shown, line_x, line_y, ui_colors::panel_body,
		                               ui_colors::text_shadow);
		line_y += line_height;
	}

	if (m_state == state::message)
	{
		const std::string_view hint = lang::get("overlay.continue_hint");
		const int hint_x = panel_x + (width - m_body_font.measure_text(hint)) / 2;
		m_body_font.draw_text_shadowed(target, hint, hint_x, panel_y + height - hint_bottom_offset,
		                               ui_colors::panel_hint, ui_colors::text_shadow);
	}

	target.pop_clip();
}

} // namespace hb::client
