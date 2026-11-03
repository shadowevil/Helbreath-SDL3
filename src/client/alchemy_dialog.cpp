#include "alchemy_dialog.h"

#include "font.h"
#include "item_text.h"
#include "lang.h"
#include "renderer.h"
#include "rich_text.h"
#include "screen.h" // screen_context
#include "sound_manager.h" // the buttons' click sounds
#include "sprite.h"
#include "ui_colors.h"
#include "ui_item_row.h" // draw_item_row_icon, draw_stack_count
#include "ui_math.h"     // round_px
#include "ui_slots.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string>
#include <utility>

namespace hb::client
{
	namespace net = hb::shared::net;

	alchemy_dialog::alchemy_dialog(std::string title, font& field_font, alchemy_view& view,
	                               alchemy_dialog_actions actions)
		: dialog(dialog_id::alchemy, std::move(title), dialog_tier::normal), m_view(view), m_actions(std::move(actions)),
		  m_count(field_font)
	{
		m_count.set_range(count_min, count_max);
		m_count.enable_max();
		m_count.set_value(count_min);
		m_rows.set_item_height(row_h);
	}

	void alchemy_dialog::on_open(screen_context& ctx)
	{
		const hb::shared::sprite_sheet::sprite_frame pot = ctx.ui_widgets[ui_widgets::alchemy_cauldron].get_frame(0);
		const int controls_w = controls_width();
		m_left_w = std::max(static_cast<int>(pot.logical_width()), controls_w);
		const int controls_h = std::max(field_h, m_brew.frame_size().height);
		m_content_w = m_left_w + column_gap + book_width;
		m_content_h = pot.logical_height() + line_gap + ctx.dialog_font_label.get_line_height() + line_gap + controls_h;
		set_content_size(m_content_w, m_content_h, ctx);
		center_in_window(ctx);
	}

	void alchemy_dialog::dismiss()
	{
		if (m_close_requested)
		{
			return;
		}
		m_close_requested = true;
		release_bag_items();
		if (m_actions.close)
		{
			m_actions.close(); // a brew in hand is cancelled by the owner
		}
		request_close();
	}

	int alchemy_dialog::page_content_height(int /*page*/) const
	{
		return m_content_h;
	}

	void alchemy_dialog::update(double step_seconds)
	{
		dialog::update(step_seconds);
		m_list_scroll.update(step_seconds);
		m_clock += step_seconds;
		m_rise_age = std::min(rise_seconds, m_rise_age + step_seconds);
		if (m_view.brewed_revision != m_seen_brewed)
		{
			m_seen_brewed = m_view.brewed_revision;
			m_rise_age = 0.0;
			m_brewed_since_change = true;
		}
		follow_bag();
	}

	void alchemy_dialog::follow_bag()
	{
		if (m_close_requested)
		{
			return; // dismissed: what it held is already let go
		}
		// a brew in hand keeps its points: the server re-checks the bag at each completion
		if (!m_view.brewing)
		{
			bool emptied = false;
			for (slot_content& slot : m_slots)
			{
				if (slot.item_id == 0)
				{
					continue;
				}
				const int available = held_of(slot.item_id);
				if (available <= 0)
				{
					slot = slot_content{};
					emptied = true;
				}
				else if (slot.qty > available)
				{
					slot.qty = available; // the bag shrank (a drop, a sale, a letter): a point never names more than is free
					emptied = true;
				}
			}
			if (emptied)
			{
				const std::uint32_t book_fill = m_book_fill; // the bag emptied a point, not the player
				slots_changed();
				m_book_fill = book_fill;
			}
		}
		// each point's units are spread over the bag stacks of its type, in bag order
		// a matched recipe brews its count, so it holds quantity x count (an uneven mix brews once)
		m_holds.clear();
		if (m_view.bowl_guid != 0)
		{
			m_holds.push_back(bag_hold{m_view.bowl_guid, bag_hold::whole_stack}); // the bowl fades and does nothing while open
		}
		const int brews = exact_match() != nullptr ? m_count.value() : count_min;
		for (const slot_content& slot : m_slots)
		{
			int remaining = slot.item_id != 0 ? slot.qty * brews : 0;
			for (const alchemy_view::bag_stack& stack : m_view.reagent_stacks)
			{
				if (stack.item_id != slot.item_id || remaining <= 0)
				{
					continue;
				}
				const int taken = std::min(remaining, stack.units);
				m_holds.push_back(bag_hold{stack.guid, taken});
				remaining -= taken;
			}
		}
		hold_bag_items(m_holds);
	}

	// --- slots ---

	float alchemy_dialog::art_scale() const
	{
		return static_cast<float>(m_pot.width) / art_width_px;
	}

	int alchemy_dialog::slot_centre_x(std::size_t slot) const
	{
		const float tip = star_tip_x[slot];
		return m_pot.x + round_px((tip + (star_centre_x - tip) * slot_inward) * art_scale());
	}

	int alchemy_dialog::slot_centre_y(std::size_t slot) const
	{
		const float tip = star_tip_y[slot];
		return m_pot.y + round_px((tip + (star_centre_y - tip) * slot_inward) * art_scale());
	}

