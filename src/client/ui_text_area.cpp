#include "ui_text_area.h"

#include "clipboard.h"
#include "font.h"
#include "lang.h"
#include "panel.h" // draw_outline
#include "sprite.h"
#include "ui_colors.h"

#include <algorithm>
#include <string>
#include <utility>

namespace hb::client
{

	text_area::text_area(font& text_face, std::size_t max_bytes)
		: m_font(&text_face), m_max_bytes(max_bytes)
	{
	}

	//========================================================================
	// options and the value
	//========================================================================

	void text_area::set_font(font& text_face)
	{
		m_font = &text_face;
	}

	void text_area::set_emoji_face(font* emoji_face)
	{
		m_emoji_face = emoji_face;
		if (m_emoji_face == nullptr)
		{
			m_picker.close("no_face");
		}
	}

	void text_area::set_syntax(rich_text::allowed_syntax allowed)
	{
		m_syntax = allowed;
		m_parse_value.reset();
		m_view_value.reset();
		m_counter_value.reset();
	}

	void text_area::set_counter(font* counter_face, std::string counter_template)
	{
		m_counter_face = counter_face;
		m_counter_template = std::move(counter_template);
		m_counter_value.reset();
		set_bounds(m_bounds); // the field gives up (or takes back) the counter row
	}

	void text_area::set_bounds(const rect& whole)
	{
		m_bounds = whole;
		m_field = whole;
		if (m_counter_face != nullptr)
		{
			m_field.height = std::max(0, whole.height - m_counter_face->get_line_height() - counter_gap);
		}
		const int height = text_viewport().height;
		if (height <= 0)
		{
			return; // no size yet (set_counter before placement): nothing is laid out at a placeholder width
		}
		sync_scroll();
		m_scroll.shift_scroll(0); // the shown offset settles inside the new range at once, never easing in from above
		// a resize (or an edit made before the field had a size) keeps the caret in view, on a whole row
		const int width = wrap_width();
		if (m_follow_owed || height != m_laid_viewport_height || width != m_laid_wrap_width)
		{
			m_laid_viewport_height = height;
			m_laid_wrap_width = width;
			ensure_caret_visible(caret_cause::keyboard);
		}
	}

	bool text_area::is_typeable(char character)
	{
		return character == line_break || (character >= first_printable_ascii && character <= last_printable_ascii);
	}

	std::string text_area::filtered(std::string_view text)
	{
		std::string out;
		out.reserve(text.size());
		for (std::size_t at = 0; at < text.size(); ++at)
		{
			const char character = text[at];
			if (character == carriage_return)
			{
				out += line_break;
				if (at + 1 < text.size() && text[at + 1] == line_break)
				{
					++at; // CR LF is one break
				}
				continue;
			}
			if (character == tab_character)
			{
				out += ' ';
				continue;
			}
			if (is_typeable(character))
			{
				out += character;
			}
		}
		return out;
	}

	bool text_area::fits(std::string_view candidate) const
	{
		if (candidate.size() > m_max_bytes)
		{
			return false;
		}
		if (static_cast<std::size_t>(std::count(candidate.begin(), candidate.end(), line_break)) > m_max_breaks)
		{
			return false;
		}
		return m_max_visible == 0 || rich_text::visible_length(candidate, m_syntax) <= m_max_visible;
	}

	bool text_area::replace_range(std::size_t begin, std::size_t end, std::string_view text)
	{
		begin = std::min(begin, m_value.size());
		end = std::clamp(end, begin, m_value.size());
		const std::string clean = filtered(text);
		std::string candidate = m_value;
		candidate.replace(begin, end - begin, clean);
		if (!fits(candidate))
		{
			return false;
		}
		m_value = std::move(candidate);
		m_caret = begin + clean.size();
		m_anchor = m_caret;
		edited();
		return true;
	}

	void text_area::set_value(std::string_view value)
	{
		m_value.clear();
		m_caret = 0;
		m_anchor = 0;
		insert_text(value);
		m_picker.close("set_value");
	}

