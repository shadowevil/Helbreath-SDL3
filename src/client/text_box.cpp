#include "text_box.h"

#include "clipboard.h"
#include "emoji_text.h"
#include "panel.h"
#include "ui_colors.h"

#include <algorithm>
#include <utility>

namespace hb::client
{
	text_box::text_box(rect bounds, font& text_font, bool masked, std::size_t max_length)
		: m_bounds(bounds), m_font(&text_font), m_masked(masked), m_max_length(max_length)
	{
	}

	bool text_box::is_printable_ascii(char character)
	{
		return character >= first_printable_ascii && character <= last_printable_ascii;
	}

	bool text_box::contains(int x, int y) const
	{
		return x >= m_bounds.x && x < m_bounds.x + m_bounds.width &&
		       y >= m_bounds.y && y < m_bounds.y + m_bounds.height;
	}

	void text_box::set_active(bool active)
	{
		m_active = active;
		m_dragging = false;
		reset_blink();
	}

	void text_box::set_value(std::string value)
	{
		m_value = std::move(value);
		if (m_value.size() > m_max_length)
		{
			m_value.resize(m_max_length);
		}
		m_caret = m_value.size();
		m_anchor = m_caret;
		ensure_caret_visible();
	}

	void text_box::clear()
	{
		m_value.clear();
		m_caret = 0;
		m_anchor = 0;
		m_scroll = 0;
	}

	std::string text_box::display_string() const
	{
		if (!m_masked)
		{
			return m_value;
		}
		return std::string(m_value.size(), mask_character);
	}

	bool text_box::emoji_tokens() const
	{
		// a masked field shows one star per byte; an edit unit wider than a byte would break that count
		return m_emoji_face != nullptr && !m_masked;
	}

	int text_box::measure_display(std::string_view shown) const
	{
		return emoji_tokens() ? emoji_text::measure(*m_font, *m_emoji_face, shown)
		                      : m_font->measure_text(shown);
	}

	std::size_t text_box::step_back(std::size_t index) const
	{
		if (index == 0)
		{
			return 0;
		}
		return emoji_tokens() ? emoji_text::previous_edit_index(m_value, index) : index - 1;
	}

	std::size_t text_box::step_forward(std::size_t index) const
	{
		if (index >= m_value.size())
		{
			return m_value.size();
		}
		return emoji_tokens() ? emoji_text::next_edit_index(m_value, index) : index + 1;
	}

	int text_box::caret_pixel(std::size_t index) const
	{
		const std::string shown = display_string();
		return measure_display(std::string_view{shown.data(), std::min(index, shown.size())});
	}

	std::size_t text_box::index_from_pixel(int local_x) const
	{
		const std::string shown = display_string();
		const int target = local_x + m_scroll - text_pad_x;
		int width = 0;
		std::size_t at = 0;
		while (at < shown.size())
		{
			// by EDIT UNIT, so a click over an emoji lands on its nearer edge, never inside the shortcode
			const std::size_t next_index = step_forward(at);
			const int next = measure_display(std::string_view{shown.data(), next_index});
			if (target < (width + next) / 2)
			{
				return at;
			}
			width = next;
			at = next_index;
		}
		return shown.size();
	}

	bool text_box::has_selection() const
	{
		return m_caret != m_anchor;
	}

	void text_box::selection_range(std::size_t& first, std::size_t& last) const
	{
		first = std::min(m_caret, m_anchor);
		last = std::max(m_caret, m_anchor);
	}

	void text_box::erase_selection()
	{
		std::size_t first = 0;
		std::size_t last = 0;
		selection_range(first, last);
		m_value.erase(first, last - first);
		m_caret = first;
		m_anchor = first;
	}

	void text_box::insert_text(std::string_view text)
	{
		if (has_selection())
		{
			erase_selection();
		}
		for (const char character : text)
		{
			if (!is_printable_ascii(character) || m_value.size() >= m_max_length)
			{
				continue;
			}
			const bool digit = character >= '0' && character <= '9';
			const bool alphanumeric = (character >= 'a' && character <= 'z') ||
			                          (character >= 'A' && character <= 'Z') || digit;
			if (m_alphanumeric_only && !alphanumeric)
			{
				continue;
			}
			if (m_digits_only && !digit)
			{
				continue;
			}
			m_value.insert(m_value.begin() + static_cast<std::ptrdiff_t>(m_caret), character);
			++m_caret;
		}
		m_anchor = m_caret;
		ensure_caret_visible();
		reset_blink();
	}