	rect alchemy_dialog::slot_rect(std::size_t slot) const
	{
		return rect{slot_centre_x(slot) - slot_box / 2, slot_centre_y(slot) - slot_box / 2, slot_box, slot_box};
	}

	int alchemy_dialog::slot_at(int x, int y) const
	{
		for (std::size_t i = 0; i < slot_count; ++i)
		{
			if (slot_rect(i).contains(x, y))
			{
				return static_cast<int>(i);
			}
		}
		return no_slot;
	}

	int alchemy_dialog::slot_of_item(std::uint32_t item_id) const
	{
		for (std::size_t i = 0; i < slot_count; ++i)
		{
			if (m_slots[i].item_id == item_id)
			{
				return static_cast<int>(i);
			}
		}
		return no_slot;
	}

	int alchemy_dialog::free_slot() const
	{
		return slot_of_item(0);
	}

	bool alchemy_dialog::slots_empty() const
	{
		return std::ranges::all_of(m_slots, [](const slot_content& slot) { return slot.item_id == 0; });
	}

	int alchemy_dialog::held_of(std::uint32_t item_id) const
	{
		const auto held = m_view.held.find(item_id);
		return held != m_view.held.end() ? held->second : 0;
	}

	bool alchemy_dialog::is_reagent(std::uint32_t item_id) const
	{
		return std::ranges::binary_search(m_view.reagent_item_ids, item_id);
	}

	bool alchemy_dialog::max_available() const
	{
		return exact_match() != nullptr && !m_view.brewing;
	}

	const alchemy_recipe_row* alchemy_dialog::exact_match() const
	{
		for (const alchemy_recipe_row& recipe : m_view.known)
		{
			int filled = 0;
			bool equal = true;
			for (const alchemy_ingredient& input : recipe.inputs)
			{
				const int slot = slot_of_item(static_cast<std::uint32_t>(input.item.item_id));
				equal = equal && slot != no_slot && m_slots[static_cast<std::size_t>(slot)].qty == input.need;
				++filled;
			}
			const auto used = std::ranges::count_if(m_slots, [](const slot_content& slot) { return slot.item_id != 0; });
			if (equal && used == filled)
			{
				return &recipe;
			}
		}
		return nullptr;
	}

	const alchemy_recipe_row* alchemy_dialog::selected_recipe() const
	{
		const int selected = m_rows.selected();
		return selected >= 0 && static_cast<std::size_t>(selected) < m_view.known.size()
		           ? &m_view.known[static_cast<std::size_t>(selected)]
		           : nullptr;
	}

	int alchemy_dialog::slot_icon_side(screen_context& ctx, const slot_content& slot) const
	{
		const int native = item_icon_longer_side(ctx, slot.item, ctx.wearer_sex);
		const int shrunk = static_cast<int>(std::lround(static_cast<float>(native) * slot_icon_scale));
		return std::min(slot_box, std::max(slot_icon_floor, shrunk)); // never smaller than the floor, never past the well
	}

	int alchemy_dialog::room_for(std::uint32_t item_id) const
	{
		const int slot = slot_of_item(item_id);
		const int on_point = slot != no_slot ? m_slots[static_cast<std::size_t>(slot)].qty : 0;
		return std::max(0, std::min(held_of(item_id), static_cast<int>(net::brew_slot_qty_max)) - on_point);
	}

	void alchemy_dialog::add_units(std::uint32_t item_id, int target_slot, int count)
	{
		int slot = slot_of_item(item_id);
		if (slot == no_slot)
		{
			const bool target_free = target_slot != no_slot && m_slots[static_cast<std::size_t>(target_slot)].item_id == 0;
			slot = target_free ? target_slot : free_slot();
		}
		if (slot == no_slot)
		{
			return; // six types already
		}
		slot_content& content = m_slots[static_cast<std::size_t>(slot)];
		if (content.item_id == 0)
		{
			content.item_id = item_id;
			content.qty = 0;
			content.item = m_actions.make_item ? m_actions.make_item(item_id) : panel_item{};
		}
		content.qty = std::min({content.qty + count, std::max(1, held_of(item_id)), static_cast<int>(net::brew_slot_qty_max)});
		slots_changed();
	}

	void alchemy_dialog::slots_changed()
	{
		m_brewed_since_change = false;
		m_book_fill = 0; // the player's own change: the points are their mix now
		if (!m_actions.probe)
		{
			return;
		}
		std::vector<std::uint32_t> types;
		for (const slot_content& slot : m_slots)
		{
			if (slot.item_id != 0)
			{
				types.push_back(slot.item_id);
			}
		}
		m_actions.probe(types);
	}

	void alchemy_dialog::clear_slots()
	{
		m_slots.fill(slot_content{});
		slots_changed();
	}

	void alchemy_dialog::fill_from_recipe(std::uint32_t recipe_id)
	{
		const auto recipe = std::ranges::find_if(m_view.known, [&](const alchemy_recipe_row& row)
		                                         { return row.recipe_id == recipe_id; });
		if (recipe == m_view.known.end() || m_view.brewing)
		{
			return;
		}
		m_rows.set_selected(static_cast<int>(recipe - m_view.known.begin()));
		m_slots.fill(slot_content{});
		for (std::size_t i = 0; i < recipe->inputs.size() && i < slot_count; ++i)
		{
			// only what the bag holds goes on a point (user, 2026-11-02); the book's held / needed shows the rest
			if (held_of(static_cast<std::uint32_t>(recipe->inputs[i].item.item_id)) <= 0)
			{
				continue;
			}
			m_slots[i].item_id = static_cast<std::uint32_t>(recipe->inputs[i].item.item_id);
			m_slots[i].qty = recipe->inputs[i].need;
			m_slots[i].item = recipe->inputs[i].item;
		}
		slots_changed();
		m_book_fill = recipe->recipe_id; // Brew waits until the bag holds all of it
	}

