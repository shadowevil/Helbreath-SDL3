#include "skills_dialog.h"

#include "asset_ids.h"
#include "content_box.h"
#include "content_cache.h"
#include "font.h"
#include "font_cache.h"
#include "graphics_settings.h" // effective_ui_scale
#include "panel.h" // draw_dashed_outline
#include "lang.h"
#include "shared/util/log.h"
#include "screen.h"
#include "sound_manager.h"
#include "spell_text.h" // element_name - the element-resist "raised by" line
#include "sprite.h"
#include "ui_badges.h" // draw_chip - the PLACEHOLDER stamp
#include "ui_colors.h"
#include "ui_controls.h" // draw_field_box - the empty icon slots
#include "ui_icons.h"
#include "world_assets.h" // the icon sheet, loaded once per session

#include <algorithm>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>

namespace hb::client
{
	namespace placeholder = skills_placeholder;
	namespace net = hb::shared::net;

	std::string skills_dialog::fill(std::string_view key, std::initializer_list<lang_value> values)
	{
		std::string text = lang::localized(key);
		for (const auto& [name, value] : values)
		{
			lang::inject(text, name, value);
		}
		return text;
	}

	skills_dialog::skills_dialog()
		: closable_dialog(dialog_id::skills, std::string(lang::get("skills.title")), dialog_tier::normal)
	{
		build_static_text();
		for (two_pane& panes : m_panes)
		{
			panes.set_style(panes_split);
			panes.set_scrollable(pane_side::left, true);
		}
		set_size(content_width, panes_height); // on_open fits the panel to its measured content
		center_in(dialog_classic_view_width, dialog_view_height);
	}

	void skills_dialog::build_static_text()
	{
		for (std::size_t i = 0; i < m_group_names.size(); ++i)
		{
			m_group_names[i] = lang::localized(mastery_display::group_name_keys[i]);
		}
		m_rank_bonuses = lang::localized("skills.rank_bonuses");
		m_draft_title = lang::localized("skills.placeholder.detail_title");
		m_draft_line = lang::localized("skills.placeholder.detail_line");
		m_stamp_text = lang::localized("skills.placeholder.stamp");
	}

	void skills_dialog::set_masteries(const content_cache& content,
	                                  const std::vector<net::character_mastery_entry>& held, std::uint64_t stamp)
	{
		if (stamp == m_source_stamp)
		{
			return;
		}
		m_source_stamp = stamp;
		build_static_text(); // client strings follow a locale change made while the window is open
		build_mastery_text(content, held);
		build_skill_text();
		m_text_dirty = true;
		if (m_row_height > 0)
		{
			build_lists(); // opened already; before on_open the lists are built there
		}
	}

