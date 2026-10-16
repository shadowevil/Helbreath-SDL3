#include "chat_social_pane.h"

#include "asset_ids.h"
#include "content_box.h" // draw_hint_tooltip
#include "dialog.h"      // dialog_view_height - the hint stays inside the view
#include "content_cache.h"
#include "font.h"
#include "font_cache.h"
#include "lang.h"
#include "screen.h"
#include "settings_controls.h" // hint_dwell_seconds - the shared hint dwell
#include "sound_manager.h"
#include "sprite.h"
#include "ui_badges.h" // the presence dot
#include "ui_colors.h"
#include "ui_icons.h"

#include "shared/game/localization.h"
#include "shared/net/protocol.h"

#include <algorithm>
#include <format>
#include <utility>

namespace hb::client
{

	namespace
	{
		font& icon_face(screen_context& ctx)
		{
			return ctx.fonts.pin(font_face::icons, icon_button_em, font_density::dialog);
		}
	} // namespace

	chat_social_pane::chat_social_pane(social_book& book)
		: m_book(book)
	{
		two_pane_style style{};
		style.gutter = compact_pane_gutter;
		m_panes.set_style(style);
		m_panes.set_scrollable(pane_side::left, true);
		m_panes.set_scrollable(pane_side::right, true);
		for (std::size_t field = 0; field < m_privacy.size(); ++field)
		{
			std::vector<std::string> options;
			options.reserve(id_privacy_options.size());
			for (const std::string_view id : id_privacy_options)
			{
				options.emplace_back(lang::get(id));
			}
			m_privacy[field].choice.set_options(std::move(options));
			m_privacy[field].label = std::string(lang::get(id_privacy_rows[field]));
		}
	}

	std::string chat_social_pane::map_text(screen_context& ctx, const std::string& raw)
	{
		if (raw.empty())
		{
			return std::string(lang::get(id_withheld));
		}
		// the cached localized name; an un-localized map shows its raw internal name on purpose
		return ctx.content.localization().resolve(hb::shared::game::localization::ns_map, raw,
		                                          hb::shared::game::localization::field_name, raw);
	}

	void chat_social_pane::open(screen_context& ctx)
	{
		m_input.open(ctx.dialog_font_regular, hb::shared::net::character_name_size, [this]() { submit(); });
		m_built_revision = never_built;
		m_answer_serial = m_book.last_answer().serial; // an answer from before the window opened is old news
		m_answer_left = 0.0;
		m_privacy_width = no_width;
		sync_placeholder();
	}

	//========================================================================
	// the book -> the sections and the rows
	//========================================================================

	bool chat_social_pane::friends_closed() const
	{
		return m_selected == section::friends && m_book.traveler();
	}

	bool chat_social_pane::shows_input() const
	{
		return m_selected != section::privacy && !friends_closed();
	}

	social_kind chat_social_pane::current_kind() const
	{
		return m_selected == section::ignored ? social_kind::ignores : social_kind::friends;
	}

	void chat_social_pane::select(section which)
	{
		if (which == m_selected)
		{
			return;
		}
		m_selected = which;
		m_built_revision = never_built; // the right pane shows another list
		m_panes.scroll(pane_side::right).snap_to_top();
		for (privacy_row& row : m_privacy)
		{
			row.choice.close();
		}
		m_tip = tip_kind::none;
		sync_placeholder();
	}

	void chat_social_pane::sync_placeholder()
	{
		message_input* typed = m_input.input();
		if (typed == nullptr)
		{
			return;
		}
		typed->set_placeholder(std::string(
			lang::get(m_selected == section::ignored ? id_ignored_placeholder : id_friends_placeholder)));
		typed->set_send_icon(m_selected == section::ignored ? ui_icons::block : ui_icons::person_add);
		if (!shows_input())
		{
			m_input.blur();
		}
	}

	void chat_social_pane::sync(screen_context& ctx)
	{
		const bool traveler = m_book.traveler();
		if (m_book.revision() == m_built_revision && traveler == m_built_traveler && m_selected == m_built_section)
		{
			return;
		}
		m_built_revision = m_book.revision();
		m_built_traveler = traveler;
		if (traveler && m_selected == section::privacy)
		{
			m_selected = section::friends; // the choices belong to the friends list a traveler does not keep
			sync_placeholder();
		}
		m_built_section = m_selected;
		sync_sections(ctx);
		sync_rows(ctx);
		for (std::size_t field = 0; field < m_privacy.size(); ++field)
		{
			if (!m_privacy[field].choice.is_open())
			{
				m_privacy[field].choice.set_selected(
					static_cast<int>(m_book.choice(static_cast<social_visibility_field>(field))));
			}
		}
		if (!shows_input())
		{
			m_input.blur();
		}
	}