	bool alchemy_dialog::can_brew() const
	{
		if (m_view.brewing || slots_empty())
		{
			return false;
		}
		// an unknown or uneven mix brews once; a matched recipe brews the count
		const int brews = exact_match() != nullptr ? m_count.value() : count_min;
		const bool slots_held = std::ranges::all_of(m_slots, [&](const slot_content& slot)
		                                            { return slot.item_id == 0 || held_of(slot.item_id) >= slot.qty * brews; });
		// a recipe picked from the book needs every input held, the ones its points could not take included
		const auto filled = std::ranges::find_if(m_view.known, [this](const alchemy_recipe_row& row)
		                                         { return row.recipe_id == m_book_fill; });
		const bool recipe_held =
			m_book_fill == 0 || filled == m_view.known.end()
			|| std::ranges::all_of(filled->inputs, [&](const alchemy_ingredient& input)
			                       { return held_of(static_cast<std::uint32_t>(input.item.item_id)) >= input.need * brews; });
		return slots_held && recipe_held;
	}

	void alchemy_dialog::press_brew()
	{
		if (!can_brew() || !m_actions.brew)
		{
			return;
		}
		std::vector<net::brew_slot> slots;
		for (const slot_content& slot : m_slots)
		{
			if (slot.item_id != 0)
			{
				slots.push_back(net::brew_slot{slot.item_id, static_cast<std::uint16_t>(slot.qty)});
			}
		}
		m_count.commit();
		// the mixing sound waits for the server's brew_progress started, so a refused brew stays silent
		m_actions.brew(exact_match() != nullptr ? m_count.value() : count_min, slots);
	}

	// --- drops ---

	bool alchemy_dialog::can_accept_drop(const drag_payload& payload, int /*local_x*/, int /*local_y*/) const
	{
		return payload.source_kind == drag_source_kind::bag_slot && !m_view.brewing
		       && is_reagent(static_cast<std::uint32_t>(payload.item_id));
	}

	bool alchemy_dialog::accept_drop(const drag_payload& payload, int local_x, int local_y, screen_context& /*ctx*/)
	{
		// a stack asks how many first (the kit's hold path); the bag keeps the item: the slots only name what the brew takes
		const auto item_id = static_cast<std::uint32_t>(payload.item_id);
		const int slot = slot_at(local_x, local_y);
		pick_hold_units(room_for(item_id), [item_id, slot](dialog& asker, int count)
		                { static_cast<alchemy_dialog&>(asker).add_units(item_id, slot, count); });
		return true;
	}

	// --- layout ---

	void alchemy_dialog::layout_page(int /*page*/, const rect& area, int /*top_y*/, screen_context& ctx)
	{
		m_area = area;
		const hb::shared::sprite_sheet::sprite_frame pot = ctx.ui_widgets[ui_widgets::alchemy_cauldron].get_frame(0);
		m_pot = rect{area.x + (m_left_w - pot.logical_width()) / 2, area.y, pot.logical_width(), pot.logical_height()};
		const int line_h = ctx.dialog_font_label.get_line_height();
		m_line = rect{area.x, m_pot.y + m_pot.height + line_gap, m_left_w, line_h};
		m_bar = measure_progress_bar(m_line, progress_bar_size::normal);
		m_controls_y = m_line.y + line_h + line_gap;
		place_controls();

		m_book = rect{area.x + m_left_w + column_gap, area.y, book_width, m_content_h};
		m_band = rect{m_book.x, m_book.y, m_book.width, ctx.dialog_font_bold.get_line_height() + 2 * band_pad};
		const int needs_h = section_rule_thickness + line_gap + line_h + need_rows * need_row_h + line_gap;
		m_needs = rect{m_book.x + pane_viewport_inset, m_book.y + m_book.height - pane_viewport_inset - needs_h,
		               m_book.width - 2 * pane_viewport_inset, needs_h};
		m_list = rect{m_book.x + pane_viewport_inset, m_band.y + m_band.height + pane_viewport_inset,
		              m_book.width - 2 * pane_viewport_inset, m_needs.y - (m_band.y + m_band.height + pane_viewport_inset)};
		m_list_scroll.set_viewport(m_list);
		place_rows();
	}

	int alchemy_dialog::controls_width() const
	{
		return count_stepper::group_width_with_max(field_w) + control_gap + m_brew.frame_size().width + control_gap
		       + m_clear.frame_size().width;
	}

	int alchemy_dialog::brewable(const alchemy_recipe_row& recipe) const
	{
		// the most brews the bag holds the ingredients for, at the counts the slots name
		int brews = count_max;
		for (const alchemy_ingredient& input : recipe.inputs)
		{
			brews = std::min(brews, held_of(static_cast<std::uint32_t>(input.item.item_id)) / std::max<int>(need_min, input.need));
		}
		return std::max(count_min, brews);
	}

