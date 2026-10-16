#include "ui_command_palette.h"

#include "font.h"
#include "lang.h"
#include "ui_colors.h"

#include "shared/game/chat_command_parse.h"

#include <algorithm>
#include <cctype>
#include <format>

namespace hb::client
{
	using hb::shared::game::chat_command_def;
	using hb::shared::game::chat_command_prefix;

	//========================================================================
	// building
	//========================================================================

	bool command_palette::stale(const stamp& state, std::string_view typed) const
	{
		return !m_built || state != m_stamp || typed != m_typed;
	}

	std::string command_palette::resolve(const source& from, const std::string& key)
	{
		return from.resolve_text != nullptr && *from.resolve_text ? (*from.resolve_text)(key) : key;
	}

	std::string command_palette::syntax_of(const chat_command_def& entry, const source& from)
	{
		std::string syntax(1, chat_command_prefix);
		syntax += entry.invoker;
		for (const auto& param : entry.parameters)
		{
			syntax += param.is_optional ? " [" : " <";
			syntax += resolve(from, param.name_key);
			syntax += param.is_optional ? "]" : ">";
		}
		return syntax;
	}

	void command_palette::rebuild(const stamp& state, std::string_view typed, const source& from, const faces& face_set,
	                              const dropdown_metrics& metrics)
	{
		m_built = true;
		m_stamp = state;
		m_typed.assign(typed);
		m_rows.clear();
		m_resolved = false;
		m_values = false;
		m_optional_fresh = false;
		m_selected = 0;
		m_scroll = 0;
		m_content_height = 0;
		m_empty_query.clear();
		m_live_error.clear();
		m_ghost.clear();
		m_wheel_pixels = metrics.wheel_pixels;
		m_pad_y = metrics.pad_y;
		const chat_command_defs* held = from.commands;
		m_none_available = state.command_mode && (held == nullptr || held->empty());
		if (!state.command_mode || held == nullptr || held->empty())
		{
			m_view_height = 0;
			return;
		}
		const chat_command_word word = chat_command_input::first_word(typed);
		// HB-0570: the completion is worked out once per change of the line, never per frame
		m_ghost = chat_command_input::ghost_suffix(*held, typed, from.values);
		const chat_command_def* entry = word.has_argument_space ? chat_command_input::find(*held, word.invoker) : nullptr;
		std::vector<std::pair<row, std::string>> built; // a row and its unwrapped description
		if (entry != nullptr)
		{
			build_resolved(*entry, typed, from, built);
		}
		else
		{
			build_matches(word, from, built);
		}
		// the description wraps under the syntax in the smaller face, clear of the scrollbar
		const int wrap_width = std::max(1, state.width - metrics.pad_left - metrics.description_indent -
		                                       metrics.track_width - metrics.bar_inset * 2);
		const int syntax_height = face_set.body.get_line_height();
		bool first_pickable = true;
		for (auto& [listed, description] : built)
		{
			if (!description.empty())
			{
				// server content from the commands cache: never parsed, but a ":shortcode:" still draws its glyph
				listed.description =
					rich_text::layout(rich_text::parse(description, {}, rich_text::emoji_only_syntax),
					                  rich_text::faces{face_set.small, nullptr, nullptr, &face_set.emoji}, wrap_width);
			}
			listed.top = m_content_height;
			listed.height = metrics.row_pad_y * 2 + syntax_height + listed.description.height;
			if (!listed.header && first_pickable && (!m_resolved || listed.is_value))
			{
				m_selected = static_cast<int>(m_rows.size());
				first_pickable = false;
			}
			m_content_height += listed.height;
			m_rows.push_back(std::move(listed));
		}
		// the emoji list's height is the ceiling; a shorter list shrinks the panel to fit (render cuts it to the room)
		m_view_height = std::min(m_content_height, metrics.visible_rows * metrics.row_height);
	}