	void chat_social_pane::sync_sections(screen_context& ctx)
	{
		font& name_face = ctx.dialog_font_regular;
		const int row_height =
			std::max({name_face.get_line_height(), ctx.dialog_font_label.get_line_height(), icon_button_size}) +
			2 * row_pad_y;
		m_sections.set_item_height(row_height);
		m_section_order = {section::friends, section::ignored};
		if (!m_built_traveler)
		{
			m_section_order.push_back(section::privacy);
		}
		m_sections.set_items(static_cast<int>(m_section_order.size()));
		m_section_counts.clear();
		m_section_name_widths.clear();
		m_section_count_widths.clear();
		for (const section which : m_section_order)
		{
			std::string count;
			if (which == section::friends && !m_built_traveler)
			{
				count = lang::format(id_count, {std::to_string(m_book.count(social_kind::friends)),
				                                std::to_string(hb::shared::net::max_social_friends)});
			}
			else if (which == section::ignored)
			{
				count = lang::format(id_count, {std::to_string(m_book.count(social_kind::ignores)),
				                                std::to_string(hb::shared::net::max_social_ignores)});
			}
			m_section_name_widths.push_back(
				name_face.measure_text(lang::get(id_sections[static_cast<std::size_t>(which)])));
			m_section_count_widths.push_back(count.empty() ? 0 : ctx.dialog_font_label.measure_text(count));
			m_section_counts.push_back(std::move(count));
		}
		const auto found = std::ranges::find(m_section_order, m_selected);
		m_sections.set_selected(static_cast<int>(found - m_section_order.begin()));
	}

	void chat_social_pane::sync_rows(screen_context& ctx)
	{
		font& name_face = ctx.dialog_font_regular;
		font& small_face = ctx.dialog_font_label;
		m_row_controls.clear();
		if (m_selected == section::friends && !m_built_traveler)
		{
			m_rows.set_item_height(friend_row_height(ctx));
			m_level_column = small_face.measure_text(lang::format(id_level, {widest_level_sample}));
			for (const friend_presence_entry& listed : m_book.friends())
			{
				row_controls row;
				row.name = listed.name;
				row.online = listed.online != 0;
				row.ignored = m_book.is_ignored(listed.name);
				row.name_width = name_face.measure_text(row.name);
				if (row.online)
				{
					// a withheld field reads as the dash, never a blank or a 0
					const bool level_shown = listed.level != hb::shared::net::social_hidden_level;
					row.level = lang::format(id_level, {level_shown ? std::to_string(listed.level)
					                                                : std::string(lang::get(id_withheld))});
					row.map = map_text(ctx, listed.map_name);
				}
				else
				{
					row.level = std::string(lang::get(id_offline));
				}
				row.message.set_icon(ui_icons::mail);
				row.remove.set_icon(ui_icons::close);
				m_row_controls.push_back(std::move(row));
			}
		}
		else if (m_selected == section::ignored)
		{
			m_rows.set_item_height(std::max(name_face.get_line_height(), icon_button_size) + 2 * row_pad_y);
			for (const std::string& listed : m_book.ignored())
			{
				row_controls row;
				row.name = listed;
				row.name_width = name_face.measure_text(row.name);
				row.remove.set_icon(ui_icons::close);
				m_row_controls.push_back(std::move(row));
			}
		}
		m_rows.set_items(static_cast<int>(m_row_controls.size()));
	}

	//========================================================================
	// layout
	//========================================================================