	void text_area::clear()
	{
		m_value.clear();
		m_caret = 0;
		m_anchor = 0;
		m_goal_x.reset();
		m_picker.close("cleared");
		edited();
	}

	std::size_t text_area::visible_length() const
	{
		static_cast<void>(counter_text()); // refreshes the cached count with the text
		return m_visible_cached;
	}

	const std::string& text_area::counter_text() const
	{
		if (!m_counter_value || *m_counter_value != m_value)
		{
			m_counter_value = m_value;
			m_visible_cached = rich_text::visible_length(m_value, m_syntax);
			m_counter_text = m_counter_template;
			lang::inject(m_counter_text, "{0}", std::to_string(m_visible_cached));
			lang::inject(m_counter_text, "{1}", std::to_string(m_max_visible));
		}
		return m_counter_text;
	}

	void text_area::set_active(bool active)
	{
		m_active = active;
		m_dragging = false;
		if (!active)
		{
			m_picker.close("blur");
		}
		reset_blink();
	}

	bool text_area::close_picker()
	{
		if (!m_picker.is_open())
		{
			return false;
		}
		m_picker.close("escape");
		return true;
	}

	//========================================================================
	// the laid-out view
	//========================================================================

	rich_text::allowed_syntax text_area::live_syntax() const
	{
		rich_text::allowed_syntax allowed = m_syntax;
		allowed.emoji = m_emoji_face != nullptr; // no face: a shortcode stays its letters
		return allowed;
	}

	rich_text::faces text_area::faces() const
	{
		// no baked bold / italic for a field: both are synthetic styles of its face
		return rich_text::faces{*m_font, nullptr, nullptr, m_emoji_face};
	}

	int text_area::line_height() const
	{
		return std::max(1, m_font->get_line_height());
	}

	rect text_area::text_viewport() const
	{
		return rect{m_field.x + border_width, m_field.y + border_width, std::max(0, m_field.width - 2 * border_width),
		            std::max(0, m_field.height - 2 * border_width)};
	}

	int text_area::wrap_width() const
	{
		// the rail's room is always kept, so a wrap never depends on whether the text overflows
		return std::max(1, text_viewport().width - scroll_view::scrollbar_width - 2 * text_pad_x);
	}

	const std::vector<rich_text::span>& text_area::parsed() const
	{
		if (!m_parse_value || *m_parse_value != m_value || m_parse_emoji != m_emoji_face)
		{
			m_spans = rich_text::parse(m_value, {}, live_syntax());
			m_parse_value = m_value;
			m_parse_emoji = m_emoji_face;
			m_shown_caret.reset();
		}
		return m_spans;
	}

	const std::vector<std::size_t>& text_area::revealed() const
	{
		const std::vector<rich_text::span>& spans = parsed(); // a new parse drops the markers found before it
		if (!m_shown_caret || *m_shown_caret != m_caret)
		{
			m_shown = rich_text::revealed_markers(spans, m_value.size(), m_caret);
			m_shown_caret = m_caret;
		}
		return m_shown;
	}