	void command_palette::build_resolved(const chat_command_def& entry, std::string_view typed, const source& from,
	                                     std::vector<std::pair<row, std::string>>& built)
	{
		// resolved: the command itself (its current argument underlined), then one row per parameter
		m_resolved = true;
		row head{syntax_of(entry, from)};
		const std::size_t current = chat_command_input::argument_index(typed, entry);
		head.pieces.push_back(syntax_piece{std::string(1, chat_command_prefix) + entry.invoker, false});
		for (std::size_t i = 0; i < entry.parameters.size(); ++i)
		{
			const auto& param = entry.parameters[i];
			head.pieces.push_back(syntax_piece{std::string(param.is_optional ? " [" : " <") +
			                                       resolve(from, param.name_key) + (param.is_optional ? "]" : ">"),
			                                   i == current});
		}
		built.emplace_back(std::move(head), resolve(from, entry.description_key));
		// HB-0570: the values the current parameter offers (choices, items, creatures) for the word typed
		std::vector<chat_value_candidate> values;
		if (const auto query = chat_command_input::value_query(typed, entry); query.has_value())
		{
			m_optional_fresh = query->empty() && entry.parameters[current].is_optional;
			const std::vector<std::string> earlier = chat_command_input::finished_arguments(typed);
			values = chat_command_input::value_candidates(entry.parameters[current], from.values, *query, entry.id,
			                                              earlier);
		}
		m_values = !values.empty();
		for (std::size_t param_index = 0; param_index < entry.parameters.size(); ++param_index)
		{
			const auto& param = entry.parameters[param_index];
			if (m_values && param_index != current)
			{
				continue; // the value list takes the room the other parameters' rows would
			}
			std::string syntax = param.is_optional ? "[" : "<";
			syntax += resolve(from, param.name_key);
			syntax += param.is_optional ? "]" : ">";
			built.emplace_back(row{std::move(syntax)}, resolve(from, param.description_key));
		}
		for (const chat_value_candidate& value : values)
		{
			row listed{value.label};
			listed.is_value = !value.placeholder; // HB-0593: a status line is shown, never picked
			listed.invoker = value.value;
			built.emplace_back(std::move(listed), std::string{});
		}
		// the shared parser, live: a bad value or surplus argument is named before Enter (a missing one is not an error
		// until the line is sent)
		std::vector<hb::shared::game::parsed_argument> parsed;
		const auto verdict = hb::shared::game::parse_chat_command(std::string(1, chat_command_prefix) + std::string(typed),
		                                                          entry, hb::shared::game::player_role_level, parsed);
		// a word still being typed that a completion could finish is not wrong yet: the error waits for the token to be
		// finished (a space, or Enter)
		const bool completing = !m_ghost.empty();
		if (!completing && from.format_notice != nullptr && *from.format_notice &&
		    (verdict.code == hb::shared::net::chat_command_notice::bad_value ||
		     verdict.code == hb::shared::net::chat_command_notice::too_many_arguments))
		{
			m_live_error = (*from.format_notice)(static_cast<std::uint16_t>(verdict.code), verdict.notice_arguments);
		}
	}

	void command_palette::build_matches(const chat_command_word& word, const source& from,
	                                    std::vector<std::pair<row, std::string>>& built)
	{
		// every command the session can use (fuzzy over the invoker AND its description). An empty query lists recents
		// first, then the categories; a query ranks by match instead of grouping.
		struct candidate
		{
			const chat_command_def* def = nullptr;
			std::string description;
			int score = 0;
		};
		std::vector<candidate> matches;
		for (const auto& def : *from.commands)
		{
			std::string description = resolve(from, def.description_key);
			const int score = chat_command_input::match_score(word.invoker, def.invoker, description);
			if (score >= 0)
			{
				matches.push_back(candidate{&def, std::move(description), score});
			}
		}
		const auto add_command = [&](const candidate& match)
		{
			row listed{syntax_of(*match.def, from)};
			listed.invoker = match.def->invoker;
			built.emplace_back(std::move(listed), match.description);
		};
		const auto add_header = [&](std::string_view lang_id)
		{
			row listed{std::string(lang::get(lang_id))};
			listed.header = true;
			built.emplace_back(std::move(listed), std::string{});
		};
		if (!word.invoker.empty())
		{
			std::stable_sort(matches.begin(), matches.end(),
			                 [](const candidate& a, const candidate& b) { return a.score > b.score; });
			for (const candidate& match : matches)
			{
				add_command(match);
			}
			if (matches.empty())
			{
				m_empty_query = word.invoker;
			}
			return;
		}
		std::vector<bool> used(matches.size(), false);
		bool recent_header = false;
		for (const std::uint16_t id : from.recent)
		{
			for (std::size_t i = 0; i < matches.size(); ++i)
			{
				if (!used[i] && matches[i].def->id == id)
				{
					if (!recent_header)
					{
						add_header(id_recent);
						recent_header = true;
					}
					add_command(matches[i]);
					used[i] = true;
				}
			}
		}
		for (std::size_t category = 0; category < category_keys.size(); ++category)
		{
			bool header_done = false;
			for (std::size_t i = 0; i < matches.size(); ++i)
			{
				if (!used[i] && static_cast<std::size_t>(matches[i].def->category) == category)
				{
					if (!header_done)
					{
						add_header(category_keys[category]);
						header_done = true;
					}
					add_command(matches[i]);
					used[i] = true;
				}
			}
		}
		for (std::size_t i = 0; i < matches.size(); ++i)
		{
			if (!used[i])
			{
				add_command(matches[i]); // a category this client does not know yet: listed, ungrouped
			}
		}
	}

