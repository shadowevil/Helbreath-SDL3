#include "overlay.h"

#include "content_box.h"
#include "lang.h"
#include "ui_colors.h"

#include <cstddef>
#include <utility>

namespace hb::client
{
	namespace
	{

		constexpr color veil_color{0, 0, 0, 140};

		// the content-box panel: a fixed, centered box (content_box derives its slice geometry from the area)
		constexpr int panel_width = 320;
		constexpr int panel_height = 160;
		constexpr int text_side_margin = 28; // body wrap inset from the panel sides

		constexpr int body_top_offset = 28;    // body starts below the top border / header label
		constexpr int hint_bottom_offset = 32; // the "click to continue" hint sits up from the bottom
		constexpr int line_gap = 3;

		constexpr double dot_interval_seconds = 0.35;
		constexpr int dot_count = 3;

	} // namespace

	overlay::overlay(font& body_font, font& title_font, sprite& content_box_sprite)
		: m_body_font(body_font), m_title_font(title_font), m_content_box(content_box_sprite)
	{
	}

	void overlay::show(state new_state, std::string_view title, std::string_view text,
	                   std::function<void()> on_dismiss)
	{
		m_state = new_state;
		m_title = title;
		// the panel never resizes while shown, so the wrap happens once here, not per frame
		m_lines = m_body_font.wrap_text(text, panel_width - text_side_margin * 2);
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
				// hide() before the callback: the callback may show a new overlay or switch screens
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

		// dim the WHOLE window (incl. widescreen side strips), not just the 4:3 view, so the cover-fit
		// backdrop behind is fully veiled
		target.fill_output(veil_color);

		// the content-box panel (thick frame + header 2 label, no bottom ornament), centered
		const rect area{(640 - panel_width) / 2, (480 - panel_height) / 2, panel_width, panel_height};
		// the plate stretches to the title it is about to carry (content_box.h), so a long one is never clipped
		draw_content_box(target, m_content_box, area,
		                 content_box_style{.thick_frame = true, .header = 2, .show_label = true,
		                                   .label_min_width = content_box_title_plate_width(
		                                       m_content_box, m_title_font, m_title),
		                                   .bottom_ornament = false});

		// the title on the header's label plate
		if (!m_title.empty())
		{
			draw_content_box_title(target, m_content_box, area, m_title_font, m_title);
		}

		// nothing escapes the panel even if a message is absurdly long
		target.push_clip(area);

		// body: the pre-wrapped lines, each centered, the block centered between the title and hint areas
		const int line_height = m_body_font.get_line_height() + line_gap;
		const int content_top = area.y + body_top_offset;
		const int content_bottom = area.y + area.height - hint_bottom_offset;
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
			const int line_x = area.x + (area.width - m_body_font.measure_text(m_lines[i])) / 2;
			m_body_font.draw_text_shadowed(target, *shown, line_x, line_y, ui_colors::panel_body,
			                               ui_colors::text_shadow);
			line_y += line_height;
		}

		if (m_state == state::message)
		{
			const std::string_view hint = lang::get("overlay.continue_hint");
			const int hint_x = area.x + (area.width - m_body_font.measure_text(hint)) / 2;
			m_body_font.draw_text_shadowed(target, hint, hint_x, area.y + area.height - hint_bottom_offset,
			                               ui_colors::panel_hint, ui_colors::text_shadow);
		}

		target.pop_clip();
	}

} // namespace hb::client
