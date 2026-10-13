#include "skills_dialog.h"

#include "asset_ids.h"
#include "font.h"
#include "lang.h"
#include "screen.h"
#include "sound_manager.h"
#include "sprite.h"
#include "ui_colors.h"
#include "ui_controls.h" // draw_field_box - the empty icon slots
#include "ui_icons.h"

#include <algorithm>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>

namespace hb::client
{
	namespace placeholder = skills_placeholder;

	std::string skills_dialog::fill(std::string_view key, std::initializer_list<lang_value> values)
	{
		std::string text = lang::localized(key);
		for (const auto& [name, value] : values)
		{
			lang::inject(text, name, value);
		}
		return text;
	}

	int skills_dialog::percent_of(double fraction)
	{
		return static_cast<int>(fraction * progress_percent_whole + round_half);
	}

	skills_dialog::skills_dialog()
		: closable_dialog(dialog_id::skills, std::string(lang::get("skills.title")), dialog_tier::normal)
	{
		build_text();
		for (two_pane& panes : m_panes)
		{
			panes.set_style(panes_split);
			panes.set_scrollable(pane_side::left, true);
		}
		set_size(content_width, panes_height); // on_open fits the panel to its measured content
		center_in(dialog_classic_view_width, dialog_view_height);
	}

	void skills_dialog::build_text()
	{
		for (std::size_t i = 0; i < m_group_names.size(); ++i)
		{
			m_group_names[i] = lang::localized(placeholder::group_name_keys[i]);
		}

		int points = 0;
		for (const placeholder::mastery_row& row : placeholder::masteries)
		{
			const std::size_t group = static_cast<std::size_t>(row.group);
			points += row.rank;
			std::vector<tier_text> bonuses;
			for (const placeholder::rank_bonus& bonus : row.bonuses)
			{
				bonuses.push_back(tier_text{bonus.rank, fill("skills.tier_rank", {{"{rank}", std::to_string(bonus.rank)}}),
				                            lang::localized(bonus.label_key)});
			}
			m_masteries.push_back(mastery_text{
				.name = lang::localized(row.name_key),
				.group_line = fill("skills.mastery_group", {{"{group}", m_group_names[group]}}),
				.rank_line = fill("skills.rank", {{"{rank}", std::to_string(row.rank)},
				                                  {"{max}", std::to_string(placeholder::mastery_rank_max)}}),
				.next_line = fill("skills.next_point", {{"{percent}", std::to_string(percent_of(row.next_point))}}),
				.raised_by = lang::localized(row.raised_by_key),
				.bonuses = std::move(bonuses),
				.group = group,
				.fraction = static_cast<double>(row.rank) / placeholder::mastery_rank_max,
				.next_point = row.next_point});
		}
		m_points_line = fill("skills.mastery_points", {{"{points}", std::to_string(points)},
		                                               {"{cap}", std::to_string(placeholder::mastery_points_cap)}});


		for (const placeholder::skill_row& row : placeholder::skills)
		{
			const std::size_t group = static_cast<std::size_t>(row.group);
			// the requirement is met when the placeholder mastery it names has reached the rank
			bool met = false;
			for (const placeholder::mastery_row& mastery : placeholder::masteries)
			{
				if (mastery.name_key == row.requires_mastery_key)
				{
					met = mastery.rank >= row.requires_rank;
				}
			}
			m_skills.push_back(skill_text{
				.name = lang::localized(row.name_key),
				.cost_line = fill("skills.row_cost", {{"{stamina}", std::to_string(row.stamina)},
				                                      {"{seconds}", std::to_string(row.cooldown_seconds)}}),
				.group_line = fill("skills.skill_group", {{"{group}", m_group_names[group]}}),
				.description = lang::localized(row.description_key),
				.cost = fill("skills.cost_value", {{"{stamina}", std::to_string(row.stamina)}}),
				.cooldown = fill("skills.cooldown_value", {{"{seconds}", std::to_string(row.cooldown_seconds)}}),
				.requires_value = fill("skills.requires_value",
				                       {{"{mastery}", lang::localized(row.requires_mastery_key)},
				                        {"{rank}", std::to_string(row.requires_rank)}}),
				.group = group,
				.learned = row.learned,
				.requirement_met = met});
		}

		m_rank_bonuses = lang::localized("skills.rank_bonuses");
		m_not_learned = lang::localized("skills.not_learned");
		m_cost_label = lang::localized("skills.cost");
		m_cooldown_label = lang::localized("skills.cooldown");
		m_requires_label = lang::localized("skills.requires");
	}