	//========================================================================
	// state + input
	//========================================================================

	bool command_palette::dropdown_open() const
	{
		// a resolved panel still lists value candidates (HB-0570): the arrows move that selection too
		// a list cut to no rows by its window is not open: nothing invisible takes the arrows, Tab or Enter
		return !m_rows.empty() && (!m_resolved || m_values) && !m_clipped;
	}

	bool command_palette::word_prefixes_value(std::string_view word, std::string_view value)
	{
		return word.size() <= value.size() &&
		       std::equal(word.begin(), word.end(), value.begin(), [](char a, char b)
		                  { return std::tolower(static_cast<unsigned char>(a)) ==
		                           std::tolower(static_cast<unsigned char>(b)); });
	}

	std::size_t command_palette::word_start(std::string_view typed)
	{
		const std::size_t space = typed.rfind(' ');
		return space == std::string_view::npos ? 0 : space + 1;
	}

	std::string_view command_palette::last_word(std::string_view typed)
	{
		return typed.substr(word_start(typed));
	}

	std::string_view command_palette::ghost(std::string_view typed, bool caret_at_end) const
	{
		if (!caret_at_end)
		{
			return {};
		}
		if (m_values && m_selected >= 0 && m_selected < static_cast<int>(m_rows.size()) &&
		    m_rows[static_cast<std::size_t>(m_selected)].is_value)
		{
			// the ghost is the highlighted row's remainder, so Tab inserts what is shown; none unless it extends the word
			const std::string_view value = m_rows[static_cast<std::size_t>(m_selected)].invoker;
			const std::string_view word = last_word(typed);
			if (value.size() > word.size() && word_prefixes_value(word, value))
			{
				return value.substr(word.size());
			}
			return {};
		}
		return m_ghost;
	}

	bool command_palette::pickable(std::size_t index) const
	{
		const row& listed = m_rows[index];
		return !listed.header && (!m_resolved || listed.is_value);
	}

	void command_palette::reveal(int index)
	{
		const row& listed = m_rows[static_cast<std::size_t>(index)];
		if (listed.top < m_scroll)
		{
			m_scroll = listed.top;
		}
		else if (listed.top + listed.height > m_scroll + m_view_height)
		{
			m_scroll = listed.top + listed.height - m_view_height;
		}
		m_scroll = std::clamp(m_scroll, 0, std::max(0, m_content_height - m_view_height));
	}

	bool command_palette::handle_key(key_code key, std::string_view typed, std::optional<std::string>& picked)
	{
		picked.reset();
		if (!dropdown_open())
		{
			return false;
		}
		const int last = static_cast<int>(m_rows.size()) - 1;
		// a category header is never the pick: the arrows step over it
		const auto step = [&](int direction)
		{
			int next = m_selected + direction;
			while (next >= 0 && next <= last && !pickable(static_cast<std::size_t>(next)))
			{
				next += direction;
			}
			if (next >= 0 && next <= last)
			{
				m_selected = next;
			}
			reveal(m_selected);
		};
		switch (key)
		{
		case key_code::up:
			step(-1);
			return true;
		case key_code::down:
			step(1);
			return true;
		case key_code::tab:
		case key_code::enter:
		{
			// Enter on a listed match inserts it, never sends (HB-0494); a resolved panel lets Enter send, except while it
			// lists values for a word that is not yet one of them (HB-0570)
			if (!pickable(static_cast<std::size_t>(m_selected)))
			{
				return false; // HB-0593: only status rows listed - nothing to insert, so Enter sends the line
			}
			if (key == key_code::enter && m_optional_fresh)
			{
				return false; // HB-0593: no word typed for an optional parameter: Enter sends, Tab still inserts
			}
			const row& pick = m_rows[static_cast<std::size_t>(m_selected)];
			if (pick.is_value && key == key_code::enter)
			{
				const std::string_view word = last_word(typed);
				if (word.size() == pick.invoker.size() && word_prefixes_value(word, pick.invoker))
				{
					return false; // the value is already typed in full: Enter sends
				}
			}
			picked = picked_line(m_selected, typed);
			return true;
		}
		default:
			return false;
		}
	}