	void chat_social_pane::layout(const rect& area, screen_context& ctx)
	{
		sync(ctx);

		two_pane_style style{};
		style.gutter = compact_pane_gutter;
		style.left_width = two_pane::column_width(area.width, list_percent, list_min_width, list_max_width);
		m_panes.set_style(style);
		m_panes.layout(area);
		// the add band grows with its wrapped line; the footer's width never depends on its height
		int footer_height = 0;
		if (shows_input())
		{
			layout_strip(std::max(1, m_panes.footer_rect(pane_side::right).width - 2 * pane_input::band_pad), ctx);
			footer_height = m_strip.laid().height + strip_gap + pane_input::band_height;
			// a long answer or translation never squeezes the list past one friend row (the line is clipped instead),
			// and the band always keeps the field whole, so the field never lies over the list
			const int field_band = pane_input::band_height;
			const int room = area.height - 2 * style.viewport_inset - friend_row_height(ctx);
			footer_height = std::max(field_band, std::min(footer_height, room));
		}
		if (footer_height != m_panes.footer_rect(pane_side::right).height)
		{
			m_panes.set_footer_height(pane_side::right, footer_height);
			m_panes.layout(area);
		}

		scroll_view& list_scroll = m_panes.scroll(pane_side::left);
		m_panes.set_content_height(pane_side::left, m_sections.content_height());
		m_sections.layout(m_panes.content_rect(pane_side::left), list_scroll.viewport().y - list_scroll.scroll_offset());

		scroll_view& view_scroll = m_panes.scroll(pane_side::right);
		if (m_selected == section::privacy)
		{
			// the rows wrap to the viewport less the rail's room, so the wrap never depends on the overflow
			const int width = std::max(1, view_scroll.viewport().width - scroll_view::scrollbar_width - 2 * view_pad);
			layout_privacy(width, ctx);
			m_panes.set_content_height(pane_side::right, m_privacy_height);
			const rect content = m_panes.content_rect(pane_side::right);
			const int top = content.y - view_scroll.scroll_offset();
			for (privacy_row& row : m_privacy)
			{
				const int choice_width = std::min(row.choice.natural_width(ctx.dialog_font_regular), width);
				const int choice_x = content.x + view_pad + (row.choice_below ? 0 : row.label_width + choice_label_gap);
				row.choice.set_bounds(rect{choice_x, top + row.choice_y, choice_width, choice_height});
			}
		}
		else
		{
			m_panes.set_content_height(pane_side::right, m_rows.content_height());
			m_rows.layout(m_panes.content_rect(pane_side::right), view_scroll.viewport().y - view_scroll.scroll_offset());
			layout_rows(ctx);
		}

		if (shows_input())
		{
			// the field sits at the band's foot, so a clamped band cuts the line above it, never the field
			m_input.place(m_panes.footer_rect(pane_side::right));
		}
	}

	int chat_social_pane::friend_row_height(screen_context& ctx)
	{
		const int lines = ctx.dialog_font_regular.get_line_height() + detail_gap + ctx.dialog_font_label.get_line_height();
		return std::max(lines, icon_button_size) + 2 * row_pad_y;
	}

	void chat_social_pane::layout_strip(int width, screen_context& ctx)
	{
		// the answer to the last add or remove while it is fresh, else what the field is for
		const social_book::answer& said = m_book.last_answer();
		const bool answering = m_answer_left > 0.0 && said.list == current_kind() && !said.text.empty();
		std::string_view line = lang::get(m_selected == section::ignored ? id_ignored_hint : id_friends_hint);
		m_strip_ink = ui_colors::input_placeholder;
		if (answering)
		{
			line = said.text;
			m_strip_ink = said.refused ? ui_colors::dialog_bad : ui_colors::dialog_good;
		}
		// the answer carries a player's name, so it is plain text, never markup; wrapped only when it or the width moves
		m_strip_width = width;
		m_strip.layout(line, {}, rich_text::no_syntax, rich_text::faces{ctx.dialog_font_label}, width);
	}

	void chat_social_pane::layout_rows(screen_context& ctx)
	{
		font& name_face = ctx.dialog_font_regular;
		for (int item = 0; item < m_rows.item_count(); ++item)
		{
			row_controls& row = m_row_controls[static_cast<std::size_t>(item)];
			const rect box = m_rows.item_rect(item);
			// the buttons sit at the right edge, centred on the row; the remove button is last
			const int button_y = box.y + (box.height - icon_button_size) / 2;
			const int remove_x = box.x + box.width - row_pad_x - icon_button_size;
			row.remove.set_bounds(rect{remove_x, button_y, icon_button_size, icon_button_size});
			int name_right = remove_x - button_gap;
			if (m_selected == section::friends)
			{
				const int message_x = remove_x - button_gap - icon_button_size;
				row.message.set_bounds(rect{message_x, button_y, icon_button_size, icon_button_size});
				name_right = message_x - button_gap;
			}
			const int name_x = box.x + row_pad_x + (m_selected == section::friends ? presence_dot_size + dot_gap : 0);
			const int name_y = m_selected == section::friends ? box.y + row_pad_y
			                                                  : box.y + (box.height - name_face.get_line_height()) / 2;
			row.name_area = rect{name_x, name_y, std::max(0, std::min(row.name_width, name_right - name_x)),
			                     name_face.get_line_height()};
		}
	}

