#include "ui_emoji_picker.h"

#include "emoji_store.h"
#include "font.h"
#include "rich_text.h"
#include "ui_editable_text.h"
#include "ui_colors.h"

#include "shared/util/log.h"

#ifdef DEF_CLAUDE_TESTING
#include "agent_journal.h"
#endif

#include <algorithm>
#include <format>
#include <span>
#include <utility>

namespace hb::client
{

	int emoji_picker::visible_rows() const
	{
		return std::min(static_cast<int>(m_matches.size()), m_rows_shown);
	}

	void emoji_picker::close(std::string_view reason)
	{
		if (!m_open)
		{
			return;
		}
		m_open = false;
		m_matches.clear();
		m_query.clear();
		m_selected = 0;
		m_scroll = 0;
		m_panel = rect{};
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::chat_message, "picker_close", [&](journal_fields& fields)
		{
			fields.add("reason", reason);
		});
#else
		static_cast<void>(reason);
#endif
	}

	std::size_t emoji_picker::find_anchor(const std::string& value, std::size_t caret)
	{
		// only shortcode characters may lie between the ':' and the caret, so an earlier colon cannot claim it
		for (std::size_t back = caret; back > 0; --back)
		{
			const char character = value[back - 1];
			if (character == rich_text::emoji_delimiter)
			{
				return back - 1;
			}
			if (!rich_text::is_shortcode_char(character))
			{
				break;
			}
		}
		return std::string::npos;
	}

	bool emoji_picker::closes_shortcode_run(const std::string& value, std::size_t anchor)
	{
		if (anchor == 0)
		{
			return false;
		}
		std::size_t scan = anchor;
		while (scan > 0 && rich_text::is_shortcode_char(value[scan - 1]))
		{
			--scan;
		}
		return scan < anchor && scan > 0 && value[scan - 1] == rich_text::emoji_delimiter;
	}

	std::vector<std::size_t> emoji_picker::match_shortcodes(const std::string& query)
	{
		const std::span<const emoji_store::shortcode_entry> entries = emoji_store::entries();
		std::vector<std::size_t> matches;
		for (std::size_t index = 0; index < entries.size(); ++index)
		{
			if (entries[index].shortcode.compare(0, query.size(), query) == 0)
			{
				matches.push_back(index);
			}
		}
		return matches;
	}

	std::string emoji_picker::wrap_shortcode(std::string_view shortcode)
	{
		std::string token;
		token.reserve(shortcode.size() + shortcode_delimiter_count);
		token += rich_text::emoji_delimiter;
		token += shortcode;
		token += rich_text::emoji_delimiter;
		return token;
	}

	void emoji_picker::update(const editable_text& field)
	{
		const std::string& value = field.get_value();
		const std::size_t caret = field.get_caret();

		// the closing colon just landed: the token is one glyph now, and its colon opens nothing
		if (rich_text::emoji_ends_at(value, caret))
		{
			close("converted");
			return;
		}
		const std::size_t anchor = find_anchor(value, caret);
		if (anchor == std::string::npos)
		{
			close("no_colon");
			return;
		}

		const std::string query = value.substr(anchor + 1, caret - anchor - 1);
		// the colon closing an UNAUTHORED ":word:" must not leave the list up for Enter to insert from
		if (query.empty() && closes_shortcode_run(value, anchor))
		{
			close("closing_colon");
			return;
		}
		std::vector<std::size_t> matches = match_shortcodes(query);
		if (matches.empty())
		{
			close("no_match"); // nothing matches: the colon is simply ordinary text
			return;
		}
		show(anchor, query, std::move(matches));
	}

	void emoji_picker::show(std::size_t anchor, const std::string& query, std::vector<std::size_t>&& matches)
	{
		const bool opening = !m_open;
		const bool query_moved = opening || query != m_query;
		m_open = true;
		m_anchor = anchor;
		m_query = query;
		m_matches = std::move(matches);
		if (query_moved)
		{
			// every keystroke re-filters, so the top match is what Tab/Enter would take
			m_selected = 0;
			m_scroll = 0;
		}
		m_selected = std::clamp(m_selected, 0, static_cast<int>(m_matches.size()) - 1);
		const int rows = visible_rows();
		m_scroll = std::clamp(m_scroll, 0, std::max(0, static_cast<int>(m_matches.size()) - rows));

#ifdef DEF_CLAUDE_TESTING
		if (query_moved)
		{
			journal_record(journal_channel::chat_message, opening ? "picker_open" : "picker_filter",
			               [&](journal_fields& fields)
			{
				fields.add("query", m_query)
					.add("matches", m_matches.size())
					.add("rows", rows)
					.add("selected", m_selected);
			});
		}
#endif
	}

	void emoji_picker::move_selection(int delta)
	{
		if (m_matches.empty())
		{
			return;
		}
		const int last = static_cast<int>(m_matches.size()) - 1;
		m_selected = std::clamp(m_selected + delta, 0, last);
		const int rows = visible_rows();
		if (m_selected < m_scroll)
		{
			m_scroll = m_selected;
		}
		else if (m_selected >= m_scroll + rows)
		{
			m_scroll = m_selected - rows + 1;
		}
	}

	bool emoji_picker::insert_picked(editable_text& field)
	{
		if (!m_open || m_matches.empty())
		{
			return false;
		}
		const std::span<const emoji_store::shortcode_entry> entries = emoji_store::entries();
		const std::size_t index = m_matches[static_cast<std::size_t>(m_selected)];
		if (index >= entries.size())
		{
			close("stale_set");
			return false;
		}
		const emoji_store::shortcode_entry& picked = entries[index];
		// the SHORTCODE goes in, not the glyph: it is what the field stores, the byte cap counts and the wire
		// carries. replace_range refuses when that would break the field's byte budget.
		const bool accepted = field.replace_range(m_anchor, field.get_caret(), wrap_shortcode(picked.shortcode));
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::chat_message, "picker_insert", [&](journal_fields& fields)
		{
			fields.add("shortcode", picked.shortcode).add("codepoint", picked.codepoint).add("accepted", accepted);
		});