	std::string command_palette::picked_line(int index, std::string_view typed) const
	{
		const row& pick = m_rows[static_cast<std::size_t>(index)];
		if (pick.is_value)
		{
			// HB-0570: the typed word under the caret replaced by the value, plus a space
			return std::string(typed.substr(0, word_start(typed))) + pick.invoker + " ";
		}
		// only the command word: the space resolves it, so the panel turns to its parameters and stays up
		return pick.invoker + " ";
	}

	int command_palette::row_at(int pointer_x, int pointer_y) const
	{
		if ((m_resolved && !m_values) || m_panel.width <= 0 || !m_panel.contains(pointer_x, pointer_y))
		{
			return -1;
		}
		const int along = pointer_y - (m_panel.y + m_pad_y) + m_scroll;
		for (std::size_t index = 0; index < m_rows.size(); ++index)
		{
			const row& listed = m_rows[index];
			if (along >= listed.top && along < listed.top + listed.height)
			{
				return pickable(index) ? static_cast<int>(index) : -1;
			}
		}
		return -1;
	}

	void command_palette::hover(int index)
	{
		if (index >= 0 && index < static_cast<int>(m_rows.size()))
		{
			m_selected = index;
		}
	}

	bool command_palette::wheel(int notches, int pointer_x, int pointer_y)
	{
		if (m_panel.width <= 0 || !m_panel.contains(pointer_x, pointer_y))
		{
			return false;
		}
		const int last = std::max(0, m_content_height - m_view_height);
		m_scroll = std::clamp(m_scroll - notches * m_wheel_pixels, 0, last);
		return true;
	}

	//========================================================================
	// drawing
	//========================================================================

	void command_palette::hide()
	{
		m_panel = rect{};
		m_strip = rect{};
		m_clipped = false; // a hidden palette was not cut short; the next render decides afresh
	}

	void command_palette::draw_ghost(renderer& target, font& body, std::string_view ghost_text, int x, int y)
	{
		if (ghost_text.empty())
		{
			return;
		}
		const color ink{ui_colors::chat_say.r, ui_colors::chat_say.g, ui_colors::chat_say.b, ghost_alpha};
		body.draw_text_shadowed(target, ghost_text, x, y, ink, ui_colors::text_shadow);
	}

	void command_palette::wrap_strip(const faces& face_set, std::string_view text, int width)
	{
		const int line = face_set.body.get_line_height();
		if (text == m_strip_text && width == m_strip_width && &face_set.body == m_strip_face && line == m_strip_line)
		{
			return; // wrapped already: a new line, width or face wraps it again
		}
		m_strip_text = std::string(text);
		m_strip_width = width;
		m_strip_face = &face_set.body;
		m_strip_line = line;
		// the strip quotes what was typed, so it is plain text, never markup
		m_strip_laid = rich_text::layout(rich_text::parse(m_strip_text, {}, rich_text::no_syntax),
		                                 rich_text::faces{face_set.body}, width);
	}