	void chat_social_pane::layout_privacy(int width, screen_context& ctx)
	{
		bool choices_moved = false;
		for (const privacy_row& row : m_privacy)
		{
			choices_moved = choices_moved || row.choice_seen != row.choice.selected();
		}
		if (width == m_privacy_width && !choices_moved)
		{
			return;
		}
		m_privacy_width = width;
		font& lead_face = ctx.dialog_font_regular;
		const rich_text::faces small_faces{ctx.dialog_font_label};
		const int lead_height = lead_face.get_line_height();
		int y = view_pad;
		m_intro = rich_text::make(lang::get(id_privacy_intro), {}, small_faces, width);
		y += m_intro.height + privacy_row_gap;
		for (std::size_t field = 0; field < m_privacy.size(); ++field)
		{
			privacy_row& row = m_privacy[field];
			row.label_width = lead_face.measure_text(row.label);
			const int choice_width = row.choice.natural_width(lead_face);
			// "Show my level to [People I've added]" reads as one sentence when it fits; else the choice goes under
			row.choice_below = row.label_width + choice_label_gap + choice_width > width;
			if (row.choice_below)
			{
				row.label_y = y;
				y += lead_height + privacy_line_gap;
				row.choice_y = y;
				y += choice_height;
			}
			else
			{
				const int band = std::max(lead_height, choice_height);
				row.label_y = y + (band - lead_height) / 2;
				row.choice_y = y + (band - choice_height) / 2;
				y += band;
			}
			y += privacy_line_gap;
			row.choice_seen = row.choice.selected();
			const auto choice = static_cast<std::size_t>(std::clamp(row.choice_seen, 0, static_cast<int>(choice_count) - 1));
			row.explain = rich_text::make(lang::get(id_privacy_explain[field][choice]), {}, small_faces, width);
			row.explain_y = y;
			y += row.explain.height + privacy_row_gap;
		}
		m_privacy_height = y;
	}

	//========================================================================
	// drawing
	//========================================================================

	void chat_social_pane::render(renderer& target, screen_context& ctx)
	{
		render_sections(target, ctx);
		m_panes.draw_box(target, pane_side::right);
		if (friends_closed())
		{
			render_centred_hint(target, ctx, id_friends_traveler);
			return;
		}
		if (m_selected == section::privacy)
		{
			render_privacy(target, ctx);
			return;
		}
		if (m_row_controls.empty())
		{
			render_centred_hint(target, ctx, m_selected == section::ignored ? id_ignored_empty : id_friends_empty);
		}
		else
		{
			render_rows(target, ctx);
		}
		render_add_band(target, ctx);
	}

	void chat_social_pane::render_sections(renderer& target, screen_context& ctx)
	{
		m_panes.draw_box(target, pane_side::left);
		m_panes.begin(target, pane_side::left);
		m_sections.draw_washes(target);
		m_sections.draw_dividers(target);
		font& name_face = ctx.dialog_font_regular;
		font& small_face = ctx.dialog_font_label;
		font& glyphs = icon_face(ctx);
		for (int item = 0; item < m_sections.item_count(); ++item)
		{
			if (!m_sections.item_visible(item))
			{
				continue;
			}
			const auto index = static_cast<std::size_t>(item);
			const rect row = m_sections.item_rect(item);
			const int centre_y = row.y + row.height / 2;
			const bool selected = m_sections.state_of(item) == row_state::selected;
			const color ink = selected ? ui_colors::gold_title : ui_colors::panel_body;
			const int glyph = section_glyphs[static_cast<std::size_t>(m_section_order[index])];
			glyphs.draw_icon(target, glyph, row.x + row_pad_x, centre_y - glyphs.get_line_height() / 2, ink);
			const int name_x = row.x + row_pad_x + glyphs.measure_icon(glyph) + icon_gap;
			const int right = row.x + row.width - row_pad_x;
			// the section name has priority: the count shows only where it fits beside the whole name
			const std::string& count = m_section_counts[index];
			const int count_width = m_section_count_widths[index];
			const bool count_fits =
				!count.empty() && name_x + m_section_name_widths[index] + icon_gap + count_width <= right;
			int name_right = right;
			if (count_fits)
			{
				const int count_x = right - count_width;
				small_face.draw_text(target, count, count_x, centre_y - small_face.get_line_height() / 2,
				                     ui_colors::bubble_time);
				name_right = count_x - icon_gap;
			}
			target.push_clip(rect{name_x, row.y, std::max(0, name_right - name_x), row.height});
			name_face.draw_text_shadowed(target, lang::get(id_sections[static_cast<std::size_t>(m_section_order[index])]),
			                             name_x, centre_y - name_face.get_line_height() / 2, ink, ui_colors::text_shadow);
			target.pop_clip();
		}
		m_panes.end(target, pane_side::left, ctx.ui_widgets[ui_widgets::content_box]);
	}