	void skills_dialog::measure_metrics(screen_context& ctx)
	{
		m_name_line = ctx.dialog_font_regular.get_line_height();
		m_label_line = ctx.dialog_font_label.get_line_height();
		m_bold_line = ctx.dialog_font_bold.get_line_height();
		m_row_height = 2 * row_pad_y + std::max(row_icon_size, m_name_line + row_line_gap + m_label_line);
		m_footer_height = 2 * footer_pad_y + m_label_line;
		m_points_width = ctx.dialog_font_label.measure_text(m_points_line);
	}

	void skills_dialog::build_lists()
	{
		// rows follow the placeholder order, which is already grouped, so item i is data row i
		row_list& masteries = m_lists[page_index(mastery_page)];
		masteries.clear();
		masteries.set_item_height(m_row_height);
		masteries.set_header_metrics(group_sections);
		std::size_t group = m_group_names.size();
		for (const mastery_text& row : m_masteries)
		{
			if (row.group != group)
			{
				group = row.group;
				masteries.add_header(m_group_names[group]);
			}
			masteries.add_item();
		}

		row_list& skills = m_lists[page_index(skills_page)];
		skills.clear();
		skills.set_item_height(m_row_height);
		skills.set_header_metrics(group_sections);
		group = m_group_names.size();
		for (const skill_text& row : m_skills)
		{
			if (row.group != group)
			{
				group = row.group;
				skills.add_header(m_group_names[group]);
			}
			skills.add_item();
		}

		for (row_list& list : m_lists)
		{
			if (list.selected() < 0 && list.item_count() > 0)
			{
				list.set_selected(0);
			}
		}
	}

	void skills_dialog::on_open(screen_context& ctx)
	{
		measure_metrics(ctx);
		build_lists();
		set_content_size(content_width, panes_height + m_footer_height, ctx);
		center_in(ctx.target.ui_width(), dialog_view_height);
	}

	void skills_dialog::update(double step_seconds)
	{
		dialog::update(step_seconds);
		for (two_pane& panes : m_panes)
		{
			panes.update(step_seconds);
		}
	}

	void skills_dialog::clear_hover()
	{
		for (row_list& list : m_lists)
		{
			list.clear_hover();
		}
	}

	std::vector<std::string> skills_dialog::tab_labels() const
	{
		return {lang::localized("skills.tab.mastery"), lang::localized("skills.tab.skills")};
	}

	std::size_t skills_dialog::page_index(int page)
	{
		return page == skills_page ? 1 : 0;
	}

	int skills_dialog::page_content_height(int /*page*/) const
	{
		return 0; // the page never scrolls; the list pane owns its own scroll
	}

	int skills_dialog::page_footer_height(int /*page*/) const
	{
		return m_footer_height; // both pages keep the band so the panes do not jump between tabs
	}

	void skills_dialog::render_page_footer(renderer& target, int page, const rect& footer, screen_context& ctx)
	{
		if (page != mastery_page)
		{
			return;
		}
		ctx.dialog_font_label.draw_text(target, m_points_line, footer.x + footer.width - footer_pad_x - m_points_width,
		                                footer.y + footer_pad_y, ui_colors::gold_label);
	}

	void skills_dialog::layout_page(int page, const rect& area, int /*top_y*/, screen_context& /*ctx*/)
	{
		const std::size_t index = page_index(page);
		two_pane& panes = m_panes[index];
		panes.layout(area);
		row_list& list = m_lists[index];
		const rect viewport = panes.content_rect(pane_side::left);
		list.layout(viewport, viewport.y + list_pad_y - panes.scroll(pane_side::left).scroll_offset());
		panes.set_content_height(pane_side::left, list.content_height() + 2 * list_pad_y);
	}