	bool alchemy_dialog::can_complete(const alchemy_recipe_row& recipe) const
	{
		return std::ranges::all_of(recipe.inputs, [this](const alchemy_ingredient& input)
		                           { return held_of(static_cast<std::uint32_t>(input.item.item_id)) >= input.need; });
	}

	void alchemy_dialog::place_controls()
	{
		const int controls_h = std::max(field_h, m_brew.frame_size().height);
		const int x = m_area.x + (m_left_w - controls_width()) / 2;
		m_count.place(rect{x + count_stepper::stud_size + count_stepper::stud_gap,
		                   m_controls_y + (controls_h - field_h) / 2, field_w, field_h});
		const int brew_x = x + count_stepper::group_width_with_max(field_w) + control_gap;
		m_brew.place(brew_x, m_controls_y + (controls_h - m_brew.frame_size().height) / 2);
		m_clear.place(brew_x + m_brew.frame_size().width + control_gap,
		              m_controls_y + (controls_h - m_clear.frame_size().height) / 2);
	}

	void alchemy_dialog::place_rows()
	{
		m_list_scroll.set_content_height(m_rows.content_height());
		m_rows.layout(m_list_scroll.content_rect(), m_list_scroll.content_rect().y - m_list_scroll.scroll_offset());
	}

	// --- the book's text, measured on change only ---

	void alchemy_dialog::rebuild_book(screen_context& ctx)
	{
		font& label = ctx.dialog_font_label;
		if (m_book_built && m_built_revision == m_view.book_revision && m_book_stamp.current(label))
		{
			return;
		}
		const bool book_changed = !m_book_built || m_built_revision != m_view.book_revision;
		m_book_built = true;
		m_built_revision = m_view.book_revision;
		m_book_stamp.take(label);
		const int rows = static_cast<int>(m_view.known.size() + m_view.unknown_skills.size());
		if (book_changed)
		{
			// the selection follows its recipe id: a new book can reorder or grow the rows
			const int was = m_rows.selected();
			const std::uint32_t kept_id =
				was >= 0 && was < static_cast<int>(m_book_ids.size()) ? m_book_ids[static_cast<std::size_t>(was)] : 0;
			m_book_ids.clear();
			for (const alchemy_recipe_row& recipe : m_view.known)
			{
				m_book_ids.push_back(recipe.recipe_id);
			}
			const auto found = std::ranges::find(m_book_ids, kept_id);
			m_rows.set_items(rows);
			m_rows.set_selected(kept_id != 0 && found != m_book_ids.end() ? static_cast<int>(found - m_book_ids.begin())
			                    : m_view.known.empty()                    ? no_row
			                                                              : 0);
		}
		m_skill_texts.clear();
		m_skill_widths.clear();
		for (const alchemy_recipe_row& recipe : m_view.known)
		{
			m_skill_texts.push_back(std::to_string(recipe.required_skill));
		}
		for (const std::uint16_t skill : m_view.unknown_skills)
		{
			m_skill_texts.push_back(std::to_string(skill));
		}
		for (const std::string& text : m_skill_texts)
		{
			m_skill_widths.push_back(label.measure_text(text));
		}
		m_mark_width = ctx.dialog_font_bold.measure_text(lang::get("alchemy.unknown_mark"));
		m_needs_recipe = unbuilt; // the need lines name the book's items
		place_rows();
	}

	void alchemy_dialog::refresh_need_lines(screen_context& ctx)
	{
		font& label = ctx.dialog_font_label;
		const alchemy_recipe_row* recipe = selected_recipe();
		const int recipe_key = recipe != nullptr ? static_cast<int>(recipe->recipe_id) : no_row;
		std::vector<int> held;
		if (recipe != nullptr)
		{
			for (const alchemy_ingredient& input : recipe->inputs)
			{
				held.push_back(held_of(static_cast<std::uint32_t>(input.item.item_id)));
			}
		}
		if (recipe_key == m_needs_recipe && held == m_needs_held && m_needs_stamp.current(label))
		{
			return;
		}
		m_needs_recipe = recipe_key;
		m_needs_held = held;
		m_needs_stamp.take(label);
		m_need_lines.clear();
		m_needs_heading.clear();
		if (recipe == nullptr)
		{
			return;
		}
		m_needs_heading = lang::format("alchemy.needs", {recipe->name});
		for (std::size_t i = 0; i < recipe->inputs.size(); ++i)
		{
			need_line line;
			line.name = recipe->inputs[i].name;
			line.count = lang::format("alchemy.held_needed", {std::to_string(held[i]), std::to_string(recipe->inputs[i].need)});
			line.count_width = label.measure_text(line.count);
			line.short_of = held[i] < recipe->inputs[i].need;
			m_need_lines.push_back(std::move(line));
		}
	}

	// --- drawing ---