	void command_palette::render(renderer& target, const faces& face_set, const dropdown_anchor& anchor,
	                             const dropdown_metrics& metrics, std::string_view strip_text, bool strip_pending)
	{
		// the strip sits against the input; the list hangs past it
		m_strip = rect{};
		int strip_height = 0;
		if (!strip_text.empty())
		{
			const int text_width = std::max(1, anchor.width - 2 * metrics.pad_left);
			wrap_strip(face_set, strip_text, text_width);
			// cut to the room past the input and clipped there, but never below its first line: a refusal always shows
			const int first_line = std::min(m_strip_laid.height, face_set.body.get_line_height());
			const int shown = std::max(dropdown_fit(anchor, metrics, m_strip_laid.height, 0), first_line);
			m_strip = dropdown_panel_rect(anchor, metrics, shown, 0);
			draw_dropdown_panel(target, m_strip, anchor.direction);
			const color ink = strip_pending ? ui_colors::gold_label : ui_colors::requirement_unmet;
			target.push_clip(rect{m_strip.x, m_strip.y + metrics.pad_y, m_strip.width, shown});
			rich_text::draw(target, m_strip_laid, rich_text::faces{face_set.body}, m_strip.x + metrics.pad_left,
			                text_width, static_cast<float>(m_strip.y + metrics.pad_y), rich_text::align::left, ink,
			                ui_colors::text_shadow, 1.0);
			target.pop_clip();
			strip_height = m_strip.height;
		}
		m_panel = rect{};
		m_clipped = false;
		if (m_rows.empty())
		{
			draw_empty(target, face_set, anchor, metrics, strip_height);
			return;
		}
		const int ceiling = std::min(m_content_height, metrics.visible_rows * metrics.row_height);
		m_view_height = dropdown_fit(anchor, metrics, ceiling, strip_height);
		m_scroll = std::clamp(m_scroll, 0, std::max(0, m_content_height - m_view_height));
		if (m_view_height <= 0)
		{
			m_clipped = true; // no room left past the strip: shown nowhere, so it takes no keys either
			return;
		}
		m_panel = dropdown_panel_rect(anchor, metrics, m_view_height, strip_height);
		draw_dropdown_panel(target, m_panel, anchor.direction);
		const rect track = dropdown_track(metrics, m_panel, m_view_height);
		const rect content{m_panel.x, m_panel.y + metrics.pad_y, m_panel.width, m_view_height};
		const int syntax_x = m_panel.x + metrics.pad_left;
		target.push_clip(content);
		for (std::size_t index = 0; index < m_rows.size(); ++index)
		{
			const int row_y = content.y + m_rows[index].top - m_scroll;
			if (row_y + m_rows[index].height <= content.y || row_y >= content.y + content.height)
			{
				continue; // scrolled out of the view
			}
			draw_row(target, face_set, metrics, index, row_y, syntax_x);
		}
		target.pop_clip();
		draw_dropdown_scrollbar(target, metrics, track, m_view_height, m_content_height, m_scroll);
	}

	void command_palette::draw_empty(renderer& target, const faces& face_set, const dropdown_anchor& anchor,
	                                 const dropdown_metrics& metrics, int strip_height)
	{
		const int line = face_set.body.get_line_height();
		if (!dropdown_fits(anchor, metrics, line, strip_height))
		{
			return; // no room for the notice past the strip
		}
		if (m_none_available)
		{
			// a session with no commands at all: say so rather than show nothing (Backspace / Esc behave as usual)
			const rect empty = dropdown_panel_rect(anchor, metrics, line, strip_height);
			draw_dropdown_panel(target, empty, anchor.direction);
			face_set.body.draw_text_shadowed(target, lang::get(id_none_available), empty.x + metrics.pad_left,
			                                 empty.y + metrics.pad_y, ui_colors::panel_body, ui_colors::text_shadow);
			return;
		}
		if (m_empty_query.empty())
		{
			return;
		}
		// "No commands match" and what was searched for
		const rect empty = dropdown_panel_rect(anchor, metrics, line, strip_height);
		draw_dropdown_panel(target, empty, anchor.direction);
		const std::string_view label = lang::get(id_none_match);
		const int text_x = empty.x + metrics.pad_left;
		const int text_y = empty.y + metrics.pad_y;
		face_set.body.draw_text_shadowed(target, label, text_x, text_y, ui_colors::panel_body, ui_colors::text_shadow);
		face_set.body.draw_text_shadowed(target, m_empty_query, text_x + face_set.body.measure_text(label) + metrics.pad_left,
		                                 text_y, ui_colors::gold_title, ui_colors::text_shadow);
	}