	void skills_dialog::draw_icon_slot(renderer& target, int x, int y, int size)
	{
		draw_field_box(target, rect{x, y, size, size}, false, ui_colors::dropdown_field_fill);
	}

	void skills_dialog::render_contents(renderer& target, int page, const rect& /*area*/, screen_context& ctx)
	{
		const std::size_t index = page_index(page);
		draw_list(target, page, ctx);
		m_panes[index].draw_box(target, pane_side::right);
		const rect detail = m_panes[index].box(pane_side::right);
		if (page == mastery_page)
		{
			draw_mastery_detail(target, detail, ctx);
		}
		else
		{
			draw_skill_detail(target, detail, ctx);
		}
	}

	void skills_dialog::draw_list(renderer& target, int page, screen_context& ctx)
	{
		const std::size_t index = page_index(page);
		two_pane& panes = m_panes[index];
		const row_list& list = m_lists[index];
		panes.draw_box(target, pane_side::left);
		panes.begin(target, pane_side::left);
		list.draw_washes(target);
		const int text_inset = row_pad_x + group_icon_size + group_icon_gap;
		list.draw_headers(target, ctx.dialog_font_label, section_ink::plain, text_inset);
		for (int h = 0; h < list.header_count(); ++h)
		{
			const rect band = list.header_rect(h);
			// the slot tops the heading band; a label line shorter than the slot would centre it above the band
			draw_icon_slot(target, band.x + row_pad_x, band.y + std::max(0, (m_label_line - group_icon_size) / 2),
			               group_icon_size);
		}
		for (int item = 0; item < list.item_count(); ++item)
		{
			if (!list.item_visible(item))
			{
				continue;
			}
			const rect row = list.item_rect(item);
			if (page == mastery_page)
			{
				draw_mastery_row(target, row, m_masteries[static_cast<std::size_t>(item)], ctx);
			}
			else
			{
				draw_skill_row(target, row, m_skills[static_cast<std::size_t>(item)], ctx);
			}
		}
		panes.end(target, pane_side::left, ctx.ui_widgets[ui_widgets::content_box]);
	}

	void skills_dialog::draw_mastery_row(renderer& target, const rect& row, const mastery_text& text,
	                                     screen_context& ctx) const
	{
		draw_icon_slot(target, row.x + row_pad_x, row.y + (row.height - row_icon_size) / 2, row_icon_size);
		const int text_x = row.x + row_pad_x + row_icon_size + row_icon_gap;
		const int text_right = row.x + row.width - row_pad_x;
		const int name_y = row.y + (row.height - (m_name_line + row_line_gap + m_label_line)) / 2;
		ctx.dialog_font_regular.draw_text(target, text.name, text_x, name_y, ui_colors::panel_body);
		// the percent takes its own column centred on the whole row (the mockup); the track sits under the name
		progress_bar_layout bar = measure_progress_bar(rect{text_x, row.y, text_right - text_x, row.height},
		                                               progress_bar_size::normal, &ctx.dialog_font_label);
		bar.track.y = name_y + m_name_line + row_line_gap + (m_label_line - bar.track.height) / 2;
		draw_progress_bar(target, bar, text.fraction, mastery_bar_palette, &ctx.dialog_font_label);
	}

	void skills_dialog::draw_skill_row(renderer& target, const rect& row, const skill_text& text,
	                                   screen_context& ctx) const
	{
		// an unlearned skill is dimmed and carries the lock at its right
		const color& name_ink = text.learned ? ui_colors::panel_body : ui_colors::checkbox_ink_disabled;
		const color& sub_ink = text.learned ? ui_colors::panel_hint : ui_colors::checkbox_ink_disabled;
		draw_icon_slot(target, row.x + row_pad_x, row.y + (row.height - row_icon_size) / 2, row_icon_size);
		const int text_x = row.x + row_pad_x + row_icon_size + row_icon_gap;
		const int name_y = row.y + (row.height - (m_name_line + row_line_gap + m_label_line)) / 2;
		ctx.dialog_font_regular.draw_text(target, text.name, text_x, name_y, name_ink);
		ctx.dialog_font_label.draw_text(target, text.cost_line, text_x, name_y + m_name_line + row_line_gap, sub_ink);
		if (!text.learned)
		{
			font& icons = ctx.dialog_font_icon;
			const int lock_x = row.x + row.width - lock_gap - icons.measure_icon(ui_icons::lock);
			icons.draw_icon(target, ui_icons::lock, lock_x, row.y + (row.height - icons.get_line_height()) / 2,
			                ui_colors::checkbox_ink_disabled);
		}
	}