	void skills_dialog::build_mastery_text(const content_cache& content,
	                                       const std::vector<net::character_mastery_entry>& held)
	{
		// the roster arrives sorted by (sort_order, id); rows are grouped stably so each heading appears once
		std::vector<const net::mastery_cache_row*> rows;
		for (const net::mastery_cache_row& row : content.masteries())
		{
			if (row.mastery_group < mastery_display::group_count)
			{
				rows.push_back(&row);
			}
		}
		std::stable_sort(rows.begin(), rows.end(), [](const net::mastery_cache_row* a, const net::mastery_cache_row* b)
		                 { return a->mastery_group < b->mastery_group; });

		const content_localization& loc = content.localization();
		constexpr std::string_view mastery_namespace = mastery_display::loc_namespace;
		m_masteries.clear();
		int points = 0;
		for (const net::mastery_cache_row* row : rows)
		{
			int rank = 0;
			for (const net::character_mastery_entry& entry : held)
			{
				if (entry.mastery_id == row->id)
				{
					rank = entry.mastery;
				}
			}
			points += rank;
			const std::size_t group = row->mastery_group;
			std::vector<tier_text> bonuses;
			for (const net::mastery_bonus_cache_row& bonus : row->bonuses)
			{
				const std::string kind = std::to_string(bonus.bonus_kind);
				bonuses.push_back(tier_text{bonus.rank,
				                            fill("skills.tier_rank", {{"{rank}", std::to_string(bonus.rank)}}),
				                            loc.resolve(mastery_bonus_namespace, kind, label_field, kind)});
			}
			std::string raised_by;
			if (row->gain_type < mastery_display::gain_type_count)
			{
				const std::string element =
					row->element != net::mastery_no_element
						? spell_text::element_name(static_cast<hb::shared::game::damage_element>(row->element))
						: std::string();
				raised_by = fill(mastery_display::raised_by_keys[row->gain_type], {{"{element}", element}});
			}
			m_masteries.push_back(mastery_text{
				.internal_name = row->internal_name,
				.name = loc.resolve(mastery_namespace, row->internal_name, name_field, row->internal_name),
				.group_line = fill("skills.mastery_group", {{"{group}", m_group_names[group]}}),
				.rank_line = fill("skills.rank", {{"{rank}", std::to_string(rank)},
				                                  {"{max}", std::to_string(net::mastery_max)}}),
				.description = loc.resolve(mastery_namespace, row->internal_name, description_field,
				                           hb::shared::game::localization::key(mastery_namespace, row->internal_name,
				                                                               description_field)),
				.raised_by = std::move(raised_by),
				.bonuses = std::move(bonuses),
				.icon = mastery_display::icon_of(row->internal_name),
				.group = group,
				.rank = rank,
				.fraction = static_cast<double>(rank) / net::mastery_max});
		}
		m_points_line = fill("skills.mastery_points", {{"{points}", std::to_string(points)},
		                                               {"{cap}", std::to_string(mastery_display::mastery_points_cap)}});
	}

	void skills_dialog::build_skill_text()
	{
		m_skills.clear();
		int number = 0;
		for (const placeholder::skill_row& row : placeholder::skills)
		{
			++number;
			m_skills.push_back(skill_text{
				.name = fill("skills.placeholder.name", {{std::string(number_token), std::to_string(number)}}),
				.cost_line = lang::localized("skills.placeholder.cost_line"),
				.group = static_cast<std::size_t>(row.group)});
		}
	}

	void skills_dialog::measure_metrics(screen_context& ctx)
	{
		m_name_line = ctx.dialog_font_regular.get_line_height();
		m_label_line = ctx.dialog_font_label.get_line_height();
		m_bold_line = ctx.dialog_font_bold.get_line_height();
		m_row_height = 2 * row_pad_y + std::max(row_icon_size, m_name_line + row_line_gap + m_label_line);
		// the draft rows draw their name in the script face, so that face (at the density it draws at) sizes them
		m_draft_name_line =
			ctx.fonts.at(font_face::fancy, draft_name_height, effective_ui_scale(ctx.graphics.ui_scale)).get_line_height();
		m_skill_row_height = 2 * row_pad_y + m_draft_name_line + row_line_gap + m_label_line;
		m_footer_height = 2 * footer_pad_y + m_label_line;
	}

	void skills_dialog::build_lists()
	{
		// rows are already grouped (build_mastery_text, the placeholder order), so item i is data row i; a rebuild
		// keeps the selection where it still fits
		std::array<int, page_count> selected{};
		for (std::size_t i = 0; i < page_count; ++i)
		{
			selected[i] = m_lists[i].selected();
		}
		row_list& masteries = m_lists[page_index(mastery_page)];
		masteries.clear();
		for (std::vector<mastery_icons::frame>& icons : m_header_icons)
		{
			icons.clear();
		}
		masteries.set_item_height(m_row_height);
		masteries.set_header_metrics(group_sections);
		std::size_t group = m_group_names.size();
		for (const mastery_text& row : m_masteries)
		{
			if (row.group != group)
			{
				group = row.group;
				masteries.add_header(m_group_names[group]);
				m_header_icons[page_index(mastery_page)].push_back(mastery_display::group_icons[group]);
			}
			masteries.add_item();
		}

		row_list& skills = m_lists[page_index(skills_page)];
		skills.clear();
		skills.set_item_height(m_skill_row_height);
		skills.set_header_metrics(group_sections);
		group = m_group_names.size();
		for (const skill_text& row : m_skills)
		{
			if (row.group != group)
			{
				group = row.group;
				skills.add_header(m_group_names[group]);
				m_header_icons[page_index(skills_page)].push_back(mastery_display::group_icons[group]);
			}
			skills.add_item();
		}

		for (std::size_t i = 0; i < page_count; ++i)
		{
			row_list& list = m_lists[i];
			if (list.item_count() > 0)
			{
				list.set_selected(selected[i] >= 0 && selected[i] < list.item_count() ? selected[i] : 0);
			}
		}
	}