	bool text_box::replace_range(std::size_t begin, std::size_t end, std::string_view text)
	{
		begin = std::min(begin, m_value.size());
		end = std::clamp(end, begin, m_value.size());
		// the cap counts the bytes that will be SENT, exactly as typing the shortcode by hand would
		if (m_value.size() - (end - begin) + text.size() > m_max_length)
		{
			return false;
		}
		m_value.replace(begin, end - begin, text);
		m_caret = begin + text.size();
		m_anchor = m_caret;
		ensure_caret_visible();
		reset_blink();
		return true;
	}

	void text_box::move_caret(std::size_t index, bool keep_selection)
	{
		m_caret = std::min(index, m_value.size());
		if (!keep_selection)
		{
			m_anchor = m_caret;
		}
		ensure_caret_visible();
		reset_blink();
	}

	void text_box::ensure_caret_visible()
	{
		const int inner_width = m_bounds.width - text_pad_x * 2;
		const int caret_x = caret_pixel(m_caret);
		if (caret_x - m_scroll < 0)
		{
			m_scroll = caret_x;
		}
		else if (caret_x - m_scroll > inner_width)
		{
			m_scroll = caret_x - inner_width;
		}
		m_scroll = std::max(m_scroll, 0);
	}

	void text_box::reset_blink()
	{
		m_blink_elapsed = 0.0;
		m_caret_visible = true;
	}

	void text_box::begin_mouse_selection(int x)
	{
		move_caret(index_from_pixel(x - m_bounds.x), false);
		m_dragging = true;
	}

	void text_box::handle_event(const event& incoming)
	{
		if (!m_active)
		{
			return;
		}

		switch (incoming.type)
		{
		case event_type::text_input:
			insert_text(incoming.text);
			break;
		case event_type::mouse_move:
			if (m_dragging)
			{
				move_caret(index_from_pixel(incoming.x - m_bounds.x), true);
			}
			break;
		case event_type::mouse_button_up:
			m_dragging = false;
			break;
		case event_type::key_down:
			on_key_down(incoming);
			break;
		default:
			break;
		}
	}

	void text_box::on_key_down(const event& incoming)
	{
		if (incoming.ctrl)
		{
			on_ctrl_key(incoming.key);
			return;
		}
		switch (incoming.key)
		{
		case key_code::left:
			on_caret_left(incoming.shift);
			break;
		case key_code::right:
			move_caret(step_forward(m_caret), incoming.shift);
			break;
		case key_code::home:
			move_caret(0, incoming.shift);
			break;
		case key_code::end:
			move_caret(m_value.size(), incoming.shift);
			break;
		case key_code::backspace:
			erase_backward();
			break;
		case key_code::del:
			erase_forward();
			break;
		default:
			break;
		}
	}

	void text_box::on_ctrl_key(key_code key)
	{
		switch (key)
		{
		case key_code::a:
			select_all();
			break;
		case key_code::c:
			copy_selection();
			break;
		case key_code::x:
			cut_selection();
			break;
		case key_code::v:
			insert_text(clipboard::get_text());
			break;
		default:
			break;
		}
	}

	void text_box::on_caret_left(bool extend_selection)
	{
		if (m_caret > 0)
		{
			move_caret(step_back(m_caret), extend_selection);
		}
		else if (!extend_selection)
		{
			move_caret(0, false);
		}
	}

	void text_box::select_all()
	{
		m_anchor = 0;
		m_caret = m_value.size();
		ensure_caret_visible();
	}

	void text_box::copy_selection() const
	{
		if (!has_selection())
		{
			return;
		}
		std::size_t first = 0;
		std::size_t last = 0;
		selection_range(first, last);
		clipboard::set_text(m_value.substr(first, last - first));
	}

	void text_box::cut_selection()
	{
		if (!has_selection())
		{
			return;
		}
		copy_selection();
		erase_selection();
		ensure_caret_visible();
	}

	void text_box::erase_backward()
	{
		if (has_selection())
		{
			erase_selection();
		}
		else if (m_caret > 0)
		{
			// one edit unit: a backspace over an emoji takes the whole ":shortcode:"
			const std::size_t from = step_back(m_caret);
			m_value.erase(from, m_caret - from);
			m_caret = from;
			m_anchor = m_caret;
		}
		ensure_caret_visible();
		reset_blink();
	}

	void text_box::erase_forward()
	{
		if (has_selection())
		{
			erase_selection();
		}
		else if (m_caret < m_value.size())
		{
			m_value.erase(m_caret, step_forward(m_caret) - m_caret);
		}
		ensure_caret_visible();
		reset_blink();
	}