	void command_palette::draw_row(renderer& target, const faces& face_set, const dropdown_metrics& metrics,
	                               std::size_t index, int row_y, int syntax_x) const
	{
		const row& listed = m_rows[index];
		const int text_y = row_y + metrics.row_pad_y;
		if (listed.header)
		{
			// a category header: gold, in the smaller face, never highlighted
			face_set.small.draw_text_shadowed(target, listed.syntax, syntax_x, text_y, ui_colors::gold_label,
			                                  ui_colors::text_shadow);
			return;
		}
		// a match list highlights the pick; a resolved list, the command over its parameters
		const bool highlighted = m_values ? static_cast<int>(index) == m_selected
		                         : m_resolved ? index == 0
		                                      : static_cast<int>(index) == m_selected;
		if (highlighted)
		{
			draw_dropdown_selection(target, metrics, m_panel, row_y, listed.height);
		}
		const color syntax_ink = highlighted ? ui_colors::gold_title : ui_colors::panel_body;
		const int body_line = face_set.body.get_line_height();
		if (listed.pieces.empty())
		{
			face_set.body.draw_text_shadowed(target, listed.syntax, syntax_x, text_y, syntax_ink, ui_colors::text_shadow);
			if (listed.is_value && listed.invoker != listed.syntax)
			{
				// the inserted internal name, beside the localized one
				face_set.small.draw_text_shadowed(target, listed.invoker,
				                                  syntax_x + face_set.body.measure_text(listed.syntax) +
				                                      metrics.description_indent,
				                                  text_y, ui_colors::chat_notice, ui_colors::text_shadow);
			}
		}
		else
		{
			// the resolved command's syntax: the argument under the caret is underlined
			int piece_x = syntax_x;
			for (const syntax_piece& piece : listed.pieces)
			{
				face_set.body.draw_text_shadowed(target, piece.text, piece_x, text_y, syntax_ink, ui_colors::text_shadow);
				const int piece_w = face_set.body.measure_text(piece.text);
				if (piece.current)
				{
					// the leading space of " <name>" is not underlined
					const int lead = piece.text.starts_with(' ') ? face_set.body.measure_text(" ") : 0;
					target.fill_rect(rect{piece_x + lead, text_y + body_line - underline_px, piece_w - lead, underline_px},
					                 ui_colors::gold_title);
				}
				piece_x += piece_w;
			}
		}
		rich_text::draw(target, listed.description, rich_text::faces{face_set.small, nullptr, nullptr, &face_set.emoji},
		                syntax_x + metrics.description_indent, listed.description.wrap_width,
		                static_cast<float>(text_y + body_line), rich_text::align::left, ui_colors::chat_notice,
		                ui_colors::text_shadow, 1.0);
	}

#ifdef DEF_CLAUDE_TESTING
	void command_palette::agent_widgets(std::vector<agent_widget>& out, std::string_view prefix,
	                                    const std::function<rect(const rect&)>& to_screen, std::string_view strip_text,
	                                    std::string_view ghost_text, const rect& ghost_area, bool pending) const
	{
		add_widget_value(out, std::format("{}hint", prefix), widget_kind::button, {}, to_screen(m_strip),
		                 std::string(strip_text), false);
		add_widget_value(out, std::format("{}ghost", prefix), widget_kind::button, {}, to_screen(ghost_area),
		                 std::string(ghost_text), false);
		if (m_none_available)
		{
			add_widget(out, std::format("{}empty", prefix), widget_kind::button, lang::get(id_none_available),
			           to_screen(m_panel), false);
		}
		else if (!m_empty_query.empty())
		{
			add_widget_value(out, std::format("{}empty", prefix), widget_kind::button, lang::get(id_none_match),
			                 to_screen(m_panel), m_empty_query, false);
		}
		for (std::size_t index = 0; index < m_rows.size(); ++index)
		{
			const row& listed = m_rows[index];
			const rect area{m_panel.x, m_panel.y + m_pad_y + listed.top - m_scroll, m_panel.width, listed.height};
			const bool in_view = area.y + area.height > m_panel.y + m_pad_y && area.y < m_panel.y + m_pad_y + m_view_height;
			add_widget_value(out, std::format("{}{}{}", prefix, listed.header ? "header" : "row", index),
			                 widget_kind::list_item, listed.syntax, to_screen(area),
			                 (!m_resolved || m_values) && static_cast<int>(index) == m_selected ? "selected" : "",
			                 pickable(index) && !pending);
			out.back().visible = in_view;
		}
	}
#endif

} // namespace hb::client