#endif
		if (!accepted)
		{
			hb::log::debug("chat: ':{}:' would not fit the line", picked.shortcode);
		}
		close("inserted");
		return accepted;
	}

	bool emoji_picker::handle_key(key_code key, editable_text& field, bool& inserted)
	{
		inserted = false;
		if (!m_open)
		{
			return false;
		}
		switch (key)
		{
		case key_code::escape:
			close("escape");
			return true;
		case key_code::up:
			move_selection(-1);
			return true;
		case key_code::down:
			move_selection(1);
			return true;
		case key_code::tab:
		case key_code::enter:
			inserted = insert_picked(field);
			return true;
		default:
			return false;
		}
	}

	bool emoji_picker::press(int pointer_x, int pointer_y, editable_text& field, bool& inserted)
	{
		inserted = false;
		if (!m_open || m_panel.width <= 0 || !m_panel.contains(pointer_x, pointer_y))
		{
			return false;
		}
		// only the rows band picks: not the panel's scroll track, nor the padding above row zero
		const int offset = pointer_y - m_track.y;
		const int row = m_row_height > 0 ? m_scroll + offset / m_row_height : -1;
		if (offset >= 0 && offset < m_track.height && pointer_x < m_track.x && row >= 0 &&
		    row < static_cast<int>(m_matches.size()))
		{
			m_selected = row;
			inserted = insert_picked(field);
		}
		return true;
	}

	bool emoji_picker::wheel(int notches, int pointer_x, int pointer_y, const dropdown_metrics& metrics)
	{
		if (!m_open || m_panel.width <= 0 || !m_panel.contains(pointer_x, pointer_y))
		{
			return false;
		}
		const int last_row = std::max(0, static_cast<int>(m_matches.size()) - visible_rows());
		m_scroll = std::clamp(m_scroll - notches * metrics.wheel_rows, 0, last_row);
		return true;
	}

	void emoji_picker::render(renderer& target, const faces& face_set, const dropdown_anchor& anchor,
	                          const dropdown_metrics& metrics)
	{
		m_rows_shown = metrics.visible_rows;
		m_row_height = metrics.row_height;
		const int wanted = visible_rows();
		// an upward list clamped by its window shows fewer rows rather than spilling out of it
		const int rows = m_row_height > 0
		                     ? std::min(wanted, dropdown_fit(anchor, metrics, wanted * m_row_height, 0) / m_row_height)
		                     : 0;
		if (m_open && rows <= 0)
		{
			close("no_room"); // never an invisible list taking Enter, Tab or the arrows
		}
		if (!m_open)
		{
			m_panel = rect{};
			return;
		}
		m_rows_shown = rows;
		// clamped every frame: a window that grew or shrank changes how many rows show
		m_scroll = std::clamp(m_scroll, 0, std::max(0, static_cast<int>(m_matches.size()) - rows));
		m_panel = dropdown_panel_rect(anchor, metrics, rows * m_row_height, 0);
		draw_dropdown_panel(target, m_panel, anchor.direction);
		m_track = dropdown_track(metrics, m_panel, rows * m_row_height);

		target.push_clip(m_panel);
		const std::span<const emoji_store::shortcode_entry> entries = emoji_store::entries();
		for (int row = 0; row < rows; ++row)
		{
			const int match = m_scroll + row;
			if (match < 0 || match >= static_cast<int>(m_matches.size()))
			{
				continue;
			}
			const std::size_t index = m_matches[static_cast<std::size_t>(match)];
			if (index >= entries.size())
			{
				continue;
			}
			const emoji_store::shortcode_entry& listed = entries[index];
			draw_row(target, face_set, metrics, listed.shortcode, listed.codepoint, m_track.y + row * m_row_height,
			         match == m_selected);
		}
		target.pop_clip();
		draw_dropdown_scrollbar(target, metrics, m_track, rows, static_cast<int>(m_matches.size()), m_scroll);
	}

	void emoji_picker::draw_row(renderer& target, const faces& face_set, const dropdown_metrics& metrics,
	                            const std::string& shortcode, int codepoint, int row_y, bool selected) const
	{
		if (selected)
		{
			draw_dropdown_selection(target, metrics, m_panel, row_y, m_row_height);
		}
		const int emoji_offset = (m_row_height - face_set.emoji.get_line_height()) / 2;
		const int label_offset = (m_row_height - face_set.body.get_line_height()) / 2;
		// the glyph is centred in a fixed column; emoji are variable-width, so measured x left labels ragged
		const int column_x = m_panel.x + metrics.pad_left;
		const int glyph_x = column_x + (metrics.glyph_column - face_set.emoji.measure_emoji(codepoint)) / 2;
		face_set.emoji.draw_emoji(target, codepoint, glyph_x, row_y + emoji_offset);
		// the matched PREFIX is gold, so the eye tracks how far the typing has narrowed the list
		const std::string prefix = std::string(1, rich_text::emoji_delimiter) + shortcode.substr(0, m_query.size());
		const std::string rest = shortcode.substr(m_query.size()) + rich_text::emoji_delimiter;
		const int label_x = column_x + metrics.glyph_column + metrics.glyph_gap;
		face_set.body.draw_text_shadowed(target, prefix, label_x, row_y + label_offset, ui_colors::gold_title,
		                                 ui_colors::text_shadow);
		face_set.body.draw_text_shadowed(target, rest, label_x + face_set.body.measure_text(prefix), row_y + label_offset,
		                                 ui_colors::panel_body, ui_colors::text_shadow);
	}

#ifdef DEF_CLAUDE_TESTING
	void emoji_picker::agent_widgets(std::vector<agent_widget>& out, std::string_view prefix,
	                                 const std::function<rect(const rect&)>& to_screen) const
	{
		if (!m_open || m_panel.width <= 0)
		{
			return;
		}
		const std::span<const emoji_store::shortcode_entry> entries = emoji_store::entries();
		for (std::size_t match = 0; match < m_matches.size(); ++match)
		{
			const std::size_t index = m_matches[match];
			if (index >= entries.size())
			{
				continue;
			}
			const int row = static_cast<int>(match) - m_scroll;
			const rect area{m_panel.x, m_track.y + row * m_row_height, m_track.x - m_panel.x, m_row_height};
			add_widget_value(out, std::format("{}row{}", prefix, match), widget_kind::list_item,
			                 wrap_shortcode(entries[index].shortcode), to_screen(area),
			                 static_cast<int>(match) == m_selected ? "selected" : "");
			out.back().visible = row >= 0 && row < visible_rows();
		}
	}
#endif

} // namespace hb::client