	void chat_social_pane::render_rows(renderer& target, screen_context& ctx)
	{
		m_panes.begin(target, pane_side::right);
		m_rows.draw_washes(target);
		m_rows.draw_dividers(target);
		for (int item = 0; item < m_rows.item_count(); ++item)
		{
			if (m_rows.item_visible(item))
			{
				render_row(target, ctx, item);
			}
		}
		m_panes.end(target, pane_side::right, ctx.ui_widgets[ui_widgets::content_box]);
	}

	void chat_social_pane::render_row(renderer& target, screen_context& ctx, int item)
	{
		const row_controls& row = m_row_controls[static_cast<std::size_t>(item)];
		const rect box = m_rows.item_rect(item);
		font& name_face = ctx.dialog_font_regular;
		font& small_face = ctx.dialog_font_label;
		const bool is_friend = m_selected == section::friends;
		if (is_friend)
		{
			// the presence dot leads the row on the name line: green online, a stone ring offline
			draw_presence_dot(target, box.x + row_pad_x + presence_dot_size / 2,
			                  row.name_area.y + row.name_area.height / 2, row.online);
		}
		// red: a friend the viewer also ignores (the hint says why); grey: a friend who is offline
		color ink = ui_colors::panel_body;
		if (row.ignored)
		{
			ink = ui_colors::dialog_bad;
		}
		else if (is_friend && !row.online)
		{
			ink = ui_colors::input_placeholder;
		}
		const int clip_right = (is_friend ? row.message.bounds().x : row.remove.bounds().x) - button_gap;
		target.push_clip(rect{row.name_area.x, box.y, std::max(0, clip_right - row.name_area.x), box.height});
		name_face.draw_text_shadowed(target, row.name, row.name_area.x, row.name_area.y, ink, ui_colors::text_shadow);
		if (is_friend)
		{
			// the level, then the map in its own column, so a list of friends reads down both columns
			const int detail_y = row.name_area.y + row.name_area.height + detail_gap;
			small_face.draw_text(target, row.level, row.name_area.x, detail_y, ui_colors::bubble_time);
			if (!row.map.empty())
			{
				small_face.draw_text(target, row.map, row.name_area.x + m_level_column + column_gap, detail_y,
				                     ui_colors::bubble_time);
			}
		}
		target.pop_clip();
		font& glyphs = icon_face(ctx);
		if (is_friend)
		{
			row.message.render(target, glyphs);
		}
		row.remove.render(target, glyphs);
	}

	void chat_social_pane::render_privacy(renderer& target, screen_context& ctx)
	{
		const rect content = m_panes.content_rect(pane_side::right);
		const int top = content.y - m_panes.scroll(pane_side::right).scroll_offset();
		const int left = content.x + view_pad;
		const rich_text::faces small_faces{ctx.dialog_font_label};
		sprite& kit = ctx.ui_widgets[ui_widgets::content_box];
		m_panes.begin(target, pane_side::right);
		rich_text::draw(target, m_intro, small_faces, left, m_privacy_width, static_cast<float>(top + view_pad),
		                rich_text::align::left, ui_colors::input_placeholder, rich_text::no_shadow, 1.0);
		for (const privacy_row& row : m_privacy)
		{
			ctx.dialog_font_regular.draw_text_shadowed(target, row.label, left, top + row.label_y, ui_colors::panel_body,
			                                           ui_colors::text_shadow);
			row.choice.render_closed(target, kit, ctx.dialog_font_regular);
			rich_text::draw(target, row.explain, small_faces, left, m_privacy_width, static_cast<float>(top + row.explain_y),
			                rich_text::align::left, ui_colors::bubble_time, rich_text::no_shadow, 1.0);
		}
		m_panes.end(target, pane_side::right, kit);
	}