	const text_area::layout_view& text_area::view() const
	{
		const int width = wrap_width();
		const std::vector<rich_text::span>& spans = parsed();
		const std::vector<std::size_t>& shown = revealed();
		if (m_view_value && *m_view_value == m_value && m_view_shown == shown && m_view_font == m_font &&
		    m_view_emoji == m_emoji_face && m_view_width == width)
		{
			return m_view;
		}
		m_view = layout_view{};
		const rich_text::faces face_set = faces();

		// every drawn character in raw order: the parsed ones, plus the markers the caret reveals
		struct item
		{
			std::size_t begin = 0;
			std::size_t end = 0;
			const rich_text::span* style = nullptr; // null = a revealed marker byte
			std::string_view text;
			int width = 0;
		};
		static const rich_text::span plain{};
		std::vector<item> items;
		for (const rich_text::span& part : spans)
		{
			if (part.emoji_codepoint != 0)
			{
				items.push_back(item{part.sources.front().begin, part.sources.front().end, &part, part.text});
				continue;
			}
			for (std::size_t at = 0; at < part.text.size() && at < part.sources.size(); ++at)
			{
				items.push_back(item{part.sources[at].begin, part.sources[at].end, &part,
				                     std::string_view{part.text}.substr(at, 1)});
			}
		}
		for (const std::size_t byte : shown)
		{
			items.push_back(item{byte, byte + 1, nullptr, std::string_view{m_value}.substr(byte, 1)});
		}
		std::stable_sort(items.begin(), items.end(), [](const item& a, const item& b) { return a.begin < b.begin; });
		for (item& each : items)
		{
			if (each.text != std::string_view{&line_break, 1})
			{
				each.width = rich_text::measure_span(each.style != nullptr ? *each.style : plain, each.text, face_set);
			}
		}

		// greedy word wrap: a word moves to the next row whole when it would cross the edge; one wider than a
		// row breaks by character; spaces hang at a row's end; a line break ends its row
		const auto is_break = [](const item& each) { return each.text.size() == 1 && each.text[0] == line_break; };
		const auto is_space = [](const item& each) { return each.text.size() == 1 && each.text[0] == ' '; };
		int row = 0;
		int pen = 0;
		const auto place = [&](const item& each)
		{
			m_view.units.push_back(unit{each.begin, each.end, row, pen, pen + each.width, is_break(each)});
			pen += each.width;
		};
		std::size_t at = 0;
		while (at < items.size())
		{
			if (is_break(items[at]))
			{
				place(items[at]);
				++row;
				pen = 0;
				++at;
				continue;
			}
			if (is_space(items[at]))
			{
				place(items[at]);
				++at;
				continue;
			}
			std::size_t word_end = at;
			int word_width = 0;
			while (word_end < items.size() && !is_break(items[word_end]) && !is_space(items[word_end]))
			{
				word_width += items[word_end].width;
				++word_end;
			}
			if (pen > 0 && pen + word_width > width)
			{
				++row;
				pen = 0;
			}
			for (; at < word_end; ++at)
			{
				if (pen > 0 && pen + items[at].width > width)
				{
					++row; // the word alone is wider than a row
					pen = 0;
				}
				place(items[at]);
			}
		}
		m_view.rows.resize(static_cast<std::size_t>(row) + 1);
		for (std::size_t index = 0; index < m_view.units.size(); ++index)
		{
			row_span& span_of_row = m_view.rows[static_cast<std::size_t>(m_view.units[index].row)];
			if (span_of_row.first == span_of_row.end)
			{
				span_of_row.first = index;
			}
			span_of_row.end = index + 1;
		}

		// Consecutive characters of one style on a row draw as one run up to and including a space, measured by prefix
		// (a run is at most a word, so the measuring stays linear). A run starts where the one before it on its row
		// ended, never at the wrap's per-character sum, which rounds every character up and would open a gap.
		std::size_t first = 0;
		std::optional<int> pen_row; // the row the last run was on (none yet)
		int pen_right = 0;
		while (first < items.size())
		{
			unit& lead = m_view.units[first];
			piece run;
			run.marker = items[first].style == nullptr;
			run.style = run.marker ? plain : *items[first].style;
			run.style.sources.clear();
			run.style.text.clear();
			run.row = lead.row;
			run.x = lead.row == pen_row ? pen_right : 0;
			const bool glyph = !run.marker && run.style.emoji_codepoint != 0;
			std::size_t next = first;
			int left = 0;
			do
			{
				unit& placed = m_view.units[next];
				if (!placed.line_break)
				{
					run.style.text += items[next].text;
				}
				const int right = placed.line_break ? left
				                                    : rich_text::measure_span(run.style, run.style.text, face_set);
				placed.left = run.x + left;
				placed.right = run.x + right;
				left = right;
				++next;
			} while (!glyph && next < items.size() && m_view.units[next].row == run.row &&
			         !m_view.units[next - 1].line_break && !is_space(items[next - 1]) &&
			         items[next].style == items[next - 1].style &&
			         (items[next].style == nullptr || items[next].style->emoji_codepoint == 0));
			pen_row = run.row;
			pen_right = run.x + left;
			if (!run.style.text.empty())
			{
				m_view.pieces.push_back(std::move(run));
			}
			first = next;
		}

		m_view_value = m_value;
		m_view_shown = shown;
		m_view_font = m_font;
		m_view_emoji = m_emoji_face;
		m_view_width = width;
		return m_view;
	}