	int skills_dialog::draw_detail_pair(renderer& target, font& face, int x, int y, int width, const std::string& label,
	                                    const std::string& value, const color& value_ink) const
	{
		face.draw_text(target, label, x, y, ui_colors::panel_hint);
		face.draw_text(target, value, x + width - face.measure_text(value), y, value_ink);
		return y + face.get_line_height();
	}

	void skills_dialog::draw_mastery_detail(renderer& target, const rect& box, screen_context& ctx)
	{
		const int selected = m_lists[page_index(mastery_page)].selected();
		if (selected < 0)
		{
			return;
		}
		const mastery_text& text = m_masteries[static_cast<std::size_t>(selected)];
		const int x = box.x + detail_pad;
		const int width = box.width - 2 * detail_pad;
		int y = box.y + detail_pad;

		// the large icon, with the name, group, rank and next-point lines beside it
		draw_icon_slot(target, x, y, detail_icon_size);
		const int text_x = x + detail_icon_size + detail_text_gap;
		int line_y = y;
		ctx.dialog_font_bold.draw_text(target, text.name, text_x, line_y, ui_colors::gold_title);
		line_y += m_bold_line;
		ctx.dialog_font_label.draw_text(target, text.group_line, text_x, line_y, ui_colors::panel_hint);
		line_y += m_label_line;
		ctx.dialog_font_regular.draw_text(target, text.rank_line, text_x, line_y, ui_colors::panel_body);
		line_y += m_name_line;
		ctx.dialog_font_label.draw_text(target, text.next_line, text_x, line_y, ui_colors::panel_hint);
		y += detail_icon_size + detail_gap;

		// the thick bar, with the next-point line along its bottom
		const int thick = progress_bar_height(progress_bar_size::thick);
		const progress_bar_layout bar = measure_progress_bar(rect{x, y, width, thick}, progress_bar_size::thick);
		draw_progress_bar(target, bar, text.fraction, mastery_bar_palette, nullptr, text.next_point);
		y += thick + detail_gap;

		// the rank bonuses, when this mastery has any
		if (!text.bonuses.empty())
		{
			y = draw_rank_bonuses(target, text, x, y, width, ctx);
		}

		// how the mastery rises, wrapped to the pane
		const rich_text::faces faces{ctx.dialog_font_label, &ctx.dialog_font_bold};
		const rich_text::block& laid = m_detail_paragraph.layout(text.raised_by, {}, rich_text::all_syntax, faces, width);
		rich_text::draw(target, laid, faces, x, width, static_cast<float>(y), rich_text::align::left,
		                ui_colors::panel_hint, rich_text::no_shadow, full_opacity);
	}

	int skills_dialog::draw_rank_bonuses(renderer& target, const mastery_text& text, int x, int y, int width,
	                                     screen_context& ctx) const
	{
		// reached bonuses in body ink, unreached ones dimmed behind the lock
		draw_section_header(target, ctx.dialog_font_label, m_rank_bonuses, x, y, width, group_sections,
		                    section_ink::plain);
		y += group_sections.heading_h;
		font& icons = ctx.dialog_font_icon;
		const int lock_w = icons.measure_icon(ui_icons::lock);
		const int rank = static_cast<int>(text.fraction * placeholder::mastery_rank_max + round_half);
		for (const tier_text& tier : text.bonuses)
		{
			const bool reached = rank >= tier.rank;
			const color& ink = reached ? ui_colors::panel_body : ui_colors::checkbox_ink_disabled;
			if (!reached)
			{
				icons.draw_icon(target, ui_icons::lock, x, y + (m_label_line - icons.get_line_height()) / 2, ink);
			}
			const int rank_x = x + lock_w + lock_gap;
			ctx.dialog_font_label.draw_text(target, tier.rank_label, rank_x, y, ink);
			ctx.dialog_font_label.draw_text(target, tier.label, rank_x + tier_rank_column, y, ink);
			y += m_label_line;
		}
		return y + detail_gap;
	}

