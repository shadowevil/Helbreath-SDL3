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

	std::string command_palette::parameter_label(const hb::shared::game::chat_command_parameter_def& param, const source& from)
	{
		// HB-0734: a boolean is only ever set by a flag, so it reads as the flag that sets it; a name text that already
		// is flag text ("--on|--off") is shown as authored
		std::string name = resolve(from, param.name_key);
		if (param.value_kind == hb::shared::game::chat_value_kind::boolean && !name.starts_with(hb::shared::game::chat_flag_prefix))
		{
			name = std::string(hb::shared::game::chat_flag_prefix) + hb::shared::game::chat_parameter_flag_name(param);
		}
		else if (param.flag_only && param.value_kind != hb::shared::game::chat_value_kind::boolean)
		{
			// HB-0840: reachable only as its flag, so it reads as the flag and then its value, which a value_optional
			// flag may leave out: "--store [store]", "--affix <affix>"
			const std::string value = param.value_optional ? "[" + name + "]" : "<" + name + ">";
			name = std::string(hb::shared::game::chat_flag_prefix) + hb::shared::game::chat_parameter_flag_name(param) +
			       " " + value;
		}
		std::string label = param.is_optional ? "[" : "<";
		label += name;
		label += param.is_optional ? "]" : ">";
		return label;
	}

	std::string command_palette::syntax_of(const chat_command_def& entry, const source& from)
	{
		std::string syntax(1, chat_command_prefix);
		syntax += entry.invoker;
		for (const auto& param : entry.parameters)
		{
			syntax += ' ';
			syntax += parameter_label(param, from);
		}
		return syntax;
	}

	void command_palette::rebuild(const stamp& state, std::string_view typed, const source& from, const faces& face_set,
	                              const list_popup_metrics& metrics)
	{
		m_built = true;
		m_stamp = state;
		m_typed.assign(typed);
		m_rows.clear();
		m_resolved = false;
		m_values = false;
		m_optional_fresh = false;
		m_value_kind = hb::shared::game::chat_value_kind::text_word;
		m_list.clear();
		m_empty_query.clear();
		m_empty_laid = rich_text::block{};
		m_live_error.clear();
		m_ghost.clear();
		m_wheel_pixels = metrics.wheel_pixels;
		const chat_command_defs* held = from.commands;
		m_none_available = state.command_mode && (held == nullptr || held->empty());
		if (!state.command_mode || held == nullptr || held->empty())
		{
			m_list.set_view_height(0);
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
		int selected = 0;
		int content_height = 0;
		std::vector<list_popup_rows::span> spans;
		spans.reserve(built.size());
		for (auto& [listed, description] : built)
		{
			if (!description.empty())
			{
				// server content from the commands cache: never parsed, but a ":shortcode:" still draws its glyph
				listed.description =
					rich_text::layout(rich_text::parse(description, {}, rich_text::emoji_only_syntax),
					                  rich_text::faces{face_set.small, nullptr, nullptr, &face_set.emoji}, wrap_width);
			}
			// the syntax line (and a value's internal name beside it) is measured here, never per frame
			listed.syntax_laid = rich_text::layout(syntax_spans(listed),
			                                       rich_text::faces{listed.header ? face_set.small : face_set.body},
			                                       rich_text::unwrapped_width);
			listed.invoker_x = listed.syntax_laid.rows.empty() ? 0 : listed.syntax_laid.rows.front().width;
			listed.invoker_x += metrics.description_indent;
			listed.top = content_height;
			listed.height = metrics.row_pad_y * 2 + syntax_height + listed.description.height;
			const bool can_pick = !listed.header && (!m_resolved || listed.is_value);
			if (can_pick && first_pickable)
			{
				selected = static_cast<int>(m_rows.size());
				first_pickable = false;
			}
			spans.push_back(list_popup_rows::span{listed.top, listed.height, can_pick});
			content_height += listed.height;
			m_rows.push_back(std::move(listed));
		}
		m_list.set_spans(std::move(spans));
		m_list.select(selected);
		// the emoji list's height is the ceiling; a shorter list shrinks the panel to fit (render cuts it to the room)
		m_list.set_view_height(std::min(content_height, metrics.visible_rows * metrics.row_height));
		if (!m_empty_query.empty())
		{
			// "No commands match" and what was searched for, the query in gold (the kit's no-match notice)
			m_empty_laid = layout_list_popup_notice(lang::get(id_none_match), m_empty_query, face_set.body, metrics);
		}
	}

	std::vector<rich_text::span> command_palette::syntax_spans(const row& listed)
	{
		std::vector<rich_text::span> spans;
		if (listed.pieces.empty())
		{
			rich_text::span whole;
			whole.text = listed.syntax;
			spans.push_back(std::move(whole));
			return spans;
		}
		for (const syntax_piece& piece : listed.pieces)
		{
			// the leading space of a parameter piece is not underlined
			std::string_view text = piece.text;
			if (piece.current && text.starts_with(' '))
			{
				rich_text::span lead;
				lead.text = " ";
				spans.push_back(std::move(lead));
				text.remove_prefix(1);
			}
			rich_text::span part;
			part.text = std::string(text);
			part.underline = piece.current;
			spans.push_back(std::move(part));
		}
		return spans;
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
			head.pieces.push_back(syntax_piece{" " + parameter_label(param, from), i == current});
		}
		built.emplace_back(std::move(head), resolve(from, entry.description_key));
		// HB-0570: the values the current parameter offers (choices, items, creatures) for the word typed
		std::vector<chat_value_candidate> values;
		if (const auto query = chat_command_input::value_query(typed, entry); query.has_value())
		{
			m_optional_fresh = query->empty() && entry.parameters[current].is_optional;
			m_value_kind = entry.parameters[current].value_kind;
			const std::vector<std::string> earlier = chat_command_input::finished_arguments(typed, entry);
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
			built.emplace_back(row{parameter_label(param, from)}, resolve(from, param.description_key));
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
		// a word still being typed that a completion could finish, or a flag waiting for its value, is not wrong yet: only
		// the rest of the line is checked (the server refuses the unfinished part on send)
		std::vector<hb::shared::game::parsed_argument> parsed;
		const auto verdict = hb::shared::game::parse_chat_command(
			std::string(1, chat_command_prefix) + chat_command_input::checkable_line(typed, entry, !m_ghost.empty()), entry,
			hb::shared::game::player_role_level, parsed);
		if (from.format_notice != nullptr && *from.format_notice &&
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

	bool command_palette::list_open() const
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
		const int selected = m_list.selected();
		if (m_values && selected >= 0 && selected < static_cast<int>(m_rows.size()) &&
		    m_rows[static_cast<std::size_t>(selected)].is_value)
		{
			// the ghost is the highlighted row's remainder, so Tab inserts what is shown; none unless it extends the word
			const std::string_view value = m_rows[static_cast<std::size_t>(selected)].invoker;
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

	bool command_palette::typed_value_resolves(std::string_view word) const
	{
		std::vector<std::string> values;
		for (const row& listed : m_rows)
		{
			if (listed.is_value)
			{
				values.push_back(listed.invoker);
			}
		}
		return chat_command_input::value_already_typed(word, m_value_kind, values);
	}

	bool command_palette::handle_key(key_code key, std::string_view typed, std::optional<std::string>& picked)
	{
		picked.reset();
		if (!list_open())
		{
			return false;
		}
		const int selected = m_list.selected();
		switch (key)
		{
		case key_code::up:
		case key_code::down:
			return m_list.handle_key(key); // a category header is never the pick: the arrows step over it
		case key_code::tab:
		case key_code::enter:
		{
			// Enter on a listed match inserts it, never sends (HB-0494); a resolved panel lets Enter send, except while it
			// lists values for a word that is not yet one of them (HB-0570)
			if (!pickable(static_cast<std::size_t>(selected)))
			{
				return false; // HB-0593: only status rows listed - nothing to insert, so Enter sends the line
			}
			if (key == key_code::enter && m_optional_fresh)
			{
				return false; // HB-0593: no word typed for an optional parameter: Enter sends, Tab still inserts
			}
			const row& pick = m_rows[static_cast<std::size_t>(selected)];
			if (pick.is_value && key == key_code::enter && typed_value_resolves(last_word(typed)))
			{
				return false; // the value is already typed in full: Enter sends it as typed
			}
			picked = picked_line(selected, typed);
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
		if (m_resolved && !m_values)
		{
			return -1;
		}
		return m_list.row_at(pointer_x, pointer_y);
	}

	void command_palette::hover(int index)
	{
		if (index >= 0 && index < static_cast<int>(m_rows.size()))
		{
			m_list.select(index);
		}
	}

	bool command_palette::wheel(int notches, int pointer_x, int pointer_y)
	{
		return m_list.wheel(notches, m_wheel_pixels, pointer_x, pointer_y);
	}

	//========================================================================
	// drawing
	//========================================================================

	void command_palette::hide()
	{
		m_list.unplace();
		m_strip = rect{};
		m_clipped = false; // a hidden palette was not cut short; the next render decides afresh
	}

	void command_palette::draw_ghost(renderer& target, font& body, std::string_view ghost_text, int x, int y)
	{
		if (ghost_text.empty())
		{
			return;
		}
		body.draw_text_shadowed(target, ghost_text, x, y, ui_colors::ghost_text, ui_colors::text_shadow);
	}

	void command_palette::render(renderer& target, const faces& face_set, const list_popup_anchor& anchor,
	                             const list_popup_metrics& metrics, std::string_view strip_text, bool strip_pending)
	{
		// the strip sits against the input; the list hangs past it
		m_strip = rect{};
		int strip_height = 0;
		if (!strip_text.empty())
		{
			const int text_width = std::max(1, anchor.width - 2 * metrics.pad_left);
			// the strip quotes what was typed, so it is plain text, never markup; wrapped once per text, width and face
			const rich_text::block& strip_laid =
				m_strip_line.layout(strip_text, {}, rich_text::no_syntax, rich_text::faces{face_set.body}, text_width);
			// cut to the room past the input and clipped there, but never below its first line: a refusal always shows
			const int first_line = std::min(strip_laid.height, face_set.body.get_line_height());
			const int shown = std::max(list_popup_fit(anchor, metrics, strip_laid.height, 0), first_line);
			m_strip = list_popup_panel_rect(anchor, metrics, shown, 0);
			draw_list_popup_panel(target, m_strip, anchor.direction);
			const color ink = strip_pending ? ui_colors::gold_label : ui_colors::requirement_unmet;
			target.push_clip(rect{m_strip.x, m_strip.y + metrics.pad_y, m_strip.width, shown});
			rich_text::draw(target, strip_laid, rich_text::faces{face_set.body}, m_strip.x + metrics.pad_left,
			                text_width, static_cast<float>(m_strip.y + metrics.pad_y), rich_text::align::left, ink,
			                ui_colors::text_shadow, 1.0);
			target.pop_clip();
			strip_height = m_strip.height;
		}
		m_list.unplace();
		m_clipped = false;
		if (m_rows.empty())
		{
			draw_empty(target, face_set, anchor, metrics, strip_height);
			return;
		}
		const int content_height = m_list.content_height();
		const int ceiling = std::min(content_height, metrics.visible_rows * metrics.row_height);
		const int view_height = list_popup_fit(anchor, metrics, ceiling, strip_height);
		m_list.set_view_height(view_height);
		if (view_height <= 0)
		{
			m_clipped = true; // no room left past the strip: shown nowhere, so it takes no keys either
			return;
		}
		const rect panel = list_popup_panel_rect(anchor, metrics, view_height, strip_height);
		draw_list_popup_panel(target, panel, anchor.direction);
		const rect track = list_popup_track(metrics, panel, view_height);
		const rect content{panel.x, panel.y + metrics.pad_y, panel.width, view_height};
		m_list.place(panel, content);
		const int syntax_x = panel.x + metrics.pad_left;
		target.push_clip(content);
		for (std::size_t index = 0; index < m_rows.size(); ++index)
		{
			if (!m_list.row_in_view(static_cast<int>(index)))
			{
				continue; // scrolled out of the view
			}
			draw_row(target, face_set, metrics, index, m_list.row_y(static_cast<int>(index)), syntax_x);
		}
		target.pop_clip();
		draw_list_popup_scrollbar(target, metrics, track, view_height, content_height, m_list.scroll());
	}

	void command_palette::draw_empty(renderer& target, const faces& face_set, const list_popup_anchor& anchor,
	                                 const list_popup_metrics& metrics, int strip_height)
	{
		const int line = face_set.body.get_line_height();
		if (!list_popup_fits(anchor, metrics, line, strip_height))
		{
			return; // no room for the notice past the strip
		}
		if (m_none_available)
		{
			// a session with no commands at all: say so rather than show nothing (Backspace / Esc behave as usual)
			const rect empty = list_popup_panel_rect(anchor, metrics, line, strip_height);
			draw_list_popup_panel(target, empty, anchor.direction);
			face_set.body.draw_text_shadowed(target, lang::get(id_none_available), empty.x + metrics.pad_left,
			                                 empty.y + metrics.pad_y, ui_colors::panel_body, ui_colors::text_shadow);
			return;
		}
		if (m_empty_query.empty())
		{
			return;
		}
		// "No commands match" and what was searched for
		draw_list_popup_notice(target, m_empty_laid, face_set.body, anchor, metrics, strip_height);
	}

	void command_palette::draw_row(renderer& target, const faces& face_set, const list_popup_metrics& metrics,
	                               std::size_t index, int row_y, int syntax_x) const
	{
		const row& listed = m_rows[index];
		const int text_y = row_y + metrics.row_pad_y;
		if (listed.header)
		{
			// a category header: gold, in the smaller face, never highlighted
			rich_text::draw(target, listed.syntax_laid, rich_text::faces{face_set.small}, syntax_x,
			                listed.syntax_laid.wrap_width, static_cast<float>(text_y), rich_text::align::left,
			                ui_colors::gold_label, ui_colors::text_shadow, 1.0);
			return;
		}
		// a match list highlights the pick; a resolved list, the command over its parameters
		const int selected = m_list.selected();
		const bool highlighted = m_values ? static_cast<int>(index) == selected
		                         : m_resolved ? index == 0
		                                      : static_cast<int>(index) == selected;
		if (highlighted)
		{
			draw_list_popup_selection(target, metrics, m_list.panel(), row_y, listed.height);
		}
		// the resolved command's syntax underlines the argument under the caret (in the line's ink)
		const color syntax_ink = highlighted ? ui_colors::gold_title : ui_colors::panel_body;
		const int body_line = face_set.body.get_line_height();
		rich_text::draw(target, listed.syntax_laid, rich_text::faces{face_set.body}, syntax_x, listed.syntax_laid.wrap_width,
		                static_cast<float>(text_y), rich_text::align::left, syntax_ink, ui_colors::text_shadow, 1.0);
		if (listed.is_value && listed.invoker != listed.syntax)
		{
			// the inserted internal name, beside the localized one
			face_set.small.draw_text_shadowed(target, listed.invoker, syntax_x + listed.invoker_x, text_y,
			                                  ui_colors::chat_notice, ui_colors::text_shadow);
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
			           to_screen(m_list.panel()), false);
		}
		else if (!m_empty_query.empty())
		{
			add_widget_value(out, std::format("{}empty", prefix), widget_kind::button, lang::get(id_none_match),
			                 to_screen(m_list.panel()), m_empty_query, false);
		}
		for (std::size_t index = 0; index < m_rows.size(); ++index)
		{
			const row& listed = m_rows[index];
			const rect area{m_list.panel().x, m_list.row_y(static_cast<int>(index)), m_list.panel().width, listed.height};
			const bool in_view = m_list.row_in_view(static_cast<int>(index));
			add_widget_value(out, std::format("{}{}{}", prefix, listed.header ? "header" : "row", index),
			                 widget_kind::list_item, listed.syntax, to_screen(area),
			                 (!m_resolved || m_values) && static_cast<int>(index) == m_list.selected() ? "selected" : "",
			                 pickable(index) && !pending);
			out.back().visible = in_view;
		}
	}
#endif

} // namespace hb::client