	//========================================================================
	// caret geometry
	//========================================================================

	text_area::caret_spot text_area::spot_of(std::size_t index) const
	{
		const layout_view& shown = view();
		for (const unit& each : shown.units)
		{
			if (each.begin >= index)
			{
				return caret_spot{each.row, each.left};
			}
		}
		if (shown.units.empty())
		{
			return caret_spot{};
		}
		const unit& last = shown.units.back();
		return last.line_break ? caret_spot{last.row + 1, 0} : caret_spot{last.row, last.right};
	}

	std::size_t text_area::row_start(int row) const
	{
		const layout_view& shown = view();
		if (row < 0 || static_cast<std::size_t>(row) >= shown.rows.size())
		{
			return row < 0 ? 0 : m_value.size();
		}
		const row_span& span_of_row = shown.rows[static_cast<std::size_t>(row)];
		return span_of_row.first == span_of_row.end ? m_value.size() : shown.units[span_of_row.first].begin;
	}

	std::size_t text_area::row_end(int row) const
	{
		const layout_view& shown = view();
		if (row < 0 || static_cast<std::size_t>(row) >= shown.rows.size())
		{
			return row < 0 ? 0 : m_value.size();
		}
		const row_span& span_of_row = shown.rows[static_cast<std::size_t>(row)];
		if (span_of_row.first == span_of_row.end || span_of_row.end == shown.units.size())
		{
			// the last row ends with the value (an empty row only follows a closing line break)
			const unit* last = span_of_row.first == span_of_row.end ? nullptr : &shown.units[span_of_row.end - 1];
			return last != nullptr && last->line_break ? last->begin : m_value.size();
		}
		// a row the wrap ended: before its last character, so the caret stays on this row (the next row's first
		// character starts where this one's last ends)
		return shown.units[span_of_row.end - 1].begin;
	}

	std::size_t text_area::index_at(int x, int row) const
	{
		const layout_view& shown = view();
		if (row < 0)
		{
			return 0;
		}
		if (static_cast<std::size_t>(row) >= shown.rows.size())
		{
			return m_value.size();
		}
		const row_span& span_of_row = shown.rows[static_cast<std::size_t>(row)];
		for (std::size_t index = span_of_row.first; index < span_of_row.end; ++index)
		{
			const unit& each = shown.units[index];
			if (each.line_break)
			{
				break;
			}
			if (x < (each.left + each.right) / 2)
			{
				return each.begin;
			}
		}
		return row_end(row);
	}

	std::size_t text_area::index_from_point(int local_x, int local_y) const
	{
		const rect viewport = text_viewport();
		const int content_y = local_y - viewport.y - text_pad_y + m_scroll.scroll_offset();
		const int rows = static_cast<int>(view().rows.size());
		const int row = std::clamp(content_y < 0 ? -1 : content_y / line_height(), 0, std::max(0, rows - 1));
		return index_at(local_x - viewport.x - text_pad_x, row);
	}

	std::size_t text_area::step_back(std::size_t index) const
	{
		if (index == 0)
		{
			return 0;
		}
		// to the start of the drawn character before the caret; hidden markers are stepped over with it
		const std::vector<unit>& units = view().units;
		for (auto each = units.rbegin(); each != units.rend(); ++each)
		{
			if (each->end <= index)
			{
				return each->begin;
			}
		}
		return 0;
	}

