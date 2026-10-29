#include "cooking_dialog.h"

#include "ui_slots.h" // ui_widgets frames (kit buttons, steppers)
#include "font.h"
#include "lang.h"
#include "renderer.h"
#include "screen.h" // screen_context
#include "sprite.h"
#include "ui_colors.h"
#include "ui_item_row.h" // draw_item_row_icon

#include "shared/game/profession.h" // the success chance, the server's own curve

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <utility>

namespace hb::client
{

	cooking_dialog::cooking_dialog(std::string title, font& field_font, cooking_station_view& view,
	                               cooking_dialog_actions actions)
		: dialog(dialog_id::cooking_station, std::move(title), dialog_tier::normal), m_view(view),
		  m_actions(std::move(actions)), m_count(field_font)
	{
		m_count.set_range(count_min, count_max);
		m_count.set_value(count_min);
		set_size(min_content_width, max_content_height);
		m_rows.set_item_height(card_height, card_gap);
		m_rows.set_items(static_cast<int>(m_view.recipes.size()));
		// the first recipe the caller can cook, else the first one
		for (std::size_t i = 0; i < m_view.recipes.size(); ++i)
		{
			if (recipe_available(m_view.recipes[i]))
			{
				m_rows.set_selected(static_cast<int>(i));
				break;
			}
		}
		if (m_rows.selected() == no_recipe && !m_view.recipes.empty())
		{
			m_rows.set_selected(0);
		}
	}

	void cooking_dialog::on_open(screen_context& ctx)
	{
		const int button_h = m_cook.frame_size().height;
		const int bottom_row_w = kit_button::row_width(action_row(), button_gap);
		m_content_w = std::max(min_content_width, bottom_row_w + 2 * footer_band_pad);
		const int count = static_cast<int>(m_view.recipes.size());
		const int list_h = content_pad + count * (card_height + card_gap) + content_pad;
		const int bar_h = labelled_progress_bar_height(ctx.dialog_font_label);
		m_footer_h = footer_band_pad + ctx.dialog_font_label.get_line_height() + footer_row_gap + bar_h + footer_row_gap
		             + field_h + footer_row_gap + bar_h + footer_row_gap + button_h + footer_band_pad;
		m_content_h = std::max(list_h, ctx.dialog_font_regular.get_line_height() + 2 * content_pad);
		set_content_size(m_content_w, std::min(m_content_h, max_content_height) + m_footer_h, ctx);
		center_in_window(ctx);
	}

	void cooking_dialog::dismiss()
	{
		if (m_close_requested)
		{
			return; // already asked; object_dialog_end closes the window
		}
		m_close_requested = true;
		if (m_actions.close)
		{
			m_actions.close();
		}
		else
		{
			request_close();
		}
	}

	int cooking_dialog::page_content_height(int /*page*/) const
	{
		return m_content_h;
	}

	int cooking_dialog::page_footer_height(int /*page*/) const
	{
		return m_footer_h;
	}

	std::span<kit_button* const> cooking_dialog::action_row()
	{
		return std::span<kit_button* const>(m_action_row).first(m_view.owner ? m_action_row.size() : m_action_row.size() - 1);
	}

	int cooking_dialog::held_of(const cooking_ingredient& input) const
	{
		const auto held = m_view.held.find(static_cast<std::uint32_t>(input.item.item_id));
		return held != m_view.held.end() ? held->second : 0;
	}

	void cooking_dialog::refresh_card_text(screen_context& ctx)
	{
		font& label = ctx.dialog_font_label;
		const int label_height = label.get_line_height();
		const bool rebuild_all = m_card_text.size() != m_view.recipes.size() || m_cached_skill != m_view.skill
		                         || m_cached_label_height != label_height;
		if (rebuild_all)
		{
			m_card_text.assign(m_view.recipes.size(), card_text{});
			m_cached_skill = m_view.skill;
			m_cached_label_height = label_height;
		}
		for (std::size_t i = 0; i < m_view.recipes.size(); ++i)
		{
			const cooking_recipe_row& recipe = m_view.recipes[i];
			card_text& text = m_card_text[i];
			if (rebuild_all && m_view.skill < recipe.required_skill)
			{
				text.requires_text = lang::format("cooking.requires_skill",
				                                  {m_view.skill_name, std::to_string(recipe.required_skill)});
			}
			bool changed = text.haves.size() != recipe.inputs.size();
			text.haves.resize(recipe.inputs.size(), unbuilt);
			for (std::size_t k = 0; k < recipe.inputs.size(); ++k)
			{
				const int have = held_of(recipe.inputs[k]);
				changed = changed || text.haves[k] != have;
				text.haves[k] = have;
			}
			if (!changed)
			{
				continue;
			}
			text.inputs_markup.clear();
			text.input_texts.clear();
			for (std::size_t k = 0; k < recipe.inputs.size(); ++k)
			{
				const int have = text.haves[k];
				if (k > 0)
				{
					text.inputs_markup += input_separator;
				}
				text.inputs_markup += rich_text::ink_open(have >= recipe.inputs[k].need ? ui_colors::panel_body
				                                                                         : ui_colors::status_feed_warning);
				text.inputs_markup += "{" + std::to_string(k) + "}";
				text.inputs_markup += rich_text::ink_close;
				text.input_texts.push_back(lang::format(
					"cooking.input_line",
					{recipe.inputs[k].name, std::to_string(have), std::to_string(recipe.inputs[k].need)}));
			}
		}
	}

