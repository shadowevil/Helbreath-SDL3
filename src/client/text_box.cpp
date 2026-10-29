#include "text_box.h"

#include "clipboard.h"
#include "panel.h"
#include "ui_colors.h"

#include <algorithm>
#include <utility>

namespace hb::client
{

	std::string trimmed(std::string_view text)
	{
		const auto first = text.find_first_not_of(' ');
		if (first == std::string_view::npos)
		{
			return {};
		}
		const auto last = text.find_last_not_of(' ');
		return std::string(text.substr(first, last - first + 1));
	}

	namespace
	{
		void draw_label_run(renderer& target, font& face, std::string_view text, int x, int y,
		                    const field_label_style& style)
		{
			if (style.shadowed)
			{
				face.draw_text_shadowed(target, text, x, y, style.ink, ui_colors::text_shadow);
				return;
			}
			face.draw_text(target, text, x, y, style.ink);
		}
	}

	void draw_field_label(renderer& target, font& face, std::string_view text, const rect& field, int label_x,
	                      const field_label_style& style)
	{
		draw_label_run(target, face, text, label_x, field.y + (field.height - face.get_line_height()) / 2, style);
	}

	int field_label_above_y(font& face, const rect& field)
	{
		return field.y - field_label_gap - face.get_line_height();
	}

	void draw_field_label_above(renderer& target, font& face, std::string_view text, const rect& field,
	                            const field_label_style& style)
	{
		draw_label_run(target, face, text, field.x, field_label_above_y(face, field), style);
	}

	text_box::text_box(rect bounds, font& text_font, bool masked, std::size_t max_length)
		: m_bounds(bounds), m_font(&text_font), m_masked(masked), m_max_length(max_length)
	{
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
		m_edit.reset_blink();
	}

	int text_box::number_value(int low, int high) const
	{
		int value = 0;
		for (const char character : m_edit.value)
		{
			if (character < '0' || character > '9')
			{
				continue;
			}
			value = value * digit_radix + (character - '0');
			if (value >= high)
			{
				return high;
			}
		}
		return std::max(value, low);
	}

	void text_box::set_value(std::string value)
	{
		m_edit.value = std::move(value);
		if (m_edit.value.size() > m_max_length)
		{
			m_edit.value.resize(m_max_length);
		}
		m_edit.caret = m_edit.value.size();
		m_edit.anchor = m_edit.caret;
		ensure_caret_visible();
	}

	void text_box::clear()
	{
		m_edit.value.clear();
		m_edit.caret = 0;
		m_edit.anchor = 0;
		m_scroll = 0;
	}

	std::string text_box::display_string() const
	{
		if (!m_masked)
		{
			return m_edit.value;
		}
		return std::string(m_edit.value.size(), mask_character);
	}

	bool text_box::live_format() const
	{
		// a masked field shows one star per byte, so it never formats; anything with markup or emoji goes through
		// rich text (an emoji-only box is the same path with nothing to reveal)
		const rich_text::allowed_syntax allowed = live_syntax();
		return !m_masked && (allowed.bold || allowed.italic || allowed.underline || allowed.strike ||
		                     allowed.named_colour || allowed.raw_colour || allowed.emoji);
	}

	rich_text::allowed_syntax text_box::live_syntax() const
	{
		// set_emoji_face opts a box in to emoji glyphs on its own; no face: a shortcode stays its letters
		rich_text::allowed_syntax allowed = m_syntax;
		allowed.emoji = m_emoji_face != nullptr;
		return allowed;
	}

	rich_text::faces text_box::live_faces() const
	{
		// no baked bold / italic for a field: both are synthetic styles of its face
		return rich_text::faces{*m_font, nullptr, nullptr, m_emoji_face};
	}