	void alchemy_dialog::render_contents(renderer& target, int /*page*/, const rect& /*area*/, screen_context& ctx)
	{
		rebuild_book(ctx);
		place_rows();
		// a known recipe the probe named shows its needs in the book
		if (m_view.probe == net::brew_probe_answer::known && m_view.probe_recipe_id != m_seen_probe_recipe)
		{
			m_seen_probe_recipe = m_view.probe_recipe_id;
			for (std::size_t i = 0; i < m_view.known.size(); ++i)
			{
				if (m_view.known[i].recipe_id == m_view.probe_recipe_id)
				{
					m_rows.set_selected(static_cast<int>(i));
				}
			}
		}
		draw_cauldron(target, ctx);
		draw_line(target, ctx);

		const alchemy_recipe_row* matched = exact_match();
		const bool exact = matched != nullptr;
		if (!exact && !m_view.brewing)
		{
			m_count.set_value(count_min); // an unknown or uneven mix brews once
		}
		// + and Max stop at what the bag can brew (user, 2026-11-02); a running brew keeps its count
		if (const int high = exact ? brewable(*matched) : count_min; high != m_count_high && !m_view.brewing)
		{
			m_count_high = high;
			m_count.set_range(count_min, high);
			m_count.commit(); // a typed count past the new top comes down to it
		}
		m_count.set_locked(m_view.brewing || !exact);
		m_count.set_max_enabled(max_available());
		m_count.set_max_target(m_count_high); // Max fills what the bag can brew
		m_brew.set_enabled(can_brew());
		m_clear.set_enabled(!m_view.brewing && !slots_empty());
		m_count.render(target, ctx.ui_widgets[ui_widgets::steppers]);
		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		m_count.render_max(target, buttons, ctx.dialog_button_faces());
		m_brew.render(target, buttons, ctx.dialog_button_faces(), lang::get("alchemy.brew"));
		m_clear.render(target, buttons, ctx.dialog_button_faces(), lang::get("alchemy.clear"));

		draw_book(target, ctx);
	}

	void alchemy_dialog::draw_cauldron(renderer& target, screen_context& ctx)
	{
		// only the pot and what sits in it shake, never the window (user, 2026-11-02); the shake eases in and out
		int shake_x = 0;
		int shake_y = 0;
		if (m_view.brewing && m_view.brew_seconds > 0.0)
		{
			const double t = std::clamp(m_view.brew_elapsed_seconds / m_view.brew_seconds, 0.0, 1.0);
			const double amplitude = shake_peak_px * std::sin(std::numbers::pi * t);
			shake_x = static_cast<int>(std::lround(amplitude * std::sin(m_clock * shake_rate_x)));
			shake_y = static_cast<int>(std::lround(amplitude * std::cos(m_clock * shake_rate_y)));
		}
		sprite& cauldron = ctx.ui_widgets[ui_widgets::alchemy_cauldron];
		cauldron.draw(target, 0, m_pot.x + shake_x, m_pot.y + shake_y);
		// an archive without the glow frame draws the pot alone
		if (const double glow = star_glow_strength(); glow > 0.0 && cauldron.get_frame_count() > star_glow_frame)
		{
			cauldron.draw_tinted_additive(target, star_glow_frame, m_pot.x + shake_x, m_pot.y + shake_y,
			                              with_alpha(untinted_color, glow));
		}
		draw_slots(target, ctx, shake_x, shake_y);
	}

	double alchemy_dialog::star_glow_strength() const
	{
		// a sine eased to 0..1 over each period
		const auto swell = [this](double period) { return 0.5 - 0.5 * std::cos(full_turn * m_clock / period); };
		if (m_view.brewing)
		{
			return brew_pulse_low + (brew_pulse_high - brew_pulse_low) * swell(brew_pulse_seconds);
		}
		const bool hinted = m_view.probe == net::brew_probe_answer::maybe || m_view.probe == net::brew_probe_answer::known;
		if (hinted && !slots_empty())
		{
			return hint_glow + hint_pulse_depth * (2.0 * swell(hint_pulse_seconds) - 1.0);
		}
		return 0.0;
	}