	int cooking_dialog::craftable(const cooking_recipe_row& recipe) const
	{
		int units = std::numeric_limits<int>::max();
		for (const cooking_ingredient& input : recipe.inputs)
		{
			units = std::min(units, held_of(input) / std::max<int>(1, input.need));
		}
		return recipe.inputs.empty() ? 0 : units;
	}

	bool cooking_dialog::recipe_available(const cooking_recipe_row& recipe) const
	{
		return m_view.skill >= recipe.required_skill && craftable(recipe) > 0;
	}

	const cooking_recipe_row* cooking_dialog::selected_recipe() const
	{
		const int selected = m_rows.selected();
		return selected >= 0 && static_cast<std::size_t>(selected) < m_view.recipes.size()
		           ? &m_view.recipes[static_cast<std::size_t>(selected)]
		           : nullptr;
	}

	void cooking_dialog::press_cook()
	{
		const cooking_recipe_row* recipe = selected_recipe();
		if (recipe == nullptr || m_view.cooking || m_view.skill < recipe->required_skill || !m_actions.cook)
		{
			return;
		}
		m_actions.cook(recipe->recipe_id, m_count.value());
	}

	void cooking_dialog::press_cancel()
	{
		if (m_view.cooking)
		{
			if (m_actions.cancel_cook)
			{
				m_actions.cancel_cook();
			}
			return;
		}
		dismiss();
	}

	void cooking_dialog::layout_page(int /*page*/, const rect& area, int top_y, screen_context& /*ctx*/)
	{
		m_page_top = top_y;
		// the first card sits content_pad down; each card carries its card_gap above
		m_rows.layout(rect{area.x + content_pad, area.y, area.width - 2 * content_pad, area.height},
		              top_y + content_pad - card_gap);
	}

	void cooking_dialog::render_contents(renderer& target, int /*page*/, const rect& area, screen_context& ctx)
	{
		font& bold = ctx.dialog_font_bold;
		font& label = ctx.dialog_font_label;
		if (m_view.recipes.empty())
		{
			draw_empty_notice(target, m_empty_notice, lang::get("cooking.none"), ctx, area);
			return;
		}
		refresh_card_text(ctx);
		for (std::size_t i = 0; i < m_view.recipes.size(); ++i)
		{
			const int index = static_cast<int>(i);
			if (!m_rows.item_visible(index))
			{
				continue;
			}
			const cooking_recipe_row& recipe = m_view.recipes[i];
			const rect card = m_rows.item_rect(index);
			const bool skilled = m_view.skill >= recipe.required_skill;
			// the kit card: icon, name and the hover / selected wash; the inputs line takes the subtitle's place
			m_item_row.draw(target, ctx, card, recipe.output, 0, false, item_row::inner_right(card),
			                m_rows.state_of(index), false,
			                recipe_available(recipe) ? ui_colors::shop_name : ui_colors::panel_hint);
			const int line_x = item_row::text_x(card);
			const int line_y = item_row::second_line_top(card, bold.get_line_height());
			card_text& text = m_card_text[i];
			if (!skilled)
			{
				label.draw_text(target, text.requires_text, line_x, line_y, ui_colors::status_feed_warning);
				continue;
			}
			// "name held/needed" per input, red when the bag is short: one laid-out line of ink runs
			const rich_text::faces input_faces{label};
			const rich_text::block& laid = text.inputs_line.layout(text.inputs_markup, text.input_texts,
			                                                       rich_text::all_syntax, input_faces,
			                                                       rich_text::unwrapped_width);
			rich_text::draw(target, laid, input_faces, line_x, rich_text::unwrapped_width, static_cast<float>(line_y),
			                rich_text::align::left, ui_colors::panel_body, ui_colors::no_shadow, full_opacity);
		}
	}