	const text_box::live_view& text_box::view() const
	{
		if (m_view_value && *m_view_value == m_edit.value && m_view_caret == m_edit.caret && m_view_font == m_font &&
		    m_view_emoji == m_emoji_face)
		{
			return m_view;
		}
		m_view = live_view{};
		const std::vector<rich_text::span> spans = rich_text::parse(m_edit.value, {}, live_syntax());
		const std::vector<std::size_t> shown = rich_text::revealed_markers(spans, m_edit.value.size(), m_edit.caret);

		// every drawn unit in raw order: the parsed characters, plus the markers the caret reveals
		struct item
		{
			std::size_t begin = 0;
			std::size_t end = 0;
			const rich_text::span* style = nullptr; // null = a revealed marker byte
			std::string_view text;
		};
		std::vector<item> items;
		for (const rich_text::span& part : spans)
		{
			if (part.emoji_codepoint != 0)
			{
				items.push_back(item{part.sources.front().begin, part.sources.front().end, &part, part.text});
				continue;
			}
			for (std::size_t at = 0; at < part.text.size(); ++at)
			{
				items.push_back(item{part.sources[at].begin, part.sources[at].end, &part,
				                     std::string_view{part.text}.substr(at, 1)});
			}
		}
		for (const std::size_t byte : shown)
		{
			items.push_back(item{byte, byte + 1, nullptr, std::string_view{m_edit.value}.substr(byte, 1)});
		}
		std::stable_sort(items.begin(), items.end(), [](const item& a, const item& b) { return a.begin < b.begin; });

		// consecutive items of one style draw as one piece, measured by prefix so kerning inside it holds
		const rich_text::faces face_set = live_faces();
		int pen = 0;
		std::size_t at = 0;
		while (at < items.size())
		{
			live_piece piece;
			piece.marker = items[at].style == nullptr;
			if (!piece.marker)
			{
				piece.style = *items[at].style;
				piece.style.sources.clear();
			}
			piece.style.text.clear();
			piece.x = pen;
			const bool glyph = !piece.marker && piece.style.emoji_codepoint != 0;
			int left = 0;
			do
			{
				piece.style.text += items[at].text;
				const int right = rich_text::measure_span(piece.style, piece.style.text, face_set);
				m_view.units.push_back(visible_unit{items[at].begin, items[at].end, pen + left, pen + right});
				left = right;
				++at;
			} while (!glyph && at < items.size() && items[at].style == items[at - 1].style &&
			         (items[at].style == nullptr || items[at].style->emoji_codepoint == 0));
			pen += left;
			m_view.pieces.push_back(std::move(piece));
		}
		m_view_value = m_edit.value;
		m_view_caret = m_edit.caret;
		m_view_font = m_font;
		m_view_emoji = m_emoji_face;
		return m_view;
	}

	bool text_box::fits(std::string_view candidate) const
	{
		return edit_core::fits_caps(candidate, m_max_length, m_max_visible, m_syntax);
	}

	std::size_t text_box::step_back(std::size_t index) const
	{
		if (index == 0)
		{
			return 0;
		}
		if (live_format())
		{
			// to the start of the visible character before the caret; hidden markers are stepped over with it
			const std::vector<visible_unit>& units = view().units;
			for (auto unit = units.rbegin(); unit != units.rend(); ++unit)
			{
				if (unit->end <= index)
				{
					return unit->begin;
				}
			}
			return 0;
		}
		return index - 1;
	}

	std::size_t text_box::step_forward(std::size_t index) const
	{
		if (index >= m_edit.value.size())
		{
			return m_edit.value.size();
		}
		if (live_format())
		{
			for (const visible_unit& unit : view().units)
			{
				if (unit.begin >= index)
				{
					return unit.end;
				}
			}
			return m_edit.value.size();
		}
		return index + 1;
	}

	int text_box::caret_pixel(std::size_t index) const
	{
		if (live_format())
		{
			int x = 0;
			for (const visible_unit& unit : view().units)
			{
				if (unit.end > index)
				{
					break;
				}
				x = unit.right;
			}
			return x;
		}
		const std::string shown = display_string();
		return m_font->measure_text(std::string_view{shown.data(), std::min(index, shown.size())});
	}

	std::size_t text_box::index_from_pixel(int local_x) const
	{
		const int target = local_x + m_scroll - text_pad_x;
		if (live_format())
		{
			for (const visible_unit& unit : view().units)
			{
				if (target < (unit.left + unit.right) / 2)
				{
					return unit.begin;
				}
			}
			return m_edit.value.size();
		}
		const std::string shown = display_string();
		int width = 0;
		std::size_t at = 0;
		while (at < shown.size())
		{
			// by EDIT UNIT, so a click over an emoji lands on its nearer edge, never inside the shortcode
			const std::size_t next_index = step_forward(at);
			const int next = m_font->measure_text(std::string_view{shown.data(), next_index});
			if (target < (width + next) / 2)
			{
				return at;
			}
			width = next;
			at = next_index;
		}
		return shown.size();
	}

