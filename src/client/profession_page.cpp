#include "profession_page.h"

#include "asset_ids.h"
#include "content_box.h" // draw_hint_tooltip
#include "dialog.h"      // dialog_view_height
#include "content_cache.h"
#include "events.h"
#include "font.h"
#include "lang.h"
#include "screen.h"
#include "sound_manager.h"
#include "sprite.h"
#include "ui_colors.h"

#include <algorithm>
#include <format>
#include <string>

namespace hb::client
{
	namespace net = hb::shared::net;

	void profession_page::set_professions(const content_cache& content,
	                                      const std::vector<net::profession_skill_entry>& held, std::uint64_t stamp)
	{
		if (stamp == m_source_stamp)
		{
			return;
		}
		m_source_stamp = stamp;
		build_rows(content, held);
		m_text_dirty = true;
		if (m_row_height > 0)
		{
			rebuild_list(); // measured already; before measure() the list is built there
		}
	}

	void profession_page::build_rows(const content_cache& content, const std::vector<net::profession_skill_entry>& held)
	{
		m_empty_line = lang::localized("charsheet.professions.none");
		m_unlearn_label = lang::localized("charsheet.professions.unlearn");
		m_primary_heading = lang::localized("charsheet.professions.primary");
		m_secondary_heading = lang::localized("charsheet.professions.secondary");
		m_rows.clear();
		// the wire sends them sorted by id; the roster gives the cap and the internal name
		for (const net::profession_skill_entry& entry : held)
		{
			const net::profession_cache_row* roster = content.profession_of(entry.profession_id);
			const int skill_max = roster != nullptr ? static_cast<int>(roster->skill_max) : 0;
			// HB-0653: the bar fills toward the cap (skill / skill_max); a missing roster row reads empty
			const double fraction =
				skill_max > 0
					? std::clamp(static_cast<double>(entry.skill) / static_cast<double>(skill_max), 0.0, 1.0)
					: 0.0;
			// the tooltip's progress to the next point; step_cost 0 is the top
			const double next_point_fraction =
				entry.step_cost > 0
					? std::clamp(static_cast<double>(entry.progress) / static_cast<double>(entry.step_cost), 0.0, 1.0)
					: 1.0;
			const std::string name = content.profession_name(entry.profession_id);
			const std::string skill_line =
				lang::format("charsheet.professions.skill", {std::to_string(entry.skill), std::to_string(skill_max)});
			const std::string description = content.profession_description(entry.profession_id);
			// the tooltip carries what the row does not: progress to the next point (and the server's description
			// when the cache has one); at the top with no description it would add nothing
			std::string tip;
			if (entry.step_cost > 0 || !description.empty())
			{
				tip = lang::format("charsheet.professions.tip", {name, skill_line});
				if (entry.step_cost > 0)
				{
					tip += "\n" + lang::format("charsheet.professions.tip_progress",
					                           {std::format("{:.1f}", next_point_fraction * percent_whole)});
				}
				if (!description.empty())
				{
					tip += "\n\n" + description;
				}
			}
			m_rows.push_back(row_text{
				.id = entry.profession_id,
				.internal_name = roster != nullptr ? roster->internal_name : std::to_string(entry.profession_id),
				.name = name,
				.skill_line = skill_line,
				.tip = tip,
				.fraction = fraction,
				.kind = roster != nullptr ? roster->kind : std::uint8_t{0}});
		}
		// the Primary rows first, then the Secondary; by id inside each (the wire's own order)
		std::ranges::stable_sort(m_rows, [](const row_text& a, const row_text& b)
		                         { return is_secondary(a) < is_secondary(b); });
	}

	void profession_page::rebuild_list()
	{
		const int selected = m_list.selected();
		m_list.set_item_height(m_row_height);
		m_list.set_header_metrics(heading_metrics);
		m_list.clear();
		// a heading opens each non-empty group; items keep the rows' own indices (headings are not items)
		for (std::size_t i = 0; i < m_rows.size(); ++i)
		{
			if (i == 0 || is_secondary(m_rows[i]) != is_secondary(m_rows[i - 1]))
			{
				m_list.add_header(is_secondary(m_rows[i]) ? m_secondary_heading : m_primary_heading);
			}
			m_list.add_item();
		}
		if (m_list.item_count() > 0)
		{
			m_list.set_selected(selected >= 0 && selected < m_list.item_count() ? selected : 0);
		}
	}