	bool cooking_dialog::handle_page_event(const event& incoming, int /*page*/, screen_context& /*ctx*/)
	{
		switch (incoming.type)
		{
		case event_type::mouse_move:
		{
			m_rows.track_hover(incoming);
			m_count.handle_field_pointer(incoming); // the field extends a drag-selection
			return false;
		}
		case event_type::mouse_button_down:
			if (incoming.button != mouse_button::left)
			{
				return false;
			}
			if (const int picked = m_rows.pressed_item(incoming); picked >= 0)
			{
				m_rows.set_selected(picked); // a selector picks on the press
				m_count.release_focus();
				return true;
			}
			return false;
		case event_type::key_down:
			if (!m_count.focused())
			{
				return false; // chat's keys, Enter included, are not ours; cooking stays on the button
			}
			if (incoming.key == key_code::enter || incoming.key == key_code::escape || incoming.key == key_code::tab)
			{
				m_count.commit(); // Enter commits the number; Esc / Tab just end the typing
				m_count.release_focus();
				return true;
			}
			return m_count.handle_key(incoming);
		case event_type::text_input:
			return m_count.handle_key(incoming);
		default:
			return false;
		}
	}

	void cooking_dialog::place_footer(const rect& footer, screen_context& ctx)
	{
		const bool same_footer = m_footer_placed && m_placed_footer.x == footer.x && m_placed_footer.y == footer.y
		                         && m_placed_footer.width == footer.width && m_placed_footer.height == footer.height;
		if (!same_footer)
		{
			layout_footer(footer, ctx);
			m_placed_footer = footer;
			m_footer_placed = true;
		}
		m_count.set_locked(m_view.cooking);
		const cooking_recipe_row* recipe = selected_recipe();
		m_cook.set_enabled(recipe != nullptr && !m_view.cooking && m_view.skill >= recipe->required_skill
		                   && craftable(*recipe) > 0);
		m_max.set_enabled(recipe != nullptr && !m_view.cooking);
		m_despawn.set_enabled(!m_view.in_tail);
	}

	void cooking_dialog::layout_footer(const rect& footer, screen_context& ctx)
	{
		const int label_h = ctx.dialog_font_label.get_line_height();
		const int bar_h = labelled_progress_bar_height(ctx.dialog_font_label);
		// the info line's own band: the can-make count pins to its right end
		m_info_band = rect{footer.x, footer.y + footer_band_pad, footer.width, label_h};
		const int chance_y = m_info_band.y + label_h + footer_row_gap;
		m_chance_bar = measure_labelled_progress_bar(rect{footer.x + footer_band_pad, chance_y, footer.width - 2 * footer_band_pad, bar_h},
		                                             ctx.dialog_font_label);
		const int count_row_y = chance_y + bar_h + footer_row_gap;
		const int max_w = m_max.frame_size().width;
		const int count_w = count_stepper::group_width(field_w);
		const int group_x = footer.x + (footer.width - (count_w + max_gap + max_w)) / 2;
		m_count.place(rect{group_x + count_stepper::stud_size + count_stepper::stud_gap, count_row_y, field_w, field_h});
		m_max.place(group_x + count_w + max_gap, count_row_y + (field_h - m_max.frame_size().height) / 2);

		const int bar_y = count_row_y + field_h + footer_row_gap;
		m_bar = measure_labelled_progress_bar(rect{footer.x + footer_band_pad, bar_y, footer.width - 2 * footer_band_pad, bar_h},
		                                      ctx.dialog_font_label);

		const int button_y = bar_y + bar_h + footer_row_gap;
		kit_button::place_centred_row(action_row(), footer, button_y, button_gap);
	}

	void cooking_dialog::render_page_footer(renderer& target, int /*page*/, const rect& footer, screen_context& ctx)
	{
		draw_footer_rule(target, footer);
		place_footer(footer, ctx);
		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		m_count.render(target, ctx.ui_widgets[ui_widgets::steppers]);
		m_max.render(target, buttons, ctx.dialog_button_faces(), lang::get("cooking.max"));
		draw_recipe_odds(target, ctx);

		const double fraction = m_view.cooking && m_view.craft_seconds > 0.0
		                            ? std::clamp(m_view.craft_elapsed_seconds / m_view.craft_seconds, 0.0, 1.0)
		                            : 0.0;
		const int bar_crafts = m_view.cooking ? m_view.crafts_left : not_cooking;
		if (bar_crafts != m_bar_crafts)
		{
			m_bar_crafts = bar_crafts;
			m_bar_label = m_view.cooking ? lang::format("cooking.progress", {std::to_string(m_view.crafts_left)})
			                             : std::string();
		}
		draw_progress_bar(target, m_bar, fraction, mastery_bar_palette, &ctx.dialog_font_label, -1.0, m_bar_label);

		m_cook.render(target, buttons, ctx.dialog_button_faces(), lang::get("cooking.cook"));
		m_cancel.render(target, buttons, ctx.dialog_button_faces(), lang::get("cooking.cancel"));
		if (m_view.owner)
		{
			const int seconds =
				m_view.in_tail ? static_cast<int>(std::ceil(std::max(0.0, m_view.tail_seconds))) : no_countdown;
			if (seconds != m_despawn_seconds)
			{
				m_despawn_seconds = seconds;
				m_despawn_label = m_view.in_tail ? lang::format("cooking.despawn_countdown", {std::to_string(seconds)})
				                                 : std::string(lang::get("cooking.despawn"));
			}
			m_despawn.render(target, buttons, ctx.dialog_button_faces(), m_despawn_label);
		}
	}