	void chat_social_pane::render_overlay(renderer& target, screen_context& ctx)
	{
		if (m_selected != section::privacy)
		{
			return;
		}
		sprite& kit = ctx.ui_widgets[ui_widgets::content_box];
		for (const privacy_row& row : m_privacy)
		{
			row.choice.render_popup(target, kit, ctx.dialog_font_regular); // a no-op while closed
		}
	}

	void chat_social_pane::render_add_band(renderer& target, screen_context& ctx)
	{
		message_input* typed = m_input.input();
		if (typed == nullptr)
		{
			return;
		}
		// the band's line, wrapped by layout_strip to the band's width
		const rect footer = m_panes.footer_rect(pane_side::right);
		const int line_bottom = typed->bounds().y - strip_gap;
		target.push_clip(rect{footer.x, footer.y, footer.width, std::max(0, line_bottom - footer.y)});
		rich_text::draw(target, m_strip.laid(), rich_text::faces{ctx.dialog_font_label}, footer.x + pane_input::band_pad,
		                m_strip_width, static_cast<float>(footer.y + pane_input::band_pad), rich_text::align::left,
		                m_strip_ink, rich_text::no_shadow, 1.0);
		target.pop_clip();
		typed->render(target, ctx.dialog_font_label, icon_face(ctx));
	}

	void chat_social_pane::render_centred_hint(renderer& target, screen_context& ctx, std::string_view id)
	{
		rich_text::draw_centred_in(target, m_hint, lang::get(id), rich_text::all_syntax, ctx.dialog_font_regular,
		                           m_panes.content_rect(pane_side::right), view_pad, ui_colors::input_placeholder);
	}

	//========================================================================
	// hints
	//========================================================================

	rect chat_social_pane::tip_area() const
	{
		if (m_tip_item < 0 || m_tip_item >= static_cast<int>(m_row_controls.size()))
		{
			return rect{};
		}
		const row_controls& row = m_row_controls[static_cast<std::size_t>(m_tip_item)];
		switch (m_tip)
		{
		case tip_kind::message:
			return row.message.bounds();
		case tip_kind::remove_friend:
		case tip_kind::remove_ignored:
			return row.remove.bounds();
		case tip_kind::ignored_friend:
			return row.name_area;
		case tip_kind::none:
			break;
		}
		return rect{};
	}

	std::string chat_social_pane::tip_text() const
	{
		if (m_tip_item < 0 || m_tip_item >= static_cast<int>(m_row_controls.size()))
		{
			return {};
		}
		const std::string& name = m_row_controls[static_cast<std::size_t>(m_tip_item)].name;
		switch (m_tip)
		{
		case tip_kind::message:
			return lang::format(id_tip_message, {name});
		case tip_kind::remove_friend:
			return lang::format(id_tip_remove_friend, {name});
		case tip_kind::remove_ignored:
			return lang::format(id_tip_remove_ignored, {name});
		case tip_kind::ignored_friend:
			return lang::format(id_tip_ignored_friend, {name});
		case tip_kind::none:
			break;
		}
		return {};
	}

	void chat_social_pane::track_tip(int local_x, int local_y)
	{
		tip_kind found = tip_kind::none;
		int found_item = no_item;
		const bool in_view = m_panes.scroll(pane_side::right).viewport().contains(local_x, local_y);
		for (int item = 0; in_view && item < m_rows.item_count(); ++item)
		{
			const row_controls& row = m_row_controls[static_cast<std::size_t>(item)];
			if (m_selected == section::friends && row.message.bounds().contains(local_x, local_y))
			{
				found = tip_kind::message;
			}
			else if (row.remove.bounds().contains(local_x, local_y))
			{
				found = m_selected == section::friends ? tip_kind::remove_friend : tip_kind::remove_ignored;
			}
			else if (row.ignored && row.name_area.contains(local_x, local_y))
			{
				found = tip_kind::ignored_friend;
			}
			if (found != tip_kind::none)
			{
				found_item = item;
				break;
			}
		}
		if (found != m_tip || found_item != m_tip_item)
		{
			m_tip = found;
			m_tip_item = found_item;
			m_tip_seconds = 0.0; // a new control restarts the rest
		}
	}

	void chat_social_pane::render_tip(renderer& target, screen_context& ctx, int local_x, int local_y)
	{
		if (m_tip == tip_kind::none || m_tip_seconds < hint_dwell_seconds || has_open_popup() ||
		    !tip_area().contains(local_x, local_y))
		{
			return;
		}
		// inside the scale-about-cursor scope, so the dialog-density face matches its draw density
		draw_hint_tooltip(target, ctx.dialog_font_regular, tip_text(), ctx.mouse_x, ctx.mouse_y, ctx.target.ui_width(),
		                  dialog_view_height);
	}