	void skills_dialog::load_icons(screen_context& ctx)
	{
		sprite_collection& sheet = ctx.world.mastery_icon_sheet;
		if (sheet.slot_count() > 0 || ctx.world.mastery_icons_tried)
		{
			return;
		}
		ctx.world.mastery_icons_tried = true;
		if (!sheet.load_sharp_group(ctx.target, ctx.archives, mastery_icons::sheet_group, 0, mastery_icons::bake_density,
		                            ctx.resampler, nullptr))
		{
			log::warning("skills: {} failed to load - the icon slots draw empty", mastery_icons::sheet_group);
		}
	}

	void skills_dialog::on_open(screen_context& ctx)
	{
		load_icons(ctx);
		measure_metrics(ctx);
		build_lists();
		set_content_size(content_width, panes_height + m_footer_height, ctx);
		allow_fit_down_to(panel().height - (panes_height - fit_min_panes_height)); // HB-0626: the list pane scrolls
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

	void skills_dialog::layout_page(int page, const rect& area, int /*top_y*/, screen_context& ctx)
	{
		if (m_text_dirty || !m_text_stamp.current(ctx.dialog_font_label) ||
		    !m_text_bold_stamp.current(ctx.dialog_font_label_bold))
		{
			measure_text(ctx);
			m_text_stamp.take(ctx.dialog_font_label);
			m_text_bold_stamp.take(ctx.dialog_font_label_bold);
			m_text_dirty = false;
		}
		const std::size_t index = page_index(page);
		two_pane& panes = m_panes[index];
		panes.layout(area);
		row_list& list = m_lists[index];
		const rect viewport = panes.content_rect(pane_side::left);
		list.layout(viewport, viewport.y + list_pad_y - panes.scroll(pane_side::left).scroll_offset());
		panes.set_content_height(pane_side::left, list.content_height() + 2 * list_pad_y);
		if (page == mastery_page && list.item_count() > 0 && list.item_rect(0).width != m_row_bar_width)
		{
			// every row shares x and width, so one bar measure serves them all
			const rect row = list.item_rect(0);
			m_row_bar_width = row.width;
			const int text_x = row_pad_x + row_icon_size + row_icon_gap;
			m_row_bar = measure_progress_bar(rect{text_x, 0, row.width - row_pad_x - text_x, m_row_height},
			                                 progress_bar_size::normal, &ctx.dialog_font_label);
		}
	}

	void skills_dialog::measure_text(screen_context& ctx)
	{
		m_points_width = ctx.dialog_font_label.measure_text(m_points_line);
		m_stamp_width = ctx.dialog_font_label_bold.measure_text(m_stamp_text);
		m_stamp_line = ctx.dialog_font_label_bold.get_line_height();
	}

	void skills_dialog::draw_icon_slot(renderer& target, int x, int y, int size)
	{
		draw_field_box(target, rect{x, y, size, size}, false, ui_colors::dropdown_field_fill);
	}

	void skills_dialog::draw_icon(renderer& target, mastery_icons::frame icon, int x, int y, int size,
	                              screen_context& ctx)
	{
		sprite* sheet = ctx.world.mastery_icon_sheet.find(0);
		if (icon == mastery_icons::none || sheet == nullptr || sheet->is_empty() || icon >= sheet->get_frame_count())
		{
			draw_icon_slot(target, x, y, size);
			return;
		}
		// scale-ok: load_sharp_group puts the sheet in sharp mode, so this resamples Lanczos-3 on the CPU; the shared
		// loader's LINEAR GPU texture is only the fallback when a sharp draw declines (as for status_icons)
		sheet->draw_scaled(target, icon, rect{x, y, size, size});
	}

	void skills_dialog::render_contents(renderer& target, int page, const rect& area, screen_context& ctx)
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
			const int text_bottom = draw_skill_detail(target, detail, ctx);
			draw_placeholder_stamp(target, detail, text_bottom, ctx);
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
			const std::vector<mastery_icons::frame>& icons = m_header_icons[index];
			const std::size_t slot = static_cast<std::size_t>(h);
			draw_icon(target, slot < icons.size() ? icons[slot] : mastery_icons::none, band.x + row_pad_x,
			          band.y + std::max(0, (m_label_line - group_icon_size) / 2), group_icon_size, ctx);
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
		draw_icon(target, text.icon, row.x + row_pad_x, row.y + (row.height - row_icon_size) / 2, row_icon_size, ctx);
		const int text_x = row.x + row_pad_x + row_icon_size + row_icon_gap;
		const int name_y = row.y + (row.height - (m_name_line + row_line_gap + m_label_line)) / 2;
		ctx.dialog_font_regular.draw_text(target, text.name, text_x, name_y, ui_colors::panel_body);
		// the percent takes its own column centred on the whole row (the mockup); the track sits under the name
		progress_bar_layout bar = m_row_bar;
		bar.track.x += row.x;
		bar.readout_right += row.x;
		bar.readout_y += row.y;
		bar.track.y = name_y + m_name_line + row_line_gap + (m_label_line - bar.track.height) / 2;
		draw_progress_bar(target, bar, text.fraction, mastery_bar_palette, &ctx.dialog_font_label);
	}

