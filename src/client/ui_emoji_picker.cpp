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
		m_list.clear();
		m_labels.clear();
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
			m_list.select(0);
			m_list.scroll_to_top();
			m_labels.clear(); // the gold prefix is the query's length
		}
		const int rows = visible_rows();
		m_list.set_uniform(static_cast<int>(m_matches.size()), m_row_height);
		m_list.set_view_height(rows * m_row_height);

#ifdef DEF_CLAUDE_TESTING
		if (query_moved)
		{
			journal_record(journal_channel::chat_message, opening ? "picker_open" : "picker_filter",
			               [&](journal_fields& fields)
			{
				fields.add("query", m_query)
					.add("matches", m_matches.size())
					.add("rows", rows)
					.add("selected", m_list.selected());
			});
		}
#endif
	}

	bool emoji_picker::insert_picked(editable_text& field)
	{
		if (!m_open || m_matches.empty())
		{
			return false;
		}
		const std::span<const emoji_store::shortcode_entry> entries = emoji_store::entries();
		const std::size_t index = m_matches[static_cast<std::size_t>(m_list.selected())];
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
		case key_code::down:
			return m_list.handle_key(key);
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
		if (!m_open || !m_list.contains(pointer_x, pointer_y))
		{
			return false;
		}
		// only the rows band picks: not the panel's scroll track, nor the padding above row zero
		if (const int row = m_list.row_at(pointer_x, pointer_y); row >= 0)
		{
			m_list.select(row);
			inserted = insert_picked(field);
		}
		return true;
	}

	bool emoji_picker::wheel(int notches, int pointer_x, int pointer_y, const list_popup_metrics& metrics)
	{
		// a notch moves whole rows, so the list always rests on a row boundary
		return m_open && m_list.wheel(notches, metrics.wheel_rows * m_row_height, pointer_x, pointer_y);
	}

	const emoji_picker::row_label& emoji_picker::label_for(std::size_t entry_index, const faces& face_set)
	{
		if (&face_set.body != m_label_face || face_set.body.get_line_height() != m_label_line)
		{
			m_labels.clear(); // a chat font change re-measures
			m_label_face = &face_set.body;
			m_label_line = face_set.body.get_line_height();
		}
		if (const auto found = m_labels.find(entry_index); found != m_labels.end())
		{
			return found->second;
		}
		const emoji_store::shortcode_entry& listed = emoji_store::entries()[entry_index];
		// the matched PREFIX is gold, so the eye tracks how far the typing has narrowed the list; built as spans, so
		// no shortcode character can read as markup
		rich_text::span prefix;
		prefix.text = std::string(1, rich_text::emoji_delimiter) + listed.shortcode.substr(0, m_query.size());
		prefix.ink = rich_text::markup_colour{ui_colors::gold_title.r, ui_colors::gold_title.g, ui_colors::gold_title.b};
		rich_text::span rest;
		rest.text = listed.shortcode.substr(std::min(m_query.size(), listed.shortcode.size())) + rich_text::emoji_delimiter;
		row_label label;
		label.laid = rich_text::layout({prefix, rest}, rich_text::faces{face_set.body}, rich_text::unwrapped_width);
		label.glyph_width = face_set.emoji.measure_emoji(listed.codepoint);
		return m_labels.emplace(entry_index, std::move(label)).first->second;
	}

	void emoji_picker::render(renderer& target, const faces& face_set, const list_popup_anchor& anchor,
	                          const list_popup_metrics& metrics)
	{
		m_rows_shown = metrics.visible_rows;
		m_row_height = metrics.row_height;
		const int wanted = visible_rows();
		// an upward list clamped by its window shows fewer rows rather than spilling out of it
		const int rows = m_row_height > 0
		                     ? std::min(wanted, list_popup_fit(anchor, metrics, wanted * m_row_height, 0) / m_row_height)
		                     : 0;
		if (m_open && rows <= 0)
		{
			close("no_room"); // never an invisible list taking Enter, Tab or the arrows
		}
		if (!m_open)
		{
			m_list.unplace();
			return;
		}
		m_rows_shown = rows;
		// re-placed every frame: a window that grew or shrank changes how many rows show, and the pitch follows chat
		m_list.set_uniform(static_cast<int>(m_matches.size()), m_row_height);
		m_list.set_view_height(rows * m_row_height);
		const rect panel = list_popup_panel_rect(anchor, metrics, rows * m_row_height, 0);
		draw_list_popup_panel(target, panel, anchor.direction);
		m_track = list_popup_track(metrics, panel, rows * m_row_height);
		m_list.place(panel, rect{panel.x, m_track.y, m_track.x - panel.x, m_track.height});

		target.push_clip(panel);
		const std::span<const emoji_store::shortcode_entry> entries = emoji_store::entries();
		const int first = m_row_height > 0 ? m_list.scroll() / m_row_height : 0;
		for (int row = 0; row < rows; ++row)
		{
			const int match = first + row;
			if (match < 0 || match >= static_cast<int>(m_matches.size()))
			{
				continue;
			}
			const std::size_t index = m_matches[static_cast<std::size_t>(match)];
			if (index >= entries.size())
			{
				continue;
			}
			draw_row(target, face_set, metrics, label_for(index, face_set), entries[index].codepoint, m_list.row_y(match),
			         match == m_list.selected());
		}
		target.pop_clip();
		draw_list_popup_scrollbar(target, metrics, m_track, rows, static_cast<int>(m_matches.size()), first);
	}

	void emoji_picker::draw_row(renderer& target, const faces& face_set, const list_popup_metrics& metrics,
	                            const row_label& label, int codepoint, int row_y, bool selected) const
	{
		const rect& panel = m_list.panel();
		if (selected)
		{
			draw_list_popup_selection(target, metrics, panel, row_y, m_row_height);
		}
		const int emoji_offset = (m_row_height - face_set.emoji.get_line_height()) / 2;
		const int label_offset = (m_row_height - face_set.body.get_line_height()) / 2;
		// the glyph is centred in a fixed column; emoji are variable-width, so measured x left labels ragged
		const int column_x = panel.x + metrics.pad_left;
		const int glyph_x = column_x + (metrics.glyph_column - label.glyph_width) / 2;
		face_set.emoji.draw_emoji(target, codepoint, glyph_x, row_y + emoji_offset);
		const int label_x = column_x + metrics.glyph_column + metrics.glyph_gap;
		rich_text::draw(target, label.laid, rich_text::faces{face_set.body}, label_x, label.laid.wrap_width,
		                static_cast<float>(row_y + label_offset), rich_text::align::left, ui_colors::panel_body,
		                ui_colors::text_shadow, 1.0);
	}

#ifdef DEF_CLAUDE_TESTING
	void emoji_picker::agent_widgets(std::vector<agent_widget>& out, std::string_view prefix,
	                                 const std::function<rect(const rect&)>& to_screen) const
	{
		const rect& panel = m_list.panel();
		if (!m_open || panel.width <= 0)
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
			const int row = static_cast<int>(match);
			const rect area{panel.x, m_list.row_y(row), m_track.x - panel.x, m_row_height};
			add_widget_value(out, std::format("{}row{}", prefix, match), widget_kind::list_item,
			                 wrap_shortcode(entries[index].shortcode), to_screen(area),
			                 row == m_list.selected() ? "selected" : "");
			out.back().visible = m_list.row_in_view(row);
		}
	}
#endif

} // namespace hb::client