	//========================================================================
	// input
	//========================================================================

	void chat_social_pane::submit()
	{
		message_input* typed = m_input.input();
		if (typed == nullptr || !shows_input())
		{
			return;
		}
		const std::string name = trimmed(typed->take_value());
		if (name.empty())
		{
			return;
		}
		// the server judges the name; its answer shows in the band over the field
		m_book.request_add(current_kind(), name);
	}

	bool chat_social_pane::has_open_popup() const
	{
		return m_selected == section::privacy &&
		       std::ranges::any_of(m_privacy, [](const privacy_row& row) { return row.choice.is_open(); });
	}

	bool chat_social_pane::handle_privacy(const event& incoming, screen_context& ctx)
	{
		// one list open at a time: the open one takes the event first, and a press elsewhere closes it
		for (std::size_t field = 0; field < m_privacy.size(); ++field)
		{
			privacy_row& row = m_privacy[field];
			const bool was_open = row.choice.is_open();
			bool changed = false;
			const bool consumed = row.choice.handle_event(incoming, changed);
			if (changed)
			{
				ctx.audio.play_ui_click();
				m_book.request_audience(static_cast<social_visibility_field>(field),
				                        static_cast<social_visibility>(row.choice.selected()));
			}
			if (consumed || was_open)
			{
				for (std::size_t other = 0; other < m_privacy.size(); ++other)
				{
					if (other != field)
					{
						m_privacy[other].choice.close();
					}
				}
				return consumed || was_open;
			}
		}
		return false;
	}

	bool chat_social_pane::handle_row_buttons(const event& incoming, screen_context& ctx)
	{
		const bool press = incoming.type == event_type::mouse_button_down;
		if (press && !m_panes.scroll(pane_side::right).viewport().contains(incoming.x, incoming.y))
		{
			return false; // a button scrolled out of view takes no press
		}
		for (int item = 0; item < m_rows.item_count(); ++item)
		{
			row_controls& row = m_row_controls[static_cast<std::size_t>(item)];
			bool activated = false;
			if (m_selected == section::friends)
			{
				const bool consumed = row.message.handle_event(incoming, ctx.audio, activated);
				if (activated && m_on_message)
				{
					const std::string name = row.name; // the callback switches tabs; keep the name
					m_on_message(name);
					return true;
				}
				if (consumed)
				{
					return true;
				}
			}
			const bool consumed = row.remove.handle_event(incoming, ctx.audio, activated);
			if (activated)
			{
				m_book.request_remove(current_kind(), row.name);
				return true; // the list rebuilds when the server's fresh list arrives
			}
			if (consumed)
			{
				return true;
			}
		}
		return false;
	}

	bool chat_social_pane::handle_event(const event& incoming, screen_context& ctx)
	{
		const bool keyboard = incoming.type == event_type::key_down || incoming.type == event_type::text_input;
		// the privacy choices' open lists answer a pointer ahead of everything (a list can overhang the add band)
		if (!keyboard && m_selected == section::privacy && handle_privacy(incoming, ctx))
		{
			return true;
		}
		// the add band: a focused input takes every key, Enter focuses it, a press on it is its own
		if (m_input.handle_event(incoming, shows_input(), ctx.audio))
		{
			return true;
		}
		if (keyboard)
		{
			return false;
		}
		if (m_panes.handle_event(incoming))
		{
			return true; // either pane's wheel, rail or thumb
		}
		if (handle_row_buttons(incoming, ctx))
		{
			return true;
		}
		if (incoming.type == event_type::mouse_move)
		{
			m_sections.track_hover(incoming);
			m_rows.track_hover(incoming);
			track_tip(incoming.x, incoming.y);
			return false;
		}
		const int pressed = m_sections.pressed_item(incoming);
		if (pressed < 0 || pressed >= static_cast<int>(m_section_order.size()))
		{
			return false;
		}
		const section which = m_section_order[static_cast<std::size_t>(pressed)];
		if (which != m_selected)
		{
			ctx.audio.play_ui_click();
			select(which);
		}
		return true;
	}