	void profession_page::measure(screen_context& ctx)
	{
		m_name_line = ctx.dialog_font_regular.get_line_height();
		m_label_line = ctx.dialog_font_label.get_line_height();
		const int bar_height = labelled_progress_bar_height(ctx.dialog_font_label);
		m_row_height = 2 * row_pad_y + std::max(m_name_line, bar_height);
		m_footer_height = m_unlearn.frame_size(ctx.ui_widgets[ui_widgets::buttons]).height + 2 * footer_pad;
		rebuild_list();
	}

	void profession_page::layout(const rect& area, screen_context& ctx)
	{
		bool remeasured = false;
		if (m_text_dirty || !m_label_stamp.current(ctx.dialog_font_label) || !m_name_stamp.current(ctx.dialog_font_regular))
		{
			m_name_column = 0;
			for (row_text& row : m_rows)
			{
				row.name_width = ctx.dialog_font_regular.measure_text(row.name);
				m_name_column = std::max(m_name_column, row.name_width);
			}
			m_label_stamp.take(ctx.dialog_font_label);
			m_name_stamp.take(ctx.dialog_font_regular);
			m_text_dirty = false;
			remeasured = true;
		}
		m_box = area;
		m_scroll.set_viewport(
			rect{area.x + pane_inset, area.y + pane_inset, area.width - 2 * pane_inset, area.height - 2 * pane_inset});
		const rect viewport = m_scroll.content_rect();
		m_list.layout(viewport, viewport.y + list_pad_y - m_scroll.scroll_offset());
		m_scroll.set_content_height(m_list.content_height() + 2 * list_pad_y);
		measure_groups();
		if (m_list.item_count() > 0 && (remeasured || m_list.item_rect(0).width != m_row_bar_width))
		{
			// every row shares x and width, so one bar measure serves them all (progress-bar.md); it starts past
			// the widest name
			const rect row = m_list.item_rect(0);
			m_row_bar_width = row.width;
			const int bar_x = row_pad_x + m_name_column + name_bar_gap;
			m_row_bar = measure_labelled_progress_bar(rect{bar_x, 0, std::max(0, row.width - bar_x - row_pad_x), m_row_height},
			                                          ctx.dialog_font_label);
		}
	}

	void profession_page::render(renderer& target, screen_context& ctx)
	{
		draw_pane_box(target, m_box);
		if (m_rows.empty())
		{
			rich_text::draw_centred_in(target, m_empty_paragraph, m_empty_line, rich_text::all_syntax,
			                           ctx.dialog_font_regular, m_box, empty_inset, ui_colors::panel_hint);
			return;
		}
		m_scroll.begin(target);
		for (const group_box& group : m_groups)
		{
			draw_titled_section(target, ctx.dialog_font_bold, group.secondary ? m_secondary_heading : m_primary_heading,
			                    group.box, group.band, row_pad_x);
		}
		m_list.draw_washes(target);
		for (int item = 0; item < m_list.item_count(); ++item)
		{
			if (m_list.item_visible(item))
			{
				draw_row(target, m_list.item_rect(item), m_rows[static_cast<std::size_t>(item)], ctx);
			}
		}
		m_scroll.end(target, ctx.ui_widgets[ui_widgets::content_box]);
	}

	void profession_page::measure_groups()
	{
		// each category is a boxed section: its header band down to its last row, measured with the list layout
		m_groups.clear();
		int first_item = 0;
		for (int group = 0; group < m_list.header_count(); ++group)
		{
			const bool secondary = is_secondary(m_rows[static_cast<std::size_t>(first_item)]);
			int end_item = first_item;
			while (end_item < m_list.item_count() && is_secondary(m_rows[static_cast<std::size_t>(end_item)]) == secondary)
			{
				++end_item;
			}
			const rect band = m_list.header_rect(group);
			const rect last = m_list.item_rect(end_item - 1);
			m_groups.push_back({rect{band.x, band.y, band.width, (last.y + last.height) - band.y}, band, secondary});
			first_item = end_item;
		}
	}