	void alchemy_dialog::draw_slots(renderer& target, screen_context& ctx, int shake_x, int shake_y)
	{
		const int centre_x = m_pot.x + round_px(star_centre_x * art_scale()) + shake_x;
		const int centre_y = m_pot.y + round_px(star_centre_y * art_scale()) + shake_y;
		// while a reagent is held, the points it could land on glow
		const drag_payload* held = item_drag_payload();
		const bool reagent_held = held != nullptr && held->source_kind == drag_source_kind::bag_slot && !m_view.brewing
		                          && is_reagent(static_cast<std::uint32_t>(held->item_id));
		const int held_slot = reagent_held ? slot_of_item(static_cast<std::uint32_t>(held->item_id)) : no_slot;
		const double t = m_view.brewing && m_view.brew_seconds > 0.0
		                     ? std::clamp(m_view.brew_elapsed_seconds / m_view.brew_seconds, 0.0, 1.0)
		                     : 0.0;
		font& label = ctx.dialog_font_label;
		const bool face_changed = !m_slot_stamp.current(label);
		m_slot_stamp.take(label);
		for (std::size_t i = 0; i < slot_count; ++i)
		{
			slot_content& slot = m_slots[i];
			const bool free_point = slot.item_id == 0;
			if (reagent_held && (free_point ? held_slot == no_slot : static_cast<int>(i) == held_slot))
			{
				rect well = slot_rect(i);
				well.x += shake_x;
				well.y += shake_y;
				draw_item_slot(target, well, item_slot_state::hot, false, item_slot_shape::round);
			}
			if (free_point)
			{
				continue;
			}
			// the brew spirals each item into the centre, shrinking and fading over the last quarter
			const double dx = slot_centre_x(i) + shake_x - centre_x;
			const double dy = slot_centre_y(i) + shake_y - centre_y;
			const double angle = t * spiral_turns * full_turn;
			const double reach = 1.0 - t;
			const int x = centre_x + static_cast<int>(std::lround((dx * std::cos(angle) - dy * std::sin(angle)) * reach));
			const int y = centre_y + static_cast<int>(std::lround((dx * std::sin(angle) + dy * std::cos(angle)) * reach));
			const double fade = t > spiral_fade_from ? (1.0 - t) / (1.0 - spiral_fade_from) : 1.0;
			const int side = slot_icon_side(ctx, slot);
			const int fitted_side = std::max(1, static_cast<int>(std::lround(side * fade)));
			draw_item_row_icon(target, ctx, rect{x - fitted_side / 2, y - fitted_side / 2, fitted_side, fitted_side},
			                   slot.item, ctx.wearer_sex, icon_options{true, static_cast<float>(fade)});
			if (!m_view.brewing)
			{
				// the count sits inside the well's bottom-right corner; red when the bag is short of it
				if (face_changed || slot.counted_qty != slot.qty)
				{
					slot.counted_qty = slot.qty;
					slot.count_text = std::to_string(slot.qty);
					slot.count_width = label.measure_text(slot.count_text);
				}
				const rect well = slot_rect(i);
				const int count_top = well.y + well.height - label.get_line_height();
				const bool short_of = held_of(slot.item_id) < slot.qty;
				draw_stack_count(target, label, slot.count_text, static_cast<float>(slot.count_width),
				                 static_cast<float>(well.x + well.width), static_cast<float>(count_top), 1.0f,
				                 short_of ? ui_colors::status_feed_warning : ui_colors::stack_count);
			}
		}
		// the brewed potion rises from the centre and fades
		if (m_rise_age < rise_seconds && m_view.brewed_output.item_id != 0)
		{
			const double k = m_rise_age / rise_seconds;
			const double fade = k > rise_fade_from ? (1.0 - k) / (1.0 - rise_fade_from) : 1.0;
			const int side = std::max(slot_icon_floor, item_icon_longer_side(ctx, m_view.brewed_output, ctx.wearer_sex));
			const int rise_side = std::min(side, slot_box);
			const int rise_y = centre_y - static_cast<int>(std::lround(rise_px * k));
			draw_item_row_icon(target, ctx, rect{centre_x - rise_side / 2, rise_y - rise_side / 2, rise_side, rise_side},
			                   m_view.brewed_output, ctx.wearer_sex, icon_options{true, static_cast<float>(fade)});
		}
	}

	void alchemy_dialog::draw_line(renderer& target, screen_context& ctx)
	{
		font& label = ctx.dialog_font_label;
		if (m_view.brewing)
		{
			if (m_view.brews_left != m_bar_brews)
			{
				m_bar_brews = m_view.brews_left;
				m_bar_label = lang::format("alchemy.progress", {std::to_string(m_view.brews_left)});
			}
			const double fraction =
				m_view.brew_seconds > 0.0 ? std::clamp(m_view.brew_elapsed_seconds / m_view.brew_seconds, 0.0, 1.0) : 0.0;
			draw_progress_bar(target, m_bar, fraction, mastery_bar_palette, &label, -1.0, m_bar_label);
			return;
		}
		const drag_payload* held = item_drag_payload();
		const alchemy_recipe_row* exact = exact_match();
		line_state state = line_state::none;
		std::uint64_t key = 0;
		if (held != nullptr && held->source_kind == drag_source_kind::bag_slot
		    && is_reagent(static_cast<std::uint32_t>(held->item_id)))
		{
			state = line_state::drop_hint;
		}
		else if (m_brewed_since_change && !m_view.brewed_name.empty())
		{
			state = line_state::brewed;
			key = m_view.brewed_revision;
		}
		else if (exact != nullptr)
		{
			state = line_state::matches;
			key = exact->recipe_id;
		}
		else if (m_view.probe == net::brew_probe_answer::maybe && !slots_empty())
		{
			state = line_state::stirs;
		}
		if (state != m_line_state || key != m_line_key || !m_line_stamp.current(label))
		{
			m_line_state = state;
			m_line_key = key;
			m_line_stamp.take(label);
			switch (state)
			{
			case line_state::drop_hint:
				m_line_text = lang::get("alchemy.drop_hint");
				break;
			case line_state::brewed:
				m_line_text = lang::format("alchemy.brewed", {m_view.brewed_name});
				break;
			case line_state::matches:
				m_line_text = lang::format("alchemy.matches", {exact->name});
				break;
			case line_state::stirs:
				m_line_text = lang::get("alchemy.stirs");
				break;
			case line_state::none:
			default:
				m_line_text.clear();
				break;
			}
			m_line_width = label.measure_text(m_line_text);
		}
		if (m_line_text.empty())
		{
			return;
		}
		label.draw_text_shadowed(target, m_line_text, m_line.x + (m_line.width - m_line_width) / 2, m_line.y,
		                         ui_colors::gold_title, ui_colors::text_shadow);
	}