	void text_box::insert_text(std::string_view text)
	{
		m_edit.insert(text, m_filter, [this](std::string_view candidate) { return fits(candidate); });
		ensure_caret_visible();
		m_edit.reset_blink();
	}

	bool text_box::replace_range(std::size_t begin, std::size_t end, std::string_view text)
	{
		if (!m_edit.replace_range(begin, end, text, [this](std::string_view candidate) { return fits(candidate); }))
		{
			return false;
		}
		ensure_caret_visible();
		m_edit.reset_blink();
		return true;
	}

	void text_box::move_caret(std::size_t index, bool keep_selection)
	{
		m_edit.caret = std::min(index, m_edit.value.size());
		if (!keep_selection)
		{
			m_edit.anchor = m_edit.caret;
		}
		ensure_caret_visible();
		m_edit.reset_blink();
	}

	void text_box::ensure_caret_visible()
	{
		const int inner_width = m_bounds.width - text_pad_x * 2;
		const int caret_x = caret_pixel(m_edit.caret);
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
			on_ctrl_key(incoming.key, incoming.shift);
			return;
		}
		switch (incoming.key)
		{
		case key_code::left:
			on_caret_left(incoming.shift);
			break;
		case key_code::right:
			move_caret(step_forward(m_edit.caret), incoming.shift);
			break;
		case key_code::home:
			move_caret(0, incoming.shift);
			break;
		case key_code::end:
			move_caret(m_edit.value.size(), incoming.shift);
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

	void text_box::on_ctrl_key(key_code key, bool shift)
	{
		switch (key)
		{
		case key_code::left:
			move_caret(m_edit.word_stop_back(m_edit.caret), shift); // Shift extends the selection by word
			break;
		case key_code::right:
			move_caret(m_edit.word_stop_forward(m_edit.caret), shift);
			break;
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
		case key_code::backspace:
			erase_word_backward();
			break;
		case key_code::del:
			erase_word_forward();
			break;
		default:
			break;
		}
	}

	void text_box::on_caret_left(bool extend_selection)
	{
		if (m_edit.caret > 0)
		{
			move_caret(step_back(m_edit.caret), extend_selection);
		}
		else if (!extend_selection)
		{
			move_caret(0, false);
		}
	}

	void text_box::select_all()
	{
		m_edit.anchor = 0;
		m_edit.caret = m_edit.value.size();
		ensure_caret_visible();
	}

	void text_box::copy_selection() const
	{
		if (!m_edit.has_selection())
		{
			return;
		}
		std::size_t first = 0;
		std::size_t last = 0;
		m_edit.selection_range(first, last);
		clipboard::set_text(m_edit.value.substr(first, last - first));
	}

	void text_box::cut_selection()
	{
		if (!m_edit.has_selection())
		{
			return;
		}
		copy_selection();
		m_edit.erase_selection();
		ensure_caret_visible();
	}

	void text_box::erase_backward()
	{
		if (m_edit.has_selection())
		{
			m_edit.erase_selection();
		}
		else if (m_edit.caret > 0 && live_format())
		{
			erase_live_backward();
		}
		else if (m_edit.caret > 0)
		{
			// one edit unit: a backspace over an emoji takes the whole ":shortcode:"
			m_edit.erase_range(step_back(m_edit.caret), m_edit.caret);
		}
		ensure_caret_visible();
		m_edit.reset_blink();
	}

	void text_box::erase_forward()
	{
		if (m_edit.has_selection())
		{
			m_edit.erase_selection();
		}
		else if (m_edit.caret < m_edit.value.size() && live_format())
		{
			erase_live_forward();
		}
		else if (m_edit.caret < m_edit.value.size())
		{
			m_edit.erase_range(m_edit.caret, step_forward(m_edit.caret));
		}
		ensure_caret_visible();
		m_edit.reset_blink();
	}

	void text_box::erase_word_backward()
	{
		m_edit.erase_word(true);
		ensure_caret_visible();
		m_edit.reset_blink();
	}

	void text_box::erase_word_forward()
	{
		m_edit.erase_word(false);
		ensure_caret_visible();
		m_edit.reset_blink();
	}

	void text_box::erase_live_backward()
	{
		// the shown character before the caret goes - a revealed marker included, which un-formats its pair; with
		// none before it, the raw character right before the caret goes
		const std::vector<visible_unit>& units = view().units;
		std::size_t from = m_edit.caret - 1;
		std::size_t to = m_edit.caret;
		for (auto unit = units.rbegin(); unit != units.rend(); ++unit)
		{
			if (unit->end <= m_edit.caret)
			{
				from = unit->begin;
				to = unit->end;
				break;
			}
		}
		m_edit.erase_range(from, to);
	}

	void text_box::erase_live_forward()
	{
		std::size_t from = m_edit.caret;
		std::size_t to = m_edit.caret + 1;
		for (const visible_unit& unit : view().units)
		{
			if (unit.begin >= m_edit.caret)
			{
				from = unit.begin;
				to = unit.end;
				break;
			}
		}
		m_edit.erase_range(from, to);
	}

	void text_box::update(double step_seconds)
	{
		if (!m_active)
		{
			return;
		}
		m_edit.advance_blink(step_seconds);
	}

	void text_box::render(renderer& target)
	{
		if (!m_chromeless) // a chromeless field is text only - it sits on a transparent overlay
		{
			target.fill_rect(m_bounds, field_color);
			draw_outline(target, m_bounds, m_active ? border_active : border_inactive);
		}

		const rect inner{m_bounds.x + kit_border_px, m_bounds.y + kit_border_px, m_bounds.width - kit_border_px * 2,
		                 m_bounds.height - kit_border_px * 2};
		target.push_clip(inner);

		const std::string shown = display_string();
		const int text_x = m_bounds.x + text_pad_x - m_scroll;
		const int text_y = m_bounds.y + (m_bounds.height - m_font->get_line_height()) / 2;

		if (m_edit.has_selection())
		{
			std::size_t first = 0;
			std::size_t last = 0;
			m_edit.selection_range(first, last);
			const int select_left = caret_pixel(first);
			const int select_right = caret_pixel(last);
			target.fill_rect(rect{text_x + select_left, inner.y + selection_inset,
			                      select_right - select_left, inner.height - selection_inset * 2},
			                 selection_color);
		}

		if (live_format())
		{
			render_live(target, text_x, text_y);
		}
		else if (m_chromeless)
		{
			// the original three-offset shadow, so the text reads over whatever the overlay lets through
			m_font->draw_text_shadowed(target, shown, text_x, text_y, m_ink, ui_colors::text_shadow);
		}
		else
		{
			m_font->draw_text(target, shown, text_x, text_y, m_boxed_ink);
		}
		// the kit placeholder, in its own face's line centred like the text
		font& hint_face = m_placeholder.face != nullptr ? *m_placeholder.face : *m_font;
		m_placeholder.draw(target, *m_font, inner, m_bounds.x + m_placeholder.left_inset.value_or(text_pad_x),
		                   m_bounds.y + (m_bounds.height - hint_face.get_line_height()) / 2, m_edit.value.empty(),
		                   m_active);

		if (m_active && m_edit.caret_visible)
		{
			const int caret_x = text_x + caret_pixel(m_edit.caret);
			target.fill_rect(rect{caret_x, inner.y + caret_inset, caret_width, inner.height - caret_inset * 2},
			                 caret_color);
		}

		target.pop_clip();
	}

	void text_box::render_live(renderer& target, int text_x, int text_y) const
	{
		// the value as it will read: markers hidden, bold and italic in place (HB-0481)
		const live_view& shown = view();
		const rich_text::faces face_set = live_faces();
		const color ink = m_chromeless ? m_ink : m_boxed_ink;
		const color shadow = m_chromeless ? ui_colors::text_shadow : ui_colors::no_shadow;
		color marker_ink = ink;
		marker_ink.a = revealed_marker_alpha;
		for (const live_piece& piece : shown.pieces)
		{
			rich_text::draw_span(target, piece.style, piece.style.text, face_set, static_cast<float>(text_x + piece.x),
			                     static_cast<float>(text_y), piece.marker ? marker_ink : ink,
			                     piece.marker ? ui_colors::no_shadow : shadow);
		}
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
