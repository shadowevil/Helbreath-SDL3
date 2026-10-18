#include "ui_emoji_picker.h"

#include "client_logistics.h"
#include "emoji_store.h"
#include "font.h"
#include "lang.h"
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

	int emoji_picker::wanted_height() const
	{
		return std::min(m_list.content_height(), m_rows_shown * m_row_height);
	}

	void emoji_picker::set_rows()
	{
		if (m_rows_revision == m_matches_revision && m_rows_row_height == m_row_height &&
		    m_rows_divider_height == m_divider_height)
		{
			return; // same matches at the same pitch: the rows stand
		}
		m_rows_revision = m_matches_revision;
		m_rows_row_height = m_row_height;
		m_rows_divider_height = m_divider_height;
		// uniform rows, or spans when a divider sits among them (the divider is unpickable, so the keys skip it)
		const auto divider = std::find(m_matches.begin(), m_matches.end(), divider_row);
		if (divider == m_matches.end())
		{
			m_list.set_uniform(static_cast<int>(m_matches.size()), m_row_height);
			return;
		}
		std::vector<list_popup_rows::span> spans;
		spans.reserve(m_matches.size());
		int top = 0;
		for (const std::size_t index : m_matches)
		{
			const bool is_divider = index == divider_row;
			const int height = is_divider ? m_divider_height : m_row_height;
			spans.push_back(list_popup_rows::span{top, height, !is_divider});
			top += height;
		}
		m_list.set_spans(std::move(spans));
	}

	void emoji_picker::close(std::string_view reason)
	{
		if (!m_open)
		{
			m_notice_query.clear(); // a no-match notice goes with whatever closed the list
			return;
		}
		m_open = false;
		m_notice_query.clear();
		m_matches.clear();
		++m_matches_revision;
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

	std::vector<std::size_t> emoji_picker::pinned_then_rest()
	{
		const std::vector<std::string> pins = client_logistics::pinned_emoji(pinned_top_count);
		std::vector<std::size_t> rows = match_shortcodes({});
		if (pins.empty())
		{
			return rows; // no usage yet: nothing pinned, the list as it always was
		}
		const std::span<const emoji_store::shortcode_entry> entries = emoji_store::entries();
		std::vector<std::size_t> pinned;
		for (const std::string& shortcode : pins)
		{
			const auto found = std::find_if(rows.begin(), rows.end(),
			                                [&](std::size_t index) { return entries[index].shortcode == shortcode; });
			if (found != rows.end())
			{
				pinned.push_back(*found);
				rows.erase(found); // a pinned row is not repeated below the divider
			}
		}
		if (pinned.empty())
		{
			return rows;
		}
		pinned.push_back(divider_row);
		pinned.insert(pinned.end(), rows.begin(), rows.end());
		return pinned;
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
		std::vector<std::size_t> matches = query.empty() ? pinned_then_rest() : match_shortcodes(query);
		if (matches.empty())
		{
			// nothing matches: no list takes the keys (the colon is ordinary text), but the notice says so
			close("no_match");
			if (query != m_notice_query)
			{
				m_notice_query = query;
				m_notice_stamp.reset(); // laid out at the next render's face
			}
			return;
		}
		m_notice_query.clear();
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
		++m_matches_revision;
		if (query_moved)
		{
			// every keystroke re-filters, so the top match is what Tab/Enter would take
			m_list.select(0);
			m_list.scroll_to_top();
			m_labels.clear(); // the gold prefix is the query's length
		}
		set_rows();
		m_list.set_view_height(wanted_height());

#ifdef DEF_CLAUDE_TESTING
		if (query_moved)
		{
			journal_record(journal_channel::chat_message, opening ? "picker_open" : "picker_filter",
			               [&](journal_fields& fields)
			{
				fields.add("query", m_query)
					.add("matches", m_matches.size())
					.add("height", wanted_height())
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
		if (index == divider_row || index >= entries.size())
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
		else
		{
			client_logistics::emoji_picked(picked.shortcode, m_chat_line); // counts toward the bare ':' pins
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
		m_divider_height = metrics.divider_height;
		if (!m_open && !m_notice_query.empty())
		{
			// "No emoji match <query>", laid out once per query and face
			if (!m_notice_stamp.current(face_set.body))
			{
				m_notice_laid = layout_list_popup_notice(lang::get(id_none_match), m_notice_query, face_set.body, metrics);
				m_notice_stamp.take(face_set.body);
			}
			m_list.unplace();
			draw_list_popup_notice(target, m_notice_laid, face_set.body, anchor, metrics, 0);
			return;
		}
		if (!m_open)
		{
			m_list.unplace();
			return;
		}
		// checked every frame (the pitch follows chat), rebuilt only when the matches or the pitch moved
		set_rows();
		// an upward list clamped by its window shows less rather than spilling out of it
		const int view_height = list_popup_fit(anchor, metrics, wanted_height(), 0);
		if (view_height < m_row_height || m_row_height <= 0)
		{
			close("no_room"); // never an invisible list taking Enter, Tab or the arrows
			m_list.unplace();
			return;
		}
		m_list.set_view_height(view_height);
		const rect panel = list_popup_panel_rect(anchor, metrics, view_height, 0);
		draw_list_popup_panel(target, panel, anchor.direction);
		m_track = list_popup_track(metrics, panel, view_height);
		m_list.place(panel, rect{panel.x, m_track.y, m_track.x - panel.x, m_track.height});

		target.push_clip(panel);
		const std::span<const emoji_store::shortcode_entry> entries = emoji_store::entries();
		for (std::size_t match = static_cast<std::size_t>(m_list.first_row_in_view()); match < m_matches.size(); ++match)
		{
			const int row = static_cast<int>(match);
			if (!m_list.row_in_view(row))
			{
				break; // rows run top-down: past the view, nothing further shows
			}
			const std::size_t index = m_matches[match];
			if (index == divider_row)
			{
				draw_list_popup_divider(target, metrics, panel, m_list.row_y(row));
				continue;
			}
			if (index >= entries.size())
			{
				continue;
			}
			draw_row(target, face_set, metrics, label_for(index, face_set), entries[index].codepoint, m_list.row_y(row),
			         row == m_list.selected());
		}
		target.pop_clip();
		draw_list_popup_scrollbar(target, metrics, m_track, view_height, m_list.content_height(), m_list.scroll());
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
			return; // the no-match notice is not a control: nothing to click
		}
		const std::span<const emoji_store::shortcode_entry> entries = emoji_store::entries();
		for (std::size_t match = 0; match < m_matches.size(); ++match)
		{
			const std::size_t index = m_matches[match];
			if (index == divider_row || index >= entries.size())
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
