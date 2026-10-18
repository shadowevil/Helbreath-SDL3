#include "ui_edit_core.h"

#include "font.h"

#include <algorithm>

namespace hb::client
{

	void edit_core::selection_range(std::size_t& first, std::size_t& last) const
	{
		first = std::min(caret, anchor);
		last = std::max(caret, anchor);
	}

	void edit_core::reset_blink()
	{
		blink_elapsed = 0.0;
		caret_visible = true;
	}

	void edit_core::advance_blink(double step_seconds)
	{
		blink_elapsed += step_seconds;
		if (blink_elapsed >= caret_blink_seconds)
		{
			blink_elapsed -= caret_blink_seconds;
			caret_visible = !caret_visible;
		}
	}

	std::size_t edit_core::word_stop_back(std::size_t from) const
	{
		const auto blank = [this](std::size_t at) { return value[at] == ' ' || value[at] == line_break; };
		while (from > 0 && blank(from - 1))
		{
			--from;
		}
		while (from > 0 && !blank(from - 1))
		{
			--from;
		}
		return from;
	}

	std::size_t edit_core::word_stop_forward(std::size_t from) const
	{
		const auto blank = [this](std::size_t at) { return value[at] == ' ' || value[at] == line_break; };
		while (from < value.size() && blank(from))
		{
			++from;
		}
		while (from < value.size() && !blank(from))
		{
			++from;
		}
		return from;
	}

	void edit_core::erase_selection()
	{
		std::size_t first = 0;
		std::size_t last = 0;
		selection_range(first, last);
		value.erase(first, last - first);
		caret = first;
		anchor = first;
	}

	void edit_core::erase_range(std::size_t from, std::size_t to)
	{
		to = std::min(to, value.size());
		from = std::min(from, to);
		value.erase(from, to - from);
		if (caret >= to)
		{
			caret -= to - from;
		}
		else if (caret > from)
		{
			caret = from;
		}
		anchor = caret;
	}

	void edit_core::erase_word(bool backward)
	{
		if (!has_selection())
		{
			anchor = backward ? word_stop_back(caret) : word_stop_forward(caret);
		}
		erase_selection();
	}

	std::string edit_core::filtered(std::string_view text, const input_filter& filter)
	{
		std::string out;
		out.reserve(text.size());
		for (std::size_t at = 0; at < text.size(); ++at)
		{
			const char character = text[at];
			if (filter.line_breaks && character == carriage_return)
			{
				out += line_break;
				if (at + 1 < text.size() && text[at + 1] == line_break)
				{
					++at; // CR LF is one break
				}
				continue;
			}
			if (filter.line_breaks && (character == tab_character || character == line_break))
			{
				out += character == tab_character ? ' ' : line_break;
				continue;
			}
			const bool digit = character >= '0' && character <= '9';
			const bool letter = (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z');
			const bool refused = !is_printable_ascii(character) || (filter.alphanumeric_only && !digit && !letter) ||
			                     (filter.digits_only && !digit);
			if (refused)
			{
				continue;
			}
			out += character;
		}
		return out;
	}

	void edit_core::insert(std::string_view text, const input_filter& filter, const fits_rule& fits)
	{
		if (has_selection())
		{
			erase_selection();
		}
		const std::string clean = filtered(text, filter);
		std::string candidate = value;
		candidate.insert(caret, clean);
		if (fits(candidate))
		{
			value = std::move(candidate);
			caret += clean.size();
		}
		else
		{
			// past a cap: as much as still fits goes in, one character at a time (typing and a long paste alike)
			for (const char character : clean)
			{
				std::string one = value;
				one.insert(one.begin() + static_cast<std::ptrdiff_t>(caret), character);
				if (fits(one))
				{
					value = std::move(one);
					++caret;
				}
			}
		}
		anchor = caret;
	}

	bool edit_core::replace_range(std::size_t begin, std::size_t end, std::string_view text, const fits_rule& fits)
	{
		begin = std::min(begin, value.size());
		end = std::clamp(end, begin, value.size());
		// the caps count what will be SENT, exactly as typing the shortcode by hand would
		std::string candidate = value;
		candidate.replace(begin, end - begin, text);
		if (!fits(candidate))
		{
			return false;
		}
		value = std::move(candidate);
		caret = begin + text.size();
		anchor = caret;
		return true;
	}

	bool edit_core::is_printable_ascii(char character)
	{
		return character >= first_printable_ascii && character <= last_printable_ascii;
	}

	bool edit_core::fits_caps(std::string_view candidate, std::size_t max_bytes, std::size_t max_visible,
	                          rich_text::allowed_syntax syntax)
	{
		if (candidate.size() > max_bytes)
		{
			return false;
		}
		return max_visible == 0 || rich_text::visible_length(candidate, syntax) <= max_visible;
	}

	void field_placeholder::draw(renderer& target, font& field_face, const rect& clip, int x, int y, bool empty,
	                             bool focused) const
	{
		if (!visible || text.empty() || !empty || (focused && when == placeholder_shows::while_empty_unfocused))
		{
			return;
		}
		font& hint_face = face != nullptr ? *face : field_face;
		target.push_clip(clip);
		if (shadowed)
		{
			hint_face.draw_text_shadowed(target, text, x, y, ink, ui_colors::text_shadow);
		}
		else
		{
			hint_face.draw_text(target, text, x, y, ink);
		}
		target.pop_clip();
	}

} // namespace hb::client