	std::size_t text_area::step_forward(std::size_t index) const
	{
		for (const unit& each : view().units)
		{
			if (each.begin >= index)
			{
				return each.end;
			}
		}
		return m_value.size();
	}

	std::size_t text_area::word_stop_back(std::size_t from) const
	{
		const auto blank = [this](std::size_t at) { return m_value[at] == ' ' || m_value[at] == line_break; };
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

	std::size_t text_area::word_stop_forward(std::size_t from) const
	{
		const auto blank = [this](std::size_t at) { return m_value[at] == ' ' || m_value[at] == line_break; };
		while (from < m_value.size() && blank(from))
		{
			++from;
		}
		while (from < m_value.size() && !blank(from))
		{
			++from;
		}
		return from;
	}

	void text_area::selection_range(std::size_t& first, std::size_t& last) const
	{
		first = std::min(m_caret, m_anchor);
		last = std::max(m_caret, m_anchor);
	}

	//========================================================================
	// caret moves and the scroll
	//========================================================================

	void text_area::move_caret(std::size_t index, bool keep_selection, caret_cause cause)
	{
		m_caret = std::min(index, m_value.size());
		if (!keep_selection)
		{
			m_anchor = m_caret;
		}
		m_goal_x.reset();
		edited(cause);
	}

	void text_area::move_vertically(int rows, bool keep_selection)
	{
		const caret_spot here = spot_of(m_caret);
		const int goal = m_goal_x.value_or(here.x);
		const int target_row = here.row + rows;
		std::size_t index = 0;
		if (target_row < 0)
		{
			index = 0;
		}
		else if (static_cast<std::size_t>(target_row) >= view().rows.size())
		{
			index = m_value.size();
		}
		else
		{
			index = index_at(goal, target_row);
		}
		m_caret = index;
		if (!keep_selection)
		{
			m_anchor = m_caret;
		}
		m_goal_x = goal; // a run of Up / Down keeps aiming at the column it started from
		edited();
	}

	void text_area::sync_scroll()
	{
		const rect viewport = text_viewport();
		m_scroll.set_viewport(viewport);
		// the range is whole rows: none while every row fits, else exactly the rows past the field
		const int rows = static_cast<int>(view().rows.size());
		const int rows_shown = rows_fitting(viewport.height);
		m_scroll.set_content_height(rows > rows_shown ? (rows - rows_shown) * line_height() + viewport.height
		                                              : viewport.height);
	}

	int text_area::rows_fitting(int viewport_height) const
	{
		return std::max(1, (viewport_height - 2 * text_pad_y) / line_height());
	}

	bool text_area::row_in_view(int row_top) const
	{
		const rect viewport = text_viewport();
		return row_top + line_height() > viewport.y + text_pad_y &&
		       row_top < viewport.y + viewport.height - text_pad_y;
	}

	void text_area::ensure_caret_visible(caret_cause cause)
	{
		const int height = text_viewport().height;
		m_follow_owed = height <= 0;
		if (m_follow_owed)
		{
			return; // not placed yet (no wrap is built at a placeholder width): set_bounds follows the caret
		}
		sync_scroll();
		// the scroll stops on whole rows, so the top row always sits fully inside the padding, never under the border
		const int lh = line_height();
		const caret_spot here = spot_of(m_caret);
		const int scrolled = m_scroll.scroll_target();
		const int first_whole_row = (scrolled + lh - 1) / lh;
		const int rows_shown = rows_fitting(height);
		int wanted = scrolled;
		if (here.row < first_whole_row)
		{
			wanted = here.row * lh;
		}
		else if (here.row >= first_whole_row + rows_shown)
		{
			wanted = (here.row - rows_shown + 1) * lh;
		}
		else if (cause == caret_cause::keyboard && scrolled % lh != 0)
		{
			wanted = first_whole_row * lh; // a wheel stop between rows settles on the next whole one while typing
		}
		if (wanted != scrolled)
		{
			m_scroll.shift_scroll(wanted - scrolled);
		}
	}

	void text_area::reset_blink()
	{
		m_blink_elapsed = 0.0;
		m_caret_visible = true;
	}

	void text_area::edited(caret_cause cause)
	{
		ensure_caret_visible(cause);
		reset_blink();
		if (m_emoji_face != nullptr && m_active)
		{
			m_picker.update(*this);
		}
	}

	//========================================================================
	// editing
	//========================================================================

	void text_area::erase_selection()
	{
		std::size_t first = 0;
		std::size_t last = 0;
		selection_range(first, last);
		m_value.erase(first, last - first);
		m_caret = first;
		m_anchor = first;
	}

	void text_area::insert_text(std::string_view text)
	{
		if (has_selection())
		{
			erase_selection();
		}
		const std::string clean = filtered(text);
		std::string candidate = m_value;
		candidate.insert(m_caret, clean);
		if (fits(candidate))
		{
			m_value = std::move(candidate);
			m_caret += clean.size();
		}
		else
		{
			// past a cap: as much as still fits goes in, one character at a time (typing and a long paste alike)
			for (const char character : clean)
			{
				std::string one = m_value;
				one.insert(one.begin() + static_cast<std::ptrdiff_t>(m_caret), character);
				if (fits(one))
				{
					m_value = std::move(one);
					++m_caret;
				}
			}
		}
		m_anchor = m_caret;
		m_goal_x.reset();
		edited();
	}

	void text_area::erase_backward()
	{
		if (has_selection())
		{
			erase_selection();
		}
		else if (m_caret > 0)
		{
			// the drawn character before the caret goes (an emoji whole, a revealed marker un-formats its pair); with
			// none drawn before it, the raw byte before the caret goes
			std::size_t from = m_caret - 1;
			std::size_t to = m_caret;
			const std::vector<unit>& units = view().units;
			for (auto each = units.rbegin(); each != units.rend(); ++each)
			{
				if (each->end <= m_caret)
				{
					from = each->begin;
					to = each->end;
					break;
				}
			}
			m_value.erase(from, to - from);
			m_caret -= to - from;
			m_anchor = m_caret;
		}
		m_goal_x.reset();
		edited();
	}

	void text_area::erase_forward()
	{
		if (has_selection())
		{
			erase_selection();
		}
		else if (m_caret < m_value.size())
		{
			std::size_t from = m_caret;
			std::size_t to = m_caret + 1;
			for (const unit& each : view().units)
			{
				if (each.begin >= m_caret)
				{
					from = each.begin;
					to = each.end;
					break;
				}
			}
			m_value.erase(from, to - from);
		}
		m_goal_x.reset();
		edited();
	}

	void text_area::erase_word(bool backward)
	{
		if (!has_selection())
		{
			m_anchor = backward ? word_stop_back(m_caret) : word_stop_forward(m_caret);
		}
		erase_selection();
		m_goal_x.reset();
		edited();
	}

	void text_area::copy_selection() const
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

	//========================================================================
	// input
	//========================================================================

	bool text_area::handle_press(const event& incoming)
	{
		if (m_picker.is_open())
		{
			bool inserted = false;
			if (m_picker.press(incoming.x, incoming.y, *this, inserted))
			{
				return true;
			}
		}
		if (m_scroll.handle_event(incoming))
		{
			return true; // the rail or the thumb
		}
		if (!m_field.contains(incoming.x, incoming.y))
		{
			if (m_active)
			{
				set_active(false);
			}
			return false;
		}
		if (!m_active)
		{
			set_active(true);
		}
		const std::size_t index = index_from_point(incoming.x, incoming.y);
		move_caret(index, incoming.shift, caret_cause::pointer);
		m_dragging = true;
		return true;
	}

	void text_area::handle_ctrl_key(key_code key, bool shift)
	{
		switch (key)
		{
		case key_code::left:
			move_caret(word_stop_back(m_caret), shift);
			break;
		case key_code::right:
			move_caret(word_stop_forward(m_caret), shift);
			break;
		case key_code::home:
			move_caret(0, shift);
			break;
		case key_code::end:
			move_caret(m_value.size(), shift);
			break;
		case key_code::a:
			m_anchor = 0;
			m_caret = m_value.size();
			edited();
			break;
		case key_code::c:
			copy_selection();
			break;
		case key_code::x:
			copy_selection();
			if (has_selection())
			{
				erase_selection();
				edited();
			}
			break;
		case key_code::v:
			insert_text(clipboard::get_text());
			break;
		case key_code::backspace:
			erase_word(true);
			break;
		case key_code::del:
			erase_word(false);
			break;
		default:
			break;
		}
	}

	bool text_area::handle_key(const event& incoming)
	{
		if (m_picker.is_open())
		{
			bool inserted = false;
			if (m_picker.handle_key(incoming.key, *this, inserted))
			{
				return true;
			}
		}
		if (incoming.key == key_code::tab || incoming.key == key_code::escape)
		{
			return false; // the owner's: focus cycling and dismissal
		}
		if (incoming.ctrl)
		{
			handle_ctrl_key(incoming.key, incoming.shift);
			return true;
		}
		switch (incoming.key)
		{
		case key_code::left:
			move_caret(has_selection() && !incoming.shift ? std::min(m_caret, m_anchor) : step_back(m_caret),
			           incoming.shift);
			break;
		case key_code::right:
			move_caret(has_selection() && !incoming.shift ? std::max(m_caret, m_anchor) : step_forward(m_caret),
			           incoming.shift);
			break;
		case key_code::up:
			move_vertically(-1, incoming.shift);
			break;
		case key_code::down:
			move_vertically(1, incoming.shift);
			break;
		case key_code::home:
			move_caret(row_start(spot_of(m_caret).row), incoming.shift);
			break;
		case key_code::end:
			move_caret(row_end(spot_of(m_caret).row), incoming.shift);
			break;
		case key_code::enter:
			insert_text(std::string_view{&line_break, 1});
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
		return true; // a focused area takes every other key, so the world's hotkeys cannot fire mid-letter
	}

	bool text_area::handle_event(const event& incoming)
	{
		switch (incoming.type)
		{
		case event_type::mouse_button_down:
			if (incoming.button != mouse_button::left)
			{
				return m_field.contains(incoming.x, incoming.y);
			}
			return handle_press(incoming);
		case event_type::mouse_move:
			if (m_scroll.handle_event(incoming))
			{
				return true;
			}
			if (m_dragging)
			{
				move_caret(index_from_point(incoming.x, incoming.y), true, caret_cause::pointer);
				return true;
			}
			return false;
		case event_type::mouse_button_up:
		{
			const bool was_dragging = m_dragging;
			m_dragging = false;
			return m_scroll.handle_event(incoming) || was_dragging;
		}
		case event_type::mouse_wheel:
			if (m_picker.is_open() && m_picker.wheel(incoming.wheel, incoming.x, incoming.y, dropdown_metrics{}))
			{
				return true;
			}
			return m_field.contains(incoming.x, incoming.y) && m_scroll.handle_event(incoming);
		case event_type::text_input:
			if (!m_active)
			{
				return false;
			}
			insert_text(incoming.text);
			return true;
		case event_type::key_down:
			return m_active && handle_key(incoming);
		default:
			return false;
		}
	}

	void text_area::update(double step_seconds)
	{
		m_scroll.update(step_seconds);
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

	//========================================================================
	// drawing
	//========================================================================

	void text_area::render_selection(renderer& target, const layout_view& shown, int text_x, int text_y) const
	{
		if (!has_selection())
		{
			return;
		}
		std::size_t first = 0;
		std::size_t last = 0;
		selection_range(first, last);
		const int lh = line_height();
		for (const unit& each : shown.units)
		{
			if (each.begin < first || each.begin >= last || !row_in_view(text_y + each.row * lh))
			{
				continue;
			}
			// a selected line break shows as a sliver, so a selection across rows reads as continuous
			const int width = each.line_break ? std::max(caret_width, m_font->measure_text(" ")) : each.right - each.left;
			target.fill_rect(rect{text_x + each.left, text_y + each.row * lh, width, lh}, ui_colors::text_field_selection);
		}
	}

	void text_area::render_text(renderer& target, const layout_view& shown, int text_x, int text_y) const
	{
		const rich_text::faces face_set = faces();
		const int lh = line_height();
		color marker_ink = ui_colors::text_field_ink;
		marker_ink.a = revealed_marker_alpha;
		const rect viewport = text_viewport();
		for (const piece& run : shown.pieces)
		{
			const int y = text_y + run.row * lh;
			if (!row_in_view(y))
			{
				continue;
			}
			rich_text::draw_span(target, run.style, run.style.text, face_set, static_cast<float>(text_x + run.x),
			                     static_cast<float>(y), run.marker ? marker_ink : ui_colors::text_field_ink,
			                     rich_text::no_shadow);
		}
	}

	void text_area::render_counter(renderer& target) const
	{
		if (m_counter_face == nullptr)
		{
			return;
		}
		const std::string& text = counter_text();
		// at the cap the count turns red, so the player sees why typing stopped
		const bool full = m_max_visible != 0 && m_visible_cached >= m_max_visible;
		const int x = m_bounds.x + m_bounds.width - m_counter_face->measure_text(text);
		m_counter_face->draw_text(target, text, x, m_field.y + m_field.height + counter_gap,
		                          full ? ui_colors::dialog_bad : ui_colors::input_placeholder);
	}

	void text_area::render(renderer& target, sprite& kit, font& placeholder_face)
	{
		sync_scroll();
		target.fill_rect(m_field, ui_colors::text_field_fill);
		draw_outline(target, m_field, m_active ? ui_colors::text_field_border_active : ui_colors::text_field_border);

		const rect viewport = text_viewport();
		const int text_x = viewport.x + text_pad_x;
		const int text_y = viewport.y + text_pad_y - m_scroll.scroll_offset();
		m_scroll.begin(target);
		if (m_value.empty() && !m_placeholder.empty())
		{
			placeholder_face.draw_text(target, m_placeholder, text_x, text_y, ui_colors::input_placeholder);
		}
		const layout_view& shown = view();
		render_selection(target, shown, text_x, text_y);
		render_text(target, shown, text_x, text_y);
		if (m_active && m_caret_visible)
		{
			const caret_spot here = spot_of(m_caret);
			target.fill_rect(rect{text_x + here.x, text_y + here.row * line_height(), caret_width, line_height()},
			                 ui_colors::text_field_caret);
		}
		m_scroll.end(target, kit);
		render_counter(target);
	}

	void text_area::render_overlay(renderer& target, const dropdown_metrics& metrics)
	{
		if (m_emoji_face == nullptr || !m_active)
		{
			return;
		}
		// the list hangs from the caret's row: under it while there is room in the field, else over it
		const rect viewport = text_viewport();
		const caret_spot here = spot_of(m_caret);
		const int row_top = viewport.y + text_pad_y - m_scroll.scroll_offset() + here.row * line_height();
		const int row_bottom = row_top + line_height();
		const bool room_below = viewport.y + viewport.height - row_bottom >= picker_room_rows * metrics.row_height;
		dropdown_anchor anchor{m_field.x, m_field.width, room_below ? row_bottom : row_top,
		                       room_below ? dropdown_direction::down : dropdown_direction::up, std::nullopt};
		m_picker.render(target, emoji_picker::faces{*m_font, *m_emoji_face}, anchor, metrics);
	}

#ifdef DEF_CLAUDE_TESTING
	void text_area::agent_picker_widgets(std::vector<agent_widget>& out, std::string_view prefix) const
	{
		m_picker.agent_widgets(out, prefix, [](const rect& local) { return local; });
	}
#endif

} // namespace hb::client