	void alchemy_dialog::draw_book(renderer& target, screen_context& ctx)
	{
		font& bold = ctx.dialog_font_bold;
		font& label = ctx.dialog_font_label;
		draw_titled_section(target, bold, lang::get("alchemy.book_title"), m_book, m_band, band_pad + row_pad_x);
		if (m_view.skill != m_skill_shown || !m_book_stamp.current(label))
		{
			m_skill_shown = m_view.skill;
			m_skill_label = lang::format("alchemy.skill", {std::to_string(m_view.skill)});
			m_skill_label_width = label.measure_text(m_skill_label);
		}
		label.draw_text_shadowed(target, m_skill_label, m_band.x + m_band.width - row_pad_x - band_pad - m_skill_label_width,
		                         m_band.y + (m_band.height - label.get_line_height()) / 2, ui_colors::panel_hint,
		                         ui_colors::text_shadow);
		if (m_rows.item_count() == 0)
		{
			draw_empty_notice(target, m_empty_notice, lang::get("alchemy.book_empty"), ctx, m_list);
			return;
		}
		m_list_scroll.begin(target);
		m_rows.draw_washes(target);
		const std::size_t known = m_view.known.size();
		for (int i = 0; i < m_rows.item_count(); ++i)
		{
			if (!m_rows.item_visible(i))
			{
				continue;
			}
			const rect row = m_rows.item_rect(i);
			const auto index = static_cast<std::size_t>(i);
			list_row_line line(row, row_pad_x, row.y, row.height);
			const int icon_x = line.lead(row_icon, row_icon_gap);
			const rect icon{icon_x, line.centre_y(row_icon), row_icon, row_icon};
			const int skill_x = line.trail(m_skill_widths[index], row_icon_gap);
			const bool unknown = index >= known;
			label.draw_text_shadowed(target, m_skill_texts[index], skill_x, line.centre_y(label.get_line_height()),
			                         unknown ? ui_colors::recipe_row_unavailable : ui_colors::panel_body,
			                         ui_colors::text_shadow);
			if (unknown)
			{
				// an unknown recipe greys like an unbrewable one (user, 2026-11-02)
				draw_item_slot(target, icon, item_slot_state::empty);
				const std::string_view mark = lang::get("alchemy.unknown_mark");
				bold.draw_text_shadowed(target, mark, icon.x + (icon.width - m_mark_width) / 2,
				                        icon.y + (icon.height - bold.get_line_height()) / 2,
				                        ui_colors::recipe_row_unavailable, ui_colors::text_shadow);
				line.draw_name(target, label, lang::get("alchemy.unknown_recipe"), ui_colors::recipe_row_unavailable);
				continue;
			}
			const alchemy_recipe_row& recipe = m_view.known[index];
			// a recipe the bag cannot complete greys: dimmed icon, disabled ink (user, 2026-11-02)
			const bool complete = can_complete(recipe);
			draw_item_row_icon(target, ctx, icon, recipe.output, ctx.wearer_sex,
			                   icon_options{false, complete ? 1.0f : unavailable_icon_opacity});
			line.draw_name(target, label, recipe.name,
			               !complete                                      ? ui_colors::recipe_row_unavailable
			               : m_view.skill >= recipe.required_skill ? ui_colors::panel_body
			                                                       : ui_colors::panel_hint);
		}
		m_list_scroll.end(target, ctx.ui_widgets[ui_widgets::scrollbar]);
		draw_needs(target, ctx);
	}

	void alchemy_dialog::draw_needs(renderer& target, screen_context& ctx)
	{
		refresh_need_lines(ctx);
		if (m_needs_heading.empty())
		{
			return;
		}
		font& label = ctx.dialog_font_label;
		draw_section_rule(target, m_needs.x, m_needs.y, m_needs.width);
		const int heading_y = m_needs.y + section_rule_thickness + line_gap;
		label.draw_text_shadowed(target, m_needs_heading, m_needs.x + row_pad_x, heading_y, ui_colors::panel_hint,
		                         ui_colors::text_shadow);
		const alchemy_recipe_row* recipe = selected_recipe();
		int y = heading_y + label.get_line_height();
		for (std::size_t i = 0; i < m_need_lines.size() && recipe != nullptr; ++i)
		{
			const need_line& need = m_need_lines[i];
			const rect row{m_needs.x, y, m_needs.width, need_row_h};
			list_row_line line(row, row_pad_x, row.y, row.height);
			const int icon_x = line.lead(need_icon, row_icon_gap);
			draw_item_row_icon(target, ctx, rect{icon_x, line.centre_y(need_icon), need_icon, need_icon},
			                   recipe->inputs[i].item, ctx.wearer_sex);
			const color& ink = need.short_of ? ui_colors::status_feed_warning : ui_colors::panel_body;
			label.draw_text_shadowed(target, need.count, line.trail(need.count_width, row_icon_gap),
			                         line.centre_y(label.get_line_height()), ink, ui_colors::text_shadow);
			line.draw_name(target, label, need.name, ui_colors::panel_body);
			y += need_row_h;
		}
	}

	// --- events ---