	bool cooking_dialog::handle_page_footer_event(const event& incoming, int /*page*/, const rect& footer,
	                                              screen_context& ctx)
	{
		place_footer(footer, ctx);
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left
		    && !m_count.field_bounds().contains(incoming.x, incoming.y))
		{
			m_count.release_focus(); // a click off the amount box hands the keys back
		}
		bool activated = false;
		if (m_cook.handle_event(incoming, ctx.audio, activated))
		{
			if (activated)
			{
				press_cook();
			}
			return true;
		}
		if (m_cancel.handle_event(incoming, ctx.audio, activated))
		{
			if (activated)
			{
				press_cancel();
			}
			return true;
		}
		if (m_max.handle_event(incoming, ctx.audio, activated))
		{
			if (activated)
			{
				if (const cooking_recipe_row* recipe = selected_recipe(); recipe != nullptr)
				{
					m_count.set_value(std::max(count_min, craftable(*recipe)));
				}
			}
			return true;
		}
		if (m_view.owner && m_despawn.handle_event(incoming, ctx.audio, activated))
		{
			if (activated && !m_view.in_tail && m_actions.despawn)
			{
				m_actions.despawn();
			}
			return true;
		}
		return m_count.handle_event(incoming);
	}

	void cooking_dialog::draw_recipe_odds(renderer& target, screen_context& ctx)
	{
		font& label = ctx.dialog_font_label;
		const cooking_recipe_row* recipe = selected_recipe();
		const int can_make = recipe != nullptr ? craftable(*recipe) : 0;
		if (can_make != m_can_make || !m_can_make_stamp.current(label))
		{
			m_can_make = can_make;
			m_can_make_stamp.take(label);
			m_can_make_text = lang::format("cooking.can_make", {std::to_string(can_make)});
			m_can_make_width = label.measure_text_drawn(target, m_can_make_text);
		}
		// right-aligned to the panel's content edge
		draw_footer_text(target, label, m_can_make_text, m_info_band, footer_edge::right, ui_colors::panel_body,
		                 m_can_make_width);
		const int percent =
			recipe != nullptr ? hb::shared::game::profession_harvest_chance_percent(m_view.skill, recipe->required_skill) : 0;
		if (percent != m_chance_percent)
		{
			m_chance_percent = percent;
			m_chance_label = lang::format("cooking.success_chance", {std::to_string(percent)});
		}
		draw_progress_bar(target, m_chance_bar, static_cast<double>(percent) / hb::shared::game::profession_harvest_chance_full,
		                  mastery_bar_palette, &label, -1.0, m_chance_label);
	}

	void cooking_dialog::clear_hover()
	{
		m_rows.clear_hover();
		m_cook.clear_hover();
		m_cancel.clear_hover();
		m_max.clear_hover();
		m_despawn.clear_hover();
		m_count.clear_hover();
	}

	void cooking_dialog::cancel_page_press()
	{
		m_cook.cancel_press();
		m_cancel.cancel_press();
		m_max.cancel_press();
		m_despawn.cancel_press();
		m_count.cancel_press();
	}

#ifdef DEF_CLAUDE_TESTING
	void cooking_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
	{
		for (std::size_t i = 0; i < m_view.recipes.size(); ++i)
		{
			add_widget(out, "recipe." + std::to_string(m_view.recipes[i].recipe_id), widget_kind::button,
			           m_view.recipes[i].name, m_rows.item_rect(static_cast<int>(i)), recipe_available(m_view.recipes[i]));
		}
		place_footer(agent_footer_rect(ctx), ctx);
		add_widget_value(out, "count", widget_kind::text_field, {}, m_count.field_bounds(),
		                 field_value(m_count.field().get_value(), m_count.field().is_masked()));
		add_widget(out, "max", widget_kind::button, lang::get("cooking.max"), m_max.bounds());
		add_widget(out, "cook", widget_kind::button, lang::get("cooking.cook"), m_cook.bounds());
		add_widget(out, "cancel", widget_kind::button, lang::get("cooking.cancel"), m_cancel.bounds());
		if (m_view.owner)
		{
			add_widget(out, "despawn", widget_kind::button, lang::get("cooking.despawn"), m_despawn.bounds(),
			           !m_view.in_tail);
		}
	}
#endif

} // namespace hb::client