	void skills_dialog::draw_skill_detail(renderer& target, const rect& box, screen_context& ctx)
	{
		const int selected = m_lists[page_index(skills_page)].selected();
		if (selected < 0)
		{
			return;
		}
		const skill_text& text = m_skills[static_cast<std::size_t>(selected)];
		const int x = box.x + detail_pad;
		const int width = box.width - 2 * detail_pad;
		int y = box.y + detail_pad;

		draw_icon_slot(target, x, y, detail_icon_size);
		const int text_x = x + detail_icon_size + detail_text_gap;
		int line_y = y;
		ctx.dialog_font_bold.draw_text(target, text.name, text_x, line_y, ui_colors::gold_title);
		line_y += m_bold_line;
		ctx.dialog_font_label.draw_text(target, text.group_line, text_x, line_y, ui_colors::panel_hint);
		line_y += m_label_line;
		if (!text.learned)
		{
			font& icons = ctx.dialog_font_icon;
			icons.draw_icon(target, ui_icons::lock, text_x, line_y + (m_label_line - icons.get_line_height()) / 2,
			                ui_colors::checkbox_ink_disabled);
			ctx.dialog_font_label.draw_text(target, m_not_learned,
			                                text_x + icons.measure_icon(ui_icons::lock) + lock_gap, line_y,
			                                ui_colors::checkbox_ink_disabled);
		}
		y += detail_icon_size + detail_gap;

		const rich_text::faces faces{ctx.dialog_font_regular, &ctx.dialog_font_bold};
		const rich_text::block& laid =
			m_detail_paragraph.layout(text.description, {}, rich_text::all_syntax, faces, width);
		rich_text::draw(target, laid, faces, x, width, static_cast<float>(y), rich_text::align::left,
		                ui_colors::panel_body, rich_text::no_shadow, full_opacity);
		y += laid.height + detail_gap;

		font& label = ctx.dialog_font_label;
		y = draw_detail_pair(target, label, x, y, width, m_cost_label, text.cost, ui_colors::panel_body);
		y = draw_detail_pair(target, label, x, y, width, m_cooldown_label, text.cooldown, ui_colors::panel_body);
		draw_detail_pair(target, label, x, y, width, m_requires_label, text.requires_value,
		                 text.requirement_met ? ui_colors::panel_body : ui_colors::requirement_unmet);
	}

	bool skills_dialog::handle_page_event(const event& incoming, int page, screen_context& ctx)
	{
		const std::size_t index = page_index(page);
		row_list& list = m_lists[index];
		if (is_mouse_event(incoming) && m_panes[index].handle_event(incoming))
		{
			return true;
		}
		if (incoming.type == event_type::mouse_move)
		{
			list.track_hover(incoming);
			return false;
		}
		const int pressed = list.pressed_item(incoming);
		if (pressed >= 0)
		{
			if (pressed != list.selected())
			{
				list.set_selected(pressed);
				ctx.audio.play_ui_click();
			}
			return true;
		}
		return incoming.type == event_type::key_down && list.handle_key(incoming);
	}

#ifdef DEF_CLAUDE_TESTING
	void skills_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& /*ctx*/)
	{
		const int page = active_page();
		const row_list& list = m_lists[page_index(page)];
		for (int item = 0; item < list.item_count(); ++item)
		{
			if (!list.item_visible(item))
			{
				continue;
			}
			const std::size_t row = static_cast<std::size_t>(item);
			const std::string_view key = page == mastery_page ? placeholder::masteries[row].name_key
			                                                  : placeholder::skills[row].name_key;
			const std::string& label = page == mastery_page ? m_masteries[row].name : m_skills[row].name;
			// state: selected, plus "locked" on an unlearned skill, so a script can assert both without a screenshot
			std::string state = std::string(checkbox_value(item == list.selected()));
			if (page == skills_page && !m_skills[row].learned)
			{
				state += ",locked";
			}
			add_widget_value(out, std::string(key), widget_kind::list_item, label, list.item_rect(item), state);
		}
	}
#endif

} // namespace hb::client