	bool alchemy_dialog::handle_page_event(const event& incoming, int /*page*/, screen_context& ctx)
	{
		place_rows();
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left
		    && !m_count.field_bounds().contains(incoming.x, incoming.y))
		{
			m_count.release_focus();
		}
		bool activated = false;
		if (m_brew.handle_event(incoming, ctx.audio, activated))
		{
			if (activated)
			{
				press_brew();
			}
			return true;
		}
		if (m_clear.handle_event(incoming, ctx.audio, activated))
		{
			if (activated && !m_view.brewing)
			{
				clear_slots();
			}
			return true;
		}
		if (m_count.handle_event(incoming, input_modifiers{ctx.shift_down, ctx.ctrl_down, ctx.alt_down}, ctx.audio))
		{
			return true;
		}
		if (m_list.contains(incoming.x, incoming.y) && m_list_scroll.handle_event(incoming))
		{
			return true;
		}
		switch (incoming.type)
		{
		case event_type::mouse_move:
			m_rows.track_hover(incoming);
			m_count.handle_field_pointer(incoming);
			return false;
		case event_type::mouse_wheel:
		{
			// the wheel over a filled point adds or takes one unit
			const int slot = slot_at(incoming.x, incoming.y);
			if (slot == no_slot || m_view.brewing || m_slots[static_cast<std::size_t>(slot)].item_id == 0)
			{
				return false;
			}
			slot_content& content = m_slots[static_cast<std::size_t>(slot)];
			if (incoming.wheel > 0)
			{
				add_units(content.item_id, slot, 1);
			}
			else if (incoming.wheel < 0)
			{
				content.qty -= 1;
				if (content.qty <= 0)
				{
					content = slot_content{};
				}
				slots_changed();
			}
			return true;
		}
		case event_type::mouse_button_down:
		{
			if (incoming.button != mouse_button::left)
			{
				return false;
			}
			// clicking a point takes its item back out (user, 2026-11-02)
			if (const int slot = slot_at(incoming.x, incoming.y);
			    slot != no_slot && !m_view.brewing && m_slots[static_cast<std::size_t>(slot)].item_id != 0)
			{
				m_slots[static_cast<std::size_t>(slot)] = slot_content{};
				slots_changed();
				return true;
			}
			// selecting a known recipe fills the points from the book (a selector picks on the press)
			if (const int picked = m_rows.pressed_item(incoming); picked >= 0)
			{
				if (static_cast<std::size_t>(picked) < m_view.known.size())
				{
					const alchemy_recipe_row& recipe = m_view.known[static_cast<std::size_t>(picked)];
					fill_from_recipe(recipe.recipe_id);
					if (!m_view.brewing && !can_complete(recipe) && m_actions.recipe_unmet)
					{
						m_actions.recipe_unmet();
					}
				}
				return true;
			}
			return false;
		}
		case event_type::key_down:
			if (!m_count.focused())
			{
				return false;
			}
			if (incoming.key == key_code::enter || incoming.key == key_code::escape || incoming.key == key_code::tab)
			{
				m_count.commit();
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

	void alchemy_dialog::clear_hover()
	{
		m_rows.clear_hover();
		m_brew.clear_hover();
		m_clear.clear_hover();
		m_count.clear_hover();
	}

	void alchemy_dialog::cancel_page_press()
	{
		m_brew.cancel_press();
		m_clear.cancel_press();
		m_count.cancel_press();
		m_list_scroll.cancel_press();
	}

#ifdef DEF_CLAUDE_TESTING
	void alchemy_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
	{
		for (std::size_t i = 0; i < slot_count; ++i)
		{
			const slot_content& slot = m_slots[i];
			add_widget_value(out, "slot." + std::to_string(i), widget_kind::slot,
			                 slot.item_id != 0 ? item_text::display_name(ctx.content, slot.item.name) : std::string(),
			                 slot_rect(i), slot.item_id != 0 ? std::to_string(slot.item_id) + "x" + std::to_string(slot.qty)
			                                                 : std::string());
		}
		place_rows();
		for (int i = 0; i < m_rows.item_count(); ++i)
		{
			if (!m_rows.item_visible(i))
			{
				continue; // scrolled out of the book: not clickable
			}
			const auto index = static_cast<std::size_t>(i);
			const bool known = index < m_view.known.size();
			add_widget(out, known ? "recipe." + std::to_string(m_view.known[index].recipe_id) : "unknown." + std::to_string(i),
			           widget_kind::list_item, known ? m_view.known[index].name : std::string(lang::get("alchemy.unknown_recipe")),
			           m_rows.item_rect(i), known);
		}
		add_widget_value(out, "count", widget_kind::text_field, {}, m_count.field_bounds(),
		                 field_value(m_count.field().get_value(), m_count.field().is_masked()), exact_match() != nullptr);
		add_widget(out, "max", widget_kind::button, lang::get("world.quantity_max"), m_count.max_bounds(),
		           max_available());
		add_widget(out, "brew", widget_kind::button, lang::get("alchemy.brew"), m_brew.bounds(), m_brew.enabled());
		add_widget(out, "clear", widget_kind::button, lang::get("alchemy.clear"), m_clear.bounds(), m_clear.enabled());
	}
#endif

} // namespace hb::client