	void profession_page::draw_row(renderer& target, const rect& row, const row_text& text, screen_context& ctx) const
	{
		ctx.dialog_font_regular.draw_text(target, text.name, row.x + row_pad_x, row.y + (row.height - m_name_line) / 2,
		                                  ui_colors::panel_body);
		// the labelled mastery bar beside the name, moved onto this row, the skill centred inside (progress-bar.md)
		progress_bar_layout bar = m_row_bar;
		bar.track.x += row.x;
		bar.track.y += row.y;
		draw_progress_bar(target, bar, text.fraction, mastery_bar_palette, &ctx.dialog_font_label, -1.0,
		                  text.skill_line);
	}

	void profession_page::render_tooltip(renderer& target, screen_context& ctx)
	{
		if (m_hover.ready())
		{
			draw_hint_tooltip(target, ctx.dialog_font_label, m_hover.candidate(), ctx.mouse_x, ctx.mouse_y,
			                  target.ui_width(), dialog_view_height);
		}
	}

	bool profession_page::handle_event(const event& incoming, screen_context& ctx)
	{
		if (is_mouse_event(incoming) && m_scroll.handle_event(incoming))
		{
			return true;
		}
		if (incoming.type == event_type::mouse_move)
		{
			m_list.track_hover(incoming);
			return false;
		}
		const int pressed = m_list.pressed_item(incoming);
		if (pressed >= 0)
		{
			if (pressed != m_list.selected())
			{
				m_list.set_selected(pressed);
				ctx.audio.play_ui_click();
			}
			return true;
		}
		return incoming.type == event_type::key_down && m_list.handle_key(incoming);
	}

	const profession_page::row_text* profession_page::selected_row() const
	{
		const int selected = m_list.selected();
		return selected >= 0 && selected < static_cast<int>(m_rows.size()) ? &m_rows[static_cast<std::size_t>(selected)]
		                                                                    : nullptr;
	}

	void profession_page::place_unlearn(const rect& footer, sprite& buttons)
	{
		const rect size = m_unlearn.frame_size(buttons);
		m_unlearn.place(buttons, footer.x + footer.width - size.width - footer_pad,
		                footer.y + (footer.height - size.height) / 2);
		m_unlearn.set_enabled(selected_row() != nullptr);
	}

	void profession_page::render_footer(renderer& target, const rect& footer, screen_context& ctx)
	{
		draw_footer_rule(target, footer);
		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		place_unlearn(footer, buttons);
		m_unlearn.render(target, buttons, ctx.dialog_font_label, m_unlearn_label);
	}

	bool profession_page::handle_footer_event(const event& incoming, const rect& footer, screen_context& ctx)
	{
		place_unlearn(footer, ctx.ui_widgets[ui_widgets::buttons]);
		bool activated = false;
		if (!m_unlearn.handle_event(incoming, ctx.audio, activated))
		{
			return false;
		}
		const row_text* row = selected_row();
		if (activated && row != nullptr && m_on_unlearn)
		{
			m_on_unlearn(row->id);
		}
		return true;
	}

	void profession_page::update(double step_seconds)
	{
		m_scroll.update(step_seconds);
		const int hovered = m_list.hovered();
		m_hover.set_candidate(hovered >= 0 && hovered < static_cast<int>(m_rows.size())
		                          ? std::string_view{m_rows[static_cast<std::size_t>(hovered)].tip}
		                          : std::string_view{});
		m_hover.update(step_seconds);
	}

	void profession_page::cancel_press()
	{
		m_unlearn.cancel_press();
		m_scroll.cancel_press();
	}

#ifdef DEF_CLAUDE_TESTING
	void profession_page::agent_widgets(std::vector<agent_widget>& out, const rect& footer, screen_context& ctx)
	{
		for (int item = 0; item < m_list.item_count(); ++item)
		{
			if (!m_list.item_visible(item))
			{
				continue;
			}
			const row_text& row = m_rows[static_cast<std::size_t>(item)];
			// as the Skills window reports its rows: value = selected or not
			add_widget_value(out, row.internal_name, widget_kind::list_item, row.name, m_list.item_rect(item),
			                 std::string(checkbox_value(item == m_list.selected())));
		}
		place_unlearn(footer, ctx.ui_widgets[ui_widgets::buttons]);
		add_widget(out, "unlearn", widget_kind::button, m_unlearn_label, m_unlearn.bounds(), m_unlearn.enabled());
	}
#endif

} // namespace hb::client