	void skills_dialog::draw_skill_row(renderer& target, const rect& row, const skill_text& text,
	                                   screen_context& ctx) const
	{
		// a draft: a dashed 1px border, the script face and muted ink, no art (HB-0534)
		draw_dashed_outline(target, rect{row.x + draft_row_inset, row.y + draft_row_inset,
		                                 row.width - 2 * draft_row_inset, row.height - 2 * draft_row_inset},
		                    ui_colors::checkbox_ink_disabled, draft_dash_px, draft_gap_px);
		// fetched at draw: an at() face may be evicted between frames, so it is never held (font_cache.h)
		font& script = ctx.fonts.at(font_face::fancy, draft_name_height, effective_ui_scale(ctx.graphics.ui_scale));
		const int text_x = row.x + row_pad_x + draft_row_inset;
		const int name_y = row.y + (row.height - (m_draft_name_line + row_line_gap + m_label_line)) / 2;
		script.draw_text(target, text.name, text_x, name_y, ui_colors::panel_hint);
		ctx.dialog_font_label.draw_text(target, text.cost_line, text_x, name_y + m_draft_name_line + row_line_gap,
		                                ui_colors::checkbox_ink_disabled);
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

		// the large icon, with the name, group and rank lines beside it
		draw_icon(target, text.icon, x, y, detail_icon_size, ctx);
		const int text_x = x + detail_icon_size + detail_text_gap;
		int line_y = y;
		ctx.dialog_font_bold.draw_text(target, text.name, text_x, line_y, ui_colors::gold_title);
		line_y += m_bold_line;
		ctx.dialog_font_label.draw_text(target, text.group_line, text_x, line_y, ui_colors::panel_hint);
		line_y += m_label_line;
		ctx.dialog_font_regular.draw_text(target, text.rank_line, text_x, line_y, ui_colors::panel_body);
		y += detail_icon_size + detail_gap;

		// the thick bar
		const int thick = progress_bar_height(progress_bar_size::thick);
		const progress_bar_layout bar = measure_progress_bar(rect{x, y, width, thick}, progress_bar_size::thick);
		draw_progress_bar(target, bar, text.fraction, mastery_bar_palette, nullptr);
		y += thick + detail_gap;

		// the rank bonuses, when this mastery has any
		if (!text.bonuses.empty())
		{
			y = draw_rank_bonuses(target, text, x, y, width, ctx);
		}

		// the server's description, then how the mastery rises, each wrapped to the pane
		const rich_text::faces body{ctx.dialog_font_regular, &ctx.dialog_font_bold};
		const rich_text::block& described =
			m_detail_paragraph.layout(text.description, {}, rich_text::all_syntax, body, width);
		rich_text::draw(target, described, body, x, width, static_cast<float>(y), rich_text::align::left,
		                ui_colors::panel_body, ui_colors::no_shadow, full_opacity);
		y += described.height + detail_gap;
		if (text.raised_by.empty())
		{
			return;
		}
		const rich_text::faces hint{ctx.dialog_font_label, &ctx.dialog_font_bold};
		const rich_text::block& laid =
			m_raised_by_paragraph.layout(text.raised_by, {}, rich_text::all_syntax, hint, width);
		rich_text::draw(target, laid, hint, x, width, static_cast<float>(y), rich_text::align::left,
		                ui_colors::panel_hint, ui_colors::no_shadow, full_opacity);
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
		const int rank = text.rank;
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

	int skills_dialog::draw_skill_detail(renderer& target, const rect& box, screen_context& ctx)
	{
		// every placeholder row reads the same: a title and one line, no cost, cooldown or requirement (HB-0534)
		const int x = box.x + detail_pad;
		const int width = box.width - 2 * detail_pad;
		int y = box.y + detail_pad;
		ctx.dialog_font_bold.draw_text(target, m_draft_title, x, y, ui_colors::gold_title);
		y += m_bold_line + detail_gap;
		const rich_text::faces faces{ctx.dialog_font_regular, &ctx.dialog_font_bold};
		const rich_text::block& laid = m_detail_paragraph.layout(m_draft_line, {}, rich_text::all_syntax, faces, width);
		rich_text::draw(target, laid, faces, x, width, static_cast<float>(y), rich_text::align::left,
		                ui_colors::panel_hint, ui_colors::no_shadow, full_opacity);
		return y + laid.height;
	}

	// The stamp sits in the detail pane's bottom-right corner (above the footer, which the pane never reaches) and is
	// skipped when the pane is too short to clear the text.
	void skills_dialog::draw_placeholder_stamp(renderer& target, const rect& area, int text_bottom,
	                                           screen_context& ctx) const
	{
		// the kit's outline chip, in the unmet-requirement red, sized to the bold label face
		const chip_metrics metrics{.pad_x = stamp_pad_x, .height = m_stamp_line + 2 * stamp_pad_y};
		const int width = m_stamp_width + 2 * (metrics.pad_x + metrics.border);
		const rect mark{area.x + area.width - stamp_margin - width, area.y + area.height - stamp_margin - metrics.height,
		                width, metrics.height};
		if (mark.y < text_bottom + stamp_margin)
		{
			return;
		}
		draw_chip(target, ctx.dialog_font_label_bold, mark, m_stamp_text, ui_colors::requirement_unmet,
		          chip_look::outline, false, metrics);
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
			const std::string key = page == mastery_page ? m_masteries[row].internal_name
			                                              : std::string(skill_widget_prefix) + std::to_string(row + 1);
			const std::string& label = page == mastery_page ? m_masteries[row].name : m_skills[row].name;
			add_widget_value(out, key, widget_kind::list_item, label, list.item_rect(item),
			                 std::string(checkbox_value(item == list.selected())));
		}
	}
#endif

} // namespace hb::client