	void chat_social_pane::update(double step_seconds, bool shown)
	{
		m_panes.update(step_seconds);
		m_input.update(step_seconds, shown); // another tab shows: the hidden input lets go of the keyboard
		if (m_book.last_answer().serial != m_answer_serial)
		{
			m_answer_serial = m_book.last_answer().serial;
			m_answer_left = answer_seconds;
		}
		m_answer_left = std::max(0.0, m_answer_left - step_seconds);
		if (m_tip != tip_kind::none)
		{
			m_tip_seconds += step_seconds;
		}
		if (!shown)
		{
			for (privacy_row& row : m_privacy)
			{
				row.choice.close();
			}
		}
	}

	void chat_social_pane::clear_hover()
	{
		m_sections.clear_hover();
		m_rows.clear_hover();
		m_tip = tip_kind::none;
		m_tip_item = no_item;
	}

#ifdef DEF_CLAUDE_TESTING
	void chat_social_pane::agent_widgets(std::vector<agent_widget>& out) const
	{
		static constexpr std::array<std::string_view, section_count> section_words{"friends", "ignored", "privacy"};
		for (int item = 0; item < m_sections.item_count(); ++item)
		{
			const auto index = static_cast<std::size_t>(item);
			const auto which = static_cast<std::size_t>(m_section_order[index]);
			add_widget_value(out, std::format("social.section.{}", section_words[which]), widget_kind::list_item,
			                 lang::get(id_sections[which]), m_sections.item_rect(item),
			                 std::format("{}{}", m_section_counts[index], m_sections.selected() == item ? " selected" : ""));
		}
		const rect& view = m_panes.box(pane_side::right);
		if (friends_closed())
		{
			add_widget_value(out, "social.closed", widget_kind::list_item, lang::get(id_friends_traveler), view, "traveler");
			return;
		}
		if (m_selected == section::privacy)
		{
			static constexpr std::array<std::string_view, social_visibility_field_count> field_words{"level", "map"};
			for (std::size_t field = 0; field < m_privacy.size(); ++field)
			{
				const dropdown& choice = m_privacy[field].choice;
				add_widget_value(out, std::format("social.privacy.{}", field_words[field]), widget_kind::dropdown,
				                 m_privacy[field].label, choice.bounds(), std::string(choice.selected_text()));
				if (choice.is_open())
				{
					for (std::size_t option = 0; option < choice.options().size(); ++option)
					{
						add_widget(out, std::format("social.privacy.{}.option{}", field_words[field], option),
						           widget_kind::list_item, choice.options()[option], choice.option_bounds(option));
					}
				}
			}
			return;
		}
		const std::string_view list_word = m_selected == section::friends ? "friend" : "ignored";
		for (int item = 0; item < m_rows.item_count(); ++item)
		{
			const row_controls& row = m_row_controls[static_cast<std::size_t>(item)];
			const bool visible = m_rows.item_visible(item);
			std::string value = row.ignored ? "ignored" : "";
			if (m_selected == section::friends)
			{
				value = std::format("{} {} {}{}", row.online ? "online" : "offline", row.level, row.map,
				                    row.ignored ? " ignored" : "");
			}
			add_widget_value(out, std::format("social.{}{}", list_word, item), widget_kind::list_item, row.name,
			                 m_rows.item_rect(item), std::move(value));
			out.back().visible = visible;
			if (m_selected == section::friends)
			{
				add_widget(out, std::format("social.{}{}.message", list_word, item), widget_kind::button, row.name,
				           row.message.bounds());
				out.back().visible = visible;
			}
			add_widget(out, std::format("social.{}{}.remove", list_word, item), widget_kind::button, row.name,
			           row.remove.bounds());
			out.back().visible = visible;
		}
		if (const message_input* typed = m_input.input())
		{
			add_widget_value(out, "social.input", widget_kind::text_field, list_word, typed->field_bounds(),
			                 typed->field().get_value());
			add_widget(out, "social.add", widget_kind::button, {}, typed->send_bounds(), !typed->empty());
			const social_book::answer& said = m_book.last_answer();
			if (m_answer_left > 0.0 && said.list == current_kind())
			{
				add_widget_value(out, "social.answer", widget_kind::list_item, said.text,
				                 m_panes.footer_rect(pane_side::right), said.refused ? "refused" : "ok");
			}
		}
	}
#endif

	void chat_social_pane::cancel_press()
	{
		m_input.cancel_press();
		m_panes.cancel_press();
		for (row_controls& row : m_row_controls)
		{
			row.message.cancel_press();
			row.remove.cancel_press();
		}
	}

} // namespace hb::client