	void text_box::update(double step_seconds)
	{
		if (!m_active)
		{
			return;
		}
		m_blink_elapsed += step_seconds;
		if (m_blink_elapsed >= caret_blink_seconds)
		{
			m_blink_elapsed -= caret_blink_seconds;
			m_caret_visible = !m_caret_visible;
		}
	}

	void text_box::render(renderer& target)
	{
		if (!m_chromeless) // a chromeless field is text only - it sits on a transparent overlay
		{
			target.fill_rect(m_bounds, field_color);
			draw_outline(target, m_bounds, m_active ? border_active : border_inactive);
		}

		const rect inner{m_bounds.x + border_width, m_bounds.y + border_width, m_bounds.width - border_width * 2,
		                 m_bounds.height - border_width * 2};
		target.push_clip(inner);

		const std::string shown = display_string();
		const int text_x = m_bounds.x + text_pad_x - m_scroll;
		const int text_y = m_bounds.y + (m_bounds.height - m_font->get_line_height()) / 2;

		if (has_selection())
		{
			std::size_t first = 0;
			std::size_t last = 0;
			selection_range(first, last);
			const int select_left = caret_pixel(first);
			const int select_right = caret_pixel(last);
			target.fill_rect(rect{text_x + select_left, inner.y + selection_inset,
			                      select_right - select_left, inner.height - selection_inset * 2},
			                 selection_color);
		}

		if (emoji_tokens())
		{
			// the mixed run: shadowed text, each authored ":shortcode:" as one colour glyph (emoji_text.h)
			emoji_text::draw_shadowed_scaled(target, *m_font, *m_emoji_face, shown, static_cast<float>(text_x),
			                                 static_cast<float>(text_y), emoji_text::unit_scale,
			                                 m_chromeless ? m_ink : text_color, ui_colors::text_shadow);
		}
		else if (m_chromeless)
		{
			// the original three-offset shadow, so the text reads over whatever the overlay lets through
			m_font->draw_text_shadowed(target, shown, text_x, text_y, m_ink, ui_colors::text_shadow);
		}
		else
		{
			m_font->draw_text(target, shown, text_x, text_y, text_color);
		}

		if (m_active && m_caret_visible)
		{
			const int caret_x = text_x + caret_pixel(m_caret);
			target.fill_rect(rect{caret_x, inner.y + caret_inset, caret_width, inner.height - caret_inset * 2},
			                 caret_color);
		}

		target.pop_clip();
	}

	//============================================================================
	// text_box_group
	//============================================================================

	void text_box_group::add(text_box& box)
	{
		m_boxes.push_back(&box);
	}

	void text_box_group::deactivate_all()
	{
		for (text_box* box : m_boxes)
		{
			box->set_active(false);
		}
		m_active_index = no_active_box;
	}

	void text_box_group::activate(std::size_t index)
	{
		if (index >= m_boxes.size())
		{
			return;
		}
		deactivate_all();
		m_active_index = static_cast<int>(index);
		m_boxes[index]->set_active(true);
	}

	text_box* text_box_group::get_active()
	{
		return (m_active_index >= 0) ? m_boxes[static_cast<std::size_t>(m_active_index)] : nullptr;
	}

	bool text_box_group::handle_event(const event& incoming)
	{
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
		{
			for (std::size_t i = 0; i < m_boxes.size(); ++i)
			{
				if (m_boxes[i]->contains(incoming.x, incoming.y))
				{
					activate(i);
					m_boxes[i]->begin_mouse_selection(incoming.x);
					return true;
				}
			}
			deactivate_all();
			return false;
		}

		if (incoming.type == event_type::key_down && incoming.key == key_code::tab && !m_boxes.empty())
		{
			const int count = static_cast<int>(m_boxes.size());
			int next = incoming.shift ? m_active_index - 1 : m_active_index + 1;
			if (next < 0)
			{
				next = count - 1;
			}
			if (next >= count)
			{
				next = 0;
			}
			activate(static_cast<std::size_t>(next));
			return true;
		}

		text_box* active = get_active();
		if (active != nullptr)
		{
			active->handle_event(incoming);
			return incoming.type == event_type::text_input || incoming.type == event_type::key_down;
		}
		return false;
	}

	void text_box_group::update(double step_seconds)
	{
		for (text_box* box : m_boxes)
		{
			box->update(step_seconds);
		}
	}

	void text_box_group::render(renderer& target)
	{
		for (text_box* box : m_boxes)
		{
			box->render(target);
		}
	}

} // namespace hb::client
