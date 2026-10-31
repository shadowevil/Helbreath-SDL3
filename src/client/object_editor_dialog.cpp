#include "object_editor_dialog.h"

#ifdef DEF_CLAUDE_TESTING

#include "ui_slots.h"
#include "lang.h"
#include "renderer.h"
#include "screen.h" // screen_context
#include "sprite.h"
#include "text_box.h" // draw_field_label
#include "ui_colors.h"
#include "ui_count_stepper.h"
#include "ui_layout.h" // draw_pane_box, draw_row_wash, draw_empty_notice, draw_footer_rule

#include <algorithm>
#include <cmath>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

namespace hb::client
{

	namespace
	{
		using object_shadows::caster;

		constexpr float percent_factor = 100.0f; // a scale knob is edited as whole percent

		int percent_of(float value)
		{
			return static_cast<int>(std::lround(value * percent_factor));
		}

		float scale_of(int percent)
		{
			return static_cast<float>(percent) / percent_factor;
		}

		// The knob accessors a row points at, one template per kind of member. 0 reads as "no override" for the
		// two optional row knobs (auto-detected contact row, no crop).
		template <std::optional<int> caster::* member>
		int row_of(const caster& entry)
		{
			return (entry.*member).value_or(0);
		}

		template <std::optional<int> caster::* member>
		void set_row(caster& entry, int value)
		{
			entry.*member = value > 0 ? std::optional<int>(value) : std::nullopt;
		}

		template <int caster::* member>
		int offset_of(const caster& entry)
		{
			return entry.*member;
		}

		template <int caster::* member>
		void set_offset(caster& entry, int value)
		{
			entry.*member = value;
		}

		template <float caster::* member>
		int percent_get(const caster& entry)
		{
			return percent_of(entry.*member);
		}

		template <float caster::* member>
		void percent_set(caster& entry, int value)
		{
			entry.*member = scale_of(value);
		}

		// one press-and-release kit button: true when it took the event, the action run on activation. The owner type
		// comes from the action alone, so a base-class action (request_close) binds the derived dialog.
		template <typename owner_type>
		bool press_button(kit_button& button, const event& incoming, screen_context& ctx,
		                  std::type_identity_t<owner_type>& owner, void (owner_type::*action)())
		{
			bool activated = false;
			if (!button.handle_event(incoming, ctx.audio, activated))
			{
				return false;
			}
			if (activated)
			{
				(owner.*action)();
			}
			return true;
		}
	} // namespace

	object_editor_dialog::object_editor_dialog()
		: closable_dialog(dialog_id::object_editor, std::string(lang::get("object_editor.title")), dialog_tier::normal),
		  m_knobs{{
			  {"contact_row", "shadow_editor.contact_row", 0, row_knob_high, 1, &row_of<&caster::contact_row>,
			   &set_row<&caster::contact_row>},
			  {"crop_top", "shadow_editor.crop_top", 0, row_knob_high, 1, &row_of<&caster::crop_top>,
			   &set_row<&caster::crop_top>},
			  {"offset_x", "shadow_editor.offset_x", -object_shadows::max_offset, object_shadows::max_offset, 1,
			   &offset_of<&caster::offset_x>, &set_offset<&caster::offset_x>},
			  {"offset_y", "shadow_editor.offset_y", -object_shadows::max_offset, object_shadows::max_offset, 1,
			   &offset_of<&caster::offset_y>, &set_offset<&caster::offset_y>},
			  {"length", "shadow_editor.length", percent_low, percent_of(object_shadows::max_length), percent_step,
			   &percent_get<&caster::length>, &percent_set<&caster::length>},
			  {"squash", "shadow_editor.squash", percent_low, percent_of(object_shadows::max_squash), percent_step,
			   &percent_get<&caster::squash>, &percent_set<&caster::squash>},
			  {"strength", "shadow_editor.strength", 0, percent_of(object_shadows::max_strength), percent_step,
			   &percent_get<&caster::strength>, &percent_set<&caster::strength>},
		  }}
	{
		set_size(placeholder_width, placeholder_height);
		m_time.set_range(0.0f, 1.0f, time_step);
	}

	void object_editor_dialog::configure(std::uint16_t display_id, std::uint32_t gameobject_id, std::size_t placements,
	                                     double time01, bool by_display)
	{
		m_has_target = true;
		m_display_id = display_id;
		m_gameobject_id = gameobject_id;
		m_placements = placements;
		m_footprint_by_display = by_display;
		m_heading = lang::format("shadow_editor.target", {std::to_string(m_display_id)});
		m_type_text = by_display
		                  ? lang::format("object_editor.footprint_display",
		                                 {std::to_string(m_display_id), std::to_string(m_placements)})
		                  : lang::format("object_editor.footprint_type", {std::to_string(m_gameobject_id),
		                                                                  std::to_string(m_display_id),
		                                                                  std::to_string(m_placements)});
		m_status.clear();
		m_time.set_value(static_cast<float>(time01));
		m_time_text = time_text(m_time.value());
		pull_entry();
		rebuild_footprint_text();
	}

	void object_editor_dialog::clear_target()
	{
		m_has_target = false;
		m_display_id = 0;
		m_gameobject_id = 0;
		m_status.clear();
	}

	void object_editor_dialog::set_pivot_actions(std::function<void(int, int)> on_nudge, std::function<void()> on_save,
	                                             std::function<void()> on_revert)
	{
		m_on_pivot_nudge = std::move(on_nudge);
		m_on_pivot_save = std::move(on_save);
		m_on_pivot_revert = std::move(on_revert);
	}

	void object_editor_dialog::set_pivot_view(const pivot_view& view)
	{
		const bool target_changed = view.display_id != m_pivot.display_id;
		m_pivot = view;
		if (target_changed)
		{
			m_pivot_status.clear();
		}
		m_pivot_heading = view.display_id == 0 ? std::string()
		                                       : lang::format("object_editor.pivot_heading",
		                                                      {std::to_string(view.display_id)});
		m_pivot_frames = lang::format(view.edited ? "object_editor.pivot_frames_edited" : "object_editor.pivot_frames",
		                              {std::to_string(view.frames)});
		if (view.unsaved)
		{
			m_pivot_status = std::string(lang::get("object_editor.pivot_unsaved"));
		}
		m_pivot_save.set_enabled(view.unsaved);
		m_pivot_revert.set_enabled(view.edited || view.unsaved);
		m_ground.set_value(view.ground);
	}

	void object_editor_dialog::set_catalog(std::vector<std::uint16_t> display_ids)
	{
		m_catalog = std::move(display_ids);
		m_card_labels.clear();
		m_card_labels.reserve(m_catalog.size());
		for (const std::uint16_t display_id : m_catalog)
		{
			m_card_labels.push_back(std::to_string(display_id));
		}
		m_card_columns = 0; // the next layout refills the grid
	}

	void object_editor_dialog::set_place_actions(std::function<void(std::uint16_t)> on_arm,
	                                             std::function<void()> on_remove_last)
	{
		m_on_arm = std::move(on_arm);
		m_on_remove_last = std::move(on_remove_last);
	}

	void object_editor_dialog::set_place_view(const place_view& view)
	{
		m_place = view;
		m_place_counts = lang::format("object_editor.place_counts", {std::to_string(view.on_map),
		                                                             std::to_string(view.not_authored),
		                                                             std::to_string(view.overrides)});
		m_remove_last.set_enabled(view.not_authored > 0); // an authored one is the server's now, never taken back
	}

	void object_editor_dialog::disarm()
	{
		m_armed = 0;
		m_cards.set_selected(-1);
		m_stop.set_enabled(false);
		m_place_status.clear();
	}

	void object_editor_dialog::show_place_page()
	{
		select_tab(place_page_index);
	}

	std::string_view object_editor_dialog::page_name() const
	{
		switch (active_page())
		{
		case footprint_page_index:
			return "footprint";
		case pivot_page_index:
			return "pivot";
		case place_page_index:
			return "place";
		default:
			return "shadow";
		}
	}

	void object_editor_dialog::pivot_save()
	{
		if (m_on_pivot_save)
		{
			m_on_pivot_save();
		}
	}

	void object_editor_dialog::pivot_revert()
	{
		if (m_on_pivot_revert)
		{
			m_on_pivot_revert();
		}
	}

	void object_editor_dialog::remove_last()
	{
		if (m_on_remove_last)
		{
			m_on_remove_last();
		}
	}

	void object_editor_dialog::stop_placing()
	{
		disarm();
		if (m_on_arm)
		{
			m_on_arm(0);
		}
	}

	void object_editor_dialog::pick_move()
	{
		if (m_on_pick_move)
		{
			m_on_pick_move();
		}
	}

	void object_editor_dialog::pick_remove()
	{
		if (m_on_pick_remove)
		{
			m_on_pick_remove();
		}
	}

	void object_editor_dialog::pick_revert()
	{
		if (m_on_pick_revert)
		{
			m_on_pick_revert();
		}
	}

	void object_editor_dialog::set_pick_actions(std::function<void()> on_move, std::function<void()> on_remove,
	                                            std::function<void()> on_revert)
	{
		m_on_pick_move = std::move(on_move);
		m_on_pick_remove = std::move(on_remove);
		m_on_pick_revert = std::move(on_revert);
	}

	void object_editor_dialog::set_pick_view(const pick_view& view)
	{
		m_pick = view;
		const bool picked = view.display_id != 0;
		std::string_view key = "object_editor.pick_none";
		if (picked)
		{
			key = view.placement ? "object_editor.pick_placement"
			      : view.removed ? "object_editor.pick_removed"
			      : view.moved   ? "object_editor.pick_moved"
			                     : "object_editor.pick_server";
		}
		m_pick_text = picked ? lang::format(key, {std::to_string(view.display_id), std::to_string(view.x),
		                                          std::to_string(view.y)})
		                     : std::string(lang::get(key));
		m_pick_move.set_enabled(picked && !view.removed && !view.moving);
		m_pick_remove.set_enabled(picked && !view.removed);
		// a placement has nothing to go back to: Remove takes it away
		m_pick_revert.set_enabled(picked && !view.placement && (view.moved || view.removed));
	}

	void object_editor_dialog::set_footprint_actions(std::function<void()> on_revert_type,
	                                                 std::function<void()> on_clear_request)
	{
		m_on_revert_type = std::move(on_revert_type);
		m_on_clear_request = std::move(on_clear_request);
	}

	void object_editor_dialog::set_footprint_view(const footprint_view& view)
	{
		m_footprint = view;
		rebuild_footprint_text();
	}

	std::string_view object_editor_dialog::footprint_revert_label() const
	{
		return lang::get(m_footprint_by_display ? "object_editor.footprint_revert_art" : "object_editor.footprint_revert");
	}

	void object_editor_dialog::rebuild_footprint_text()
	{
		if (!m_footprint.cache_held)
		{
			m_tiles_text = std::string(lang::get("object_editor.footprint_no_cache"));
		}
		else
		{
			m_tiles_text = lang::format(m_footprint.edited ? "object_editor.footprint_tiles_edited"
			                                                 : "object_editor.footprint_tiles",
			                            {std::to_string(m_footprint.tiles)});
		}
		m_revert_type.set_enabled(m_footprint.edited);
		m_clear.set_enabled(m_footprint.edited_types > 0);
	}

	void object_editor_dialog::pull_entry()
	{
		const caster* live = object_shadows::find(m_display_id);
		m_entry = live != nullptr ? *live : caster{};
		if (live == nullptr)
		{
			m_entry.casts = false; // an unlisted id casts nothing until Add
		}
		m_casts.set_value(m_entry.casts);
		refresh_buttons();
	}

	void object_editor_dialog::refresh_buttons()
	{
		m_add.set_enabled(!m_entry.casts);
		m_remove.set_enabled(m_entry.casts);
	}

	void object_editor_dialog::push_edit()
	{
		object_shadows::set_session_edit(m_display_id, m_entry);
		m_status.clear();
		refresh_buttons();
	}

	void object_editor_dialog::apply_knob(knob_row& row, int steps)
	{
		const int low = std::min(row.low, row.high); // a clamp with low above high is undefined
		const int value = std::clamp(row.get(m_entry) + steps * row.step, low, row.high);
		row.set(m_entry, value);
		push_edit();
	}

	void object_editor_dialog::add_shadow()
	{
		m_entry.casts = true;
		m_casts.set_value(true);
		push_edit();
	}

	void object_editor_dialog::remove_shadow()
	{
		m_entry.casts = false;
		m_casts.set_value(false);
		push_edit();
	}

	void object_editor_dialog::save()
	{
		std::string error;
		if (object_shadows::save_local_overlay(error))
		{
			m_status = std::string(lang::get("shadow_editor.saved"));
		}
		else
		{
			m_status = lang::format("shadow_editor.save_failed", {error});
		}
		pull_entry();
	}

	void object_editor_dialog::revert()
	{
		static_cast<void>(object_shadows::reload()); // the overlay file over the archive: every unsaved edit gone
		pull_entry();
		m_status = std::string(lang::get("shadow_editor.reverted"));
	}

	void object_editor_dialog::revert_type()
	{
		if (m_on_revert_type)
		{
			m_on_revert_type();
		}
	}

	void object_editor_dialog::clear_request()
	{
		if (m_on_clear_request)
		{
			m_on_clear_request();
		}
	}

	std::string object_editor_dialog::time_text(double time01)
	{
		return std::to_string(static_cast<int>(std::lround(time01 * percent_factor)));
	}

	std::vector<std::string> object_editor_dialog::tab_labels() const
	{
		return {std::string(lang::get("object_editor.page_shadow")), std::string(lang::get("object_editor.page_footprint")),
		        std::string(lang::get("object_editor.page_pivot")), std::string(lang::get("object_editor.page_place"))};
	}

	void object_editor_dialog::on_open(screen_context& ctx)
	{
		// the Shadow tab's rows stack with layout_shadow's walk: id line, casts, the knobs, time, status, two button
		// rows; the Footprint tab is shorter, so the Shadow tab sizes the panel
		const int label_h = ctx.dialog_font_label.get_line_height();
		const int button_h = m_save.frame_size().height;
		m_content_h = pad + label_h + line_gap + row_h + static_cast<int>(knob_count) * row_h + row_h + line_gap +
		              label_h + line_gap + button_h + line_gap + button_h + pad;
		const int footprint_h = pad + footprint_text_lines * (label_h + line_gap) + button_h + pad;
		m_content_h = std::max(m_content_h, footprint_h);
		set_content_size(content_w, m_content_h, ctx);
		// HB-0802: a card is its art box over the display id line; the Place footer is a status line over two button
		// bands: the picked object's row, then the counts with Remove last / Stop
		m_card_height = card_pad + card_art_height + card_pad + label_h + card_pad;
		m_place_footer_h = footer_band_pad + label_h + line_gap + footer_bands * footer_band_height(button_h);
		m_card_columns = 0;
		m_stop.set_enabled(m_armed != 0);
	}

	void object_editor_dialog::update(double step_seconds)
	{
		dialog::update(step_seconds);
		for (knob_row& row : m_knobs)
		{
			const int steps = row.stepper.update(step_seconds);
			if (steps != 0)
			{
				apply_knob(row, steps);
			}
		}
		const int steps_x = m_pivot_x.update(step_seconds);
		const int steps_y = m_pivot_y.update(step_seconds);
		if ((steps_x != 0 || steps_y != 0) && m_on_pivot_nudge && m_pivot.display_id != 0)
		{
			m_on_pivot_nudge(steps_x, steps_y);
		}
	}

	bool object_editor_dialog::page_is_capturing() const
	{
		return std::ranges::any_of(m_knobs, [](const knob_row& row) { return row.stepper.holding(); }) ||
		       m_pivot_x.holding() || m_pivot_y.holding();
	}

	int object_editor_dialog::page_content_height(int page) const
	{
		return page == place_page_index ? m_cards.content_height() : m_content_h;
	}

	void object_editor_dialog::layout_page(int page, const rect& area, int top_y, screen_context& ctx)
	{
		switch (page)
		{
		case footprint_page_index:
			layout_footprint(area, ctx);
			break;
		case pivot_page_index:
			layout_pivot(area, ctx);
			break;
		case place_page_index:
			layout_place(area, top_y);
			break;
		default:
			layout_shadow(area, ctx);
			break;
		}
	}

	void object_editor_dialog::layout_pivot(const rect& area, screen_context& ctx)
	{
		// heading, frames line, the X and Y rows, the ground toggle, the status line, then Revert / Save
		const int label_h = ctx.dialog_font_label.get_line_height();
		int y = area.y + pad + 2 * (label_h + line_gap);
		const int group_x = area.x + area.width - pad - count_stepper::group_width(field_w);
		const int field_x = group_x + count_stepper::stud_size + count_stepper::stud_gap;
		const int field_dy = (row_h - count_stepper::stud_size) / 2;
		m_pivot_x_field = rect{field_x, y + field_dy, field_w, count_stepper::stud_size};
		m_pivot_x.place_around(m_pivot_x_field, count_stepper::stud_size, count_stepper::stud_gap);
		m_pivot_x.set_enabled(m_pivot.pivot_x > -pivot_reach, m_pivot.pivot_x < pivot_reach);
		y += row_h;
		m_pivot_y_field = rect{field_x, y + field_dy, field_w, count_stepper::stud_size};
		m_pivot_y.place_around(m_pivot_y_field, count_stepper::stud_size, count_stepper::stud_gap);
		m_pivot_y.set_enabled(m_pivot.pivot_y > -pivot_reach, m_pivot.pivot_y < pivot_reach);
		y += row_h;
		m_ground.set_bounds(rect{area.x + pad, y, area.width - 2 * pad, row_h});
		m_ground.set_box_on_right(true);
		y += row_h + line_gap + label_h + line_gap;
		std::array<kit_button*, 2> row{&m_pivot_revert, &m_pivot_save};
		kit_button::place_centred_row(std::span<kit_button* const>(row), area, y, kit_button::pair_gap);
	}

	void object_editor_dialog::layout_place(const rect& area, int top_y)
	{
		// the columns follow the width (a scrollbar appearing narrows it); a change refills the grid's rows
		const int columns = row_list::columns_for(area.width, card_min_width, card_gap);
		if (columns != m_card_columns)
		{
			m_card_columns = columns;
			m_cards.set_columns(columns, card_gap);
			m_cards.set_item_height(m_card_height + card_gap, card_gap);
			m_cards.set_items(static_cast<int>(m_catalog.size()));
			const auto armed = std::ranges::find(m_catalog, m_armed);
			m_cards.set_selected(armed != m_catalog.end() && m_armed != 0
			                         ? static_cast<int>(armed - m_catalog.begin())
			                         : -1);
		}
		m_cards.layout(area, top_y);
	}

	void object_editor_dialog::layout_shadow(const rect& area, screen_context& ctx)
	{
		int y = area.y + pad + ctx.dialog_font_label.get_line_height() + line_gap;

		m_casts.set_bounds(rect{area.x + pad, y, area.width - 2 * pad, row_h});
		m_casts.set_box_on_right(true);
		y += row_h;

		const int group_x = area.x + area.width - pad - count_stepper::group_width(field_w);
		for (knob_row& row : m_knobs)
		{
			row.field = rect{group_x + count_stepper::stud_size + count_stepper::stud_gap,
			                 y + (row_h - count_stepper::stud_size) / 2, field_w, count_stepper::stud_size};
			row.stepper.place_around(row.field, count_stepper::stud_size, count_stepper::stud_gap);
			row.stepper.set_enabled(row.get(m_entry) > row.low, row.get(m_entry) < row.high);
			y += row_h;
		}

		// the time-of-day slider takes the right two thirds, its label the rest
		const int slider_x = area.x + area.width / 3;
		m_time.set_bounds(rect{slider_x, y, area.x + area.width - pad - slider_x, row_h});
		y += row_h + line_gap;
		y += ctx.dialog_font_label.get_line_height() + line_gap; // the status line

		const int button_h = m_save.frame_size().height;
		std::array<kit_button*, 2> first_row{&m_add, &m_remove};
		kit_button::place_centred_row(std::span<kit_button* const>(first_row), area, y, kit_button::pair_gap);
		y += button_h + line_gap;
		std::array<kit_button*, 3> second_row{&m_revert, &m_save, &m_close};
		kit_button::place_centred_row(std::span<kit_button* const>(second_row), area, y,
		                              kit_button::pair_gap);
	}

	void object_editor_dialog::layout_footprint(const rect& area, screen_context& ctx)
	{
		const int label_h = ctx.dialog_font_label.get_line_height();
		const int y = area.y + pad + footprint_text_lines * (label_h + line_gap);
		std::array<kit_button*, 3> row{&m_revert_type, &m_clear, &m_footprint_close};
		kit_button::place_centred_row(std::span<kit_button* const>(row), area, y, kit_button::pair_gap);
	}

	void object_editor_dialog::render_contents(renderer& target, int page, const rect& area, screen_context& ctx)
	{
		if (page == pivot_page_index)
		{
			render_pivot(target, area, ctx);
		}
		else if (page == place_page_index)
		{
			render_place(target, area, ctx);
		}
		else if (!m_has_target)
		{
			render_no_target(target, area, ctx); // Shadow and Footprint edit the picked object
		}
		else if (page == footprint_page_index)
		{
			render_footprint(target, area, ctx);
		}
		else
		{
			render_shadow(target, area, ctx);
		}
	}

	void object_editor_dialog::render_no_target(renderer& target, const rect& area, screen_context& ctx)
	{
		draw_empty_notice(target, m_no_target_notice, lang::get("object_editor.no_target"), ctx, area);
	}

	void object_editor_dialog::render_pivot(renderer& target, const rect& area, screen_context& ctx)
	{
		if (m_pivot.display_id == 0)
		{
			draw_empty_notice(target, m_pivot_notice, lang::get("object_editor.pivot_none"), ctx, area);
			return;
		}
		font& label = ctx.dialog_font_label;
		font& body = ctx.dialog_font_regular;
		const int step = label.get_line_height() + line_gap;
		int y = area.y + pad;
		label.draw_text_centered(target, m_pivot_heading, area.x, area.width, y, ui_colors::panel_hint);
		y += step;
		body.draw_text_centered(target, m_pivot_frames, area.x, area.width, y, ui_colors::panel_body);

		sprite& steppers = ctx.ui_widgets[ui_widgets::steppers];
		draw_field_label(target, body, lang::get("object_editor.pivot_x"), m_pivot_x_field, area.x + pad);
		m_pivot_x.render(target, steppers);
		draw_count_readout(target, label, m_pivot_x_field, m_pivot.pivot_x);
		draw_field_label(target, body, lang::get("object_editor.pivot_y"), m_pivot_y_field, area.x + pad);
		m_pivot_y.render(target, steppers);
		draw_count_readout(target, label, m_pivot_y_field, m_pivot.pivot_y);

		m_ground.render(target, checkbox_font(ctx.fonts, window_scale(ctx)), body, lang::get("object_editor.ground_layer"),
		                ui_colors::gold_label); // as the X and Y rows above it
		const int status_y = m_ground.bounds().y + row_h + line_gap;
		label.draw_text_centered(target, m_pivot_status, area.x, area.width, status_y, ui_colors::panel_hint);

		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		m_pivot_revert.render(target, buttons, ctx.dialog_button_faces(), lang::get("object_editor.pivot_revert"));
		m_pivot_save.render(target, buttons, ctx.dialog_button_faces(), lang::get("object_editor.pivot_save"));
	}

	void object_editor_dialog::render_place(renderer& target, const rect& area, screen_context& ctx)
	{
		// virtual: only the cards the scroll view shows are drawn (m_cards_drawn reports how many)
		font& label = ctx.dialog_font_label;
		const row_list::item_range shown = m_cards.visible_items();
		m_cards_drawn = 0;
		for (int index = shown.first; index < shown.end; ++index)
		{
			const rect card = m_cards.item_rect(index);
			const row_state state = m_cards.state_of(index);
			draw_pane_box(target, card, ui_colors::card_fill,
			              state == row_state::normal ? ui_colors::card_border : ui_colors::card_border_hover);
			if (state == row_state::selected)
			{
				draw_row_wash(target, card, state);
			}
			const std::size_t slot = static_cast<std::size_t>(index);
			const rect art_box{card.x + card_pad, card.y + card_pad, card.width - 2 * card_pad, card_art_height};
			if (m_card_art)
			{
				m_card_art(target, m_catalog[slot], art_box);
			}
			label.draw_text_centered(target, m_card_labels[slot], card.x, card.width, art_box.y + art_box.height + card_pad,
			                         ui_colors::panel_body);
			++m_cards_drawn;
		}
		if (m_catalog.empty())
		{
			draw_empty_notice(target, m_place_notice, lang::get("object_editor.place_empty"), ctx, area);
		}
	}

	int object_editor_dialog::page_footer_height(int page) const
	{
		return page == place_page_index ? m_place_footer_h : 0;
	}

	void object_editor_dialog::place_footer_buttons(const rect& footer, screen_context& /*ctx*/)
	{
		const rect band = place_counts_band(footer);
		m_stop.place_in_footer(band, footer_edge::right);
		m_remove_last.place_in_footer(band, footer_edge::right, m_stop.frame_size().width + kit_button::pair_gap);
		const rect pick = place_pick_band(footer);
		const int step = m_pick_revert.frame_size().width + kit_button::pair_gap;
		m_pick_revert.place_in_footer(pick, footer_edge::right);
		m_pick_remove.place_in_footer(pick, footer_edge::right, step);
		m_pick_move.place_in_footer(pick, footer_edge::right, 2 * step);
	}

	rect object_editor_dialog::place_counts_band(const rect& footer) const
	{
		const int band_h = footer_band_height(m_stop.frame_size().height);
		return rect{footer.x, footer.y + footer.height - band_h, footer.width, band_h};
	}

	rect object_editor_dialog::place_pick_band(const rect& footer) const
	{
		const rect counts = place_counts_band(footer);
		return rect{counts.x, counts.y - counts.height, counts.width, counts.height};
	}

	void object_editor_dialog::render_page_footer(renderer& target, int page, const rect& footer, screen_context& ctx)
	{
		if (page != place_page_index)
		{
			return;
		}
		place_footer_buttons(footer, ctx);
		draw_footer_rule(target, footer);
		font& label = ctx.dialog_font_label;
		const std::string_view status = !m_place_status.empty() ? std::string_view(m_place_status)
		                                                        : lang::get("object_editor.place_hint");
		label.draw_text_centered(target, status, footer.x, footer.width, footer.y + footer_band_pad,
		                         ui_colors::panel_hint);
		draw_footer_text(target, label, m_place_counts, place_counts_band(footer), footer_edge::left,
		                 ui_colors::panel_body);
		draw_footer_text(target, label, m_pick_text, place_pick_band(footer), footer_edge::left,
		                 m_pick.display_id != 0 ? ui_colors::panel_body : ui_colors::panel_hint);
		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		m_remove_last.render(target, buttons, ctx.dialog_button_faces(), lang::get("object_editor.remove_last"));
		m_stop.render(target, buttons, ctx.dialog_button_faces(), lang::get("object_editor.stop_placing"));
		m_pick_move.render(target, buttons, ctx.dialog_button_faces(), lang::get("object_editor.pick_move"));
		m_pick_remove.render(target, buttons, ctx.dialog_button_faces(), lang::get("object_editor.pick_remove"));
		m_pick_revert.render(target, buttons, ctx.dialog_button_faces(), lang::get("object_editor.pick_revert"));
	}

	bool object_editor_dialog::handle_page_footer_event(const event& incoming, int page, const rect& footer,
	                                                    screen_context& ctx)
	{
		if (page != place_page_index)
		{
			return false;
		}
		place_footer_buttons(footer, ctx);
		return press_button(m_remove_last, incoming, ctx, *this, &object_editor_dialog::remove_last) ||
		       press_button(m_stop, incoming, ctx, *this, &object_editor_dialog::stop_placing) ||
		       press_button(m_pick_move, incoming, ctx, *this, &object_editor_dialog::pick_move) ||
		       press_button(m_pick_remove, incoming, ctx, *this, &object_editor_dialog::pick_remove) ||
		       press_button(m_pick_revert, incoming, ctx, *this, &object_editor_dialog::pick_revert);
	}

	void object_editor_dialog::render_shadow(renderer& target, const rect& area, screen_context& ctx)
	{
		font& label = ctx.dialog_font_label;
		font& body = ctx.dialog_font_regular;

		label.draw_text_centered(target, m_heading, area.x, area.width, area.y + pad, ui_colors::panel_hint);

		m_casts.render(target, checkbox_font(ctx.fonts, window_scale(ctx)), body, lang::get("shadow_editor.casts"));

		sprite& steppers = ctx.ui_widgets[ui_widgets::steppers];
		for (const knob_row& row : m_knobs)
		{
			draw_field_label(target, body, lang::get(row.lang_key), row.field, area.x + pad);
			row.stepper.render(target, steppers);
			draw_count_readout(target, label, row.field, row.get(m_entry));
		}

		const rect& time_bounds = m_time.bounds();
		draw_field_label(target, body, lang::get("shadow_editor.time"), rect{time_bounds.x, time_bounds.y, 0, row_h},
		                 area.x + pad);
		m_time.render(target, ctx.ui_widgets[ui_widgets::scrollbar], label);

		const int status_y = m_time.bounds().y + row_h + line_gap;
		label.draw_text_centered(target, m_status, area.x, area.width, status_y, ui_colors::panel_hint);

		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		m_add.render(target, buttons, ctx.dialog_button_faces(), lang::get("shadow_editor.add"));
		m_remove.render(target, buttons, ctx.dialog_button_faces(), lang::get("shadow_editor.remove"));
		m_revert.render(target, buttons, ctx.dialog_button_faces(), lang::get("shadow_editor.revert"));
		m_save.render(target, buttons, ctx.dialog_button_faces(), lang::get("shadow_editor.save"));
		m_close.render(target, buttons, ctx.dialog_button_faces(), lang::get("shadow_editor.close"));
	}

	void object_editor_dialog::render_footprint(renderer& target, const rect& area, screen_context& ctx)
	{
		font& label = ctx.dialog_font_label;
		font& body = ctx.dialog_font_regular;
		const int step = label.get_line_height() + line_gap;
		int y = area.y + pad;
		label.draw_text_centered(target, m_type_text, area.x, area.width, y, ui_colors::panel_hint);
		y += step;
		body.draw_text_centered(target, m_tiles_text, area.x, area.width, y, ui_colors::panel_body);
		y += step;
		body.draw_text_centered(target, lang::get("object_editor.footprint_hint"), area.x, area.width, y,
		                        ui_colors::panel_body);
		y += step;
		body.draw_text_centered(target, lang::get("object_editor.footprint_pick_hint"), area.x, area.width, y,
		                        ui_colors::panel_body);
		y += step;
		label.draw_text_centered(target, m_status, area.x, area.width, y, ui_colors::panel_hint);

		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		m_revert_type.render(target, buttons, ctx.dialog_button_faces(), footprint_revert_label());
		m_clear.render(target, buttons, ctx.dialog_button_faces(), lang::get("object_editor.footprint_clear"));
		m_footprint_close.render(target, buttons, ctx.dialog_button_faces(), lang::get("shadow_editor.close"));
	}

	bool object_editor_dialog::handle_page_event(const event& incoming, int page, screen_context& ctx)
	{
		if (page == pivot_page_index)
		{
			return handle_pivot_event(incoming, ctx);
		}
		if (page == place_page_index)
		{
			return handle_place_event(incoming, ctx);
		}
		if (!m_has_target)
		{
			return false; // the notice alone: nothing to edit until a pick
		}
		return page == footprint_page_index ? handle_footprint_event(incoming, ctx) : handle_shadow_event(incoming, ctx);
	}

	bool object_editor_dialog::handle_pivot_event(const event& incoming, screen_context& ctx)
	{
		if (m_pivot.display_id == 0)
		{
			return false;
		}
		if (press_button(m_pivot_revert, incoming, ctx, *this, &object_editor_dialog::pivot_revert) ||
		    press_button(m_pivot_save, incoming, ctx, *this, &object_editor_dialog::pivot_save))
		{
			return true;
		}
		bool ground_changed = false;
		if (m_ground.handle_event(incoming, ground_changed))
		{
			if (ground_changed && m_on_ground)
			{
				m_on_ground(m_ground.value()); // the owner pushes the view back, so a failed save restores the box
			}
			return true;
		}
		std::array<std::pair<kit_stepper*, bool>, 2> axes{{{&m_pivot_x, true}, {&m_pivot_y, false}}};
		for (const auto& [stepper, horizontal] : axes)
		{
			stepper_step fired;
			if (stepper->handle_event(incoming, fired))
			{
				if (fired.direction != 0 && m_on_pivot_nudge)
				{
					m_on_pivot_nudge(horizontal ? fired.direction : 0, horizontal ? 0 : fired.direction);
				}
				return true;
			}
		}
		return false;
	}

	bool object_editor_dialog::handle_place_event(const event& incoming, screen_context& /*ctx*/)
	{
		m_cards.track_hover(incoming);
		// a card is a selector: it picks on the press (the kit rule); the armed card again disarms
		const int pressed = m_cards.pressed_item(incoming);
		if (pressed < 0)
		{
			return false;
		}
		const std::uint16_t display_id = m_catalog[static_cast<std::size_t>(pressed)];
		if (display_id == m_armed)
		{
			stop_placing();
			return true;
		}
		m_armed = display_id;
		m_cards.set_selected(pressed);
		m_stop.set_enabled(true);
		m_place_status = lang::format("object_editor.place_armed", {std::to_string(display_id)});
		if (m_on_arm)
		{
			m_on_arm(display_id);
		}
		return true;
	}

	bool object_editor_dialog::handle_footprint_event(const event& incoming, screen_context& ctx)
	{
		return press_button(m_revert_type, incoming, ctx, *this, &object_editor_dialog::revert_type) ||
		       press_button(m_clear, incoming, ctx, *this, &object_editor_dialog::clear_request) ||
		       press_button(m_footprint_close, incoming, ctx, *this, &object_editor_dialog::request_close);
	}

	bool object_editor_dialog::handle_shadow_event(const event& incoming, screen_context& ctx)
	{
		if (press_button(m_add, incoming, ctx, *this, &object_editor_dialog::add_shadow) ||
		    press_button(m_remove, incoming, ctx, *this, &object_editor_dialog::remove_shadow) ||
		    press_button(m_revert, incoming, ctx, *this, &object_editor_dialog::revert) ||
		    press_button(m_save, incoming, ctx, *this, &object_editor_dialog::save) ||
		    press_button(m_close, incoming, ctx, *this, &object_editor_dialog::request_close))
		{
			return true;
		}
		bool changed = false;
		if (m_casts.handle_event(incoming, changed))
		{
			if (changed)
			{
				m_entry.casts = m_casts.value();
				push_edit();
			}
			return true;
		}
		if (m_time.handle_event(incoming, changed))
		{
			if (changed)
			{
				m_time_text = time_text(m_time.value());
			}
			if (changed && m_on_time)
			{
				m_on_time(static_cast<double>(m_time.value()));
			}
			return true;
		}
		for (knob_row& row : m_knobs)
		{
			stepper_step fired;
			if (row.stepper.handle_event(incoming, fired))
			{
				if (fired.direction != 0)
				{
					apply_knob(row, fired.direction);
				}
				return true;
			}
		}
		return false;
	}

	void object_editor_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
	{
		if (place_page())
		{
			// only the cards the scroll view shows, as drawn: the grid is virtual
			const row_list::item_range shown = m_cards.visible_items();
			for (int index = shown.first; index < shown.end; ++index)
			{
				const std::size_t slot = static_cast<std::size_t>(index);
				add_widget_value(out, "card_" + m_card_labels[slot], widget_kind::list_item, m_card_labels[slot],
				                 m_cards.item_rect(index),
				                 m_catalog[slot] == m_armed && m_armed != 0 ? "selected" : "");
			}
			place_footer_buttons(agent_footer_rect(ctx), ctx);
			add_widget(out, "remove_last", widget_kind::button, lang::get("object_editor.remove_last"),
			           m_remove_last.bounds(), m_remove_last.enabled());
			add_widget(out, "stop_placing", widget_kind::button, lang::get("object_editor.stop_placing"),
			           m_stop.bounds(), m_stop.enabled());
			add_widget(out, "pick_move", widget_kind::button, lang::get("object_editor.pick_move"), m_pick_move.bounds(),
			           m_pick_move.enabled());
			add_widget(out, "pick_remove", widget_kind::button, lang::get("object_editor.pick_remove"),
			           m_pick_remove.bounds(), m_pick_remove.enabled());
			add_widget(out, "pick_revert", widget_kind::button, lang::get("object_editor.pick_revert"),
			           m_pick_revert.bounds(), m_pick_revert.enabled());
			return;
		}
		if (pivot_page())
		{
			if (m_pivot.display_id == 0)
			{
				return;
			}
			const std::string x_value = std::to_string(m_pivot.pivot_x);
			const std::string y_value = std::to_string(m_pivot.pivot_y);
			add_widget_value(out, "pivot_x_minus", widget_kind::button, lang::get("object_editor.pivot_x"),
			                 m_pivot_x.decrement_bounds(), x_value);
			add_widget_value(out, "pivot_x_plus", widget_kind::button, lang::get("object_editor.pivot_x"),
			                 m_pivot_x.increment_bounds(), x_value);
			add_widget_value(out, "pivot_y_minus", widget_kind::button, lang::get("object_editor.pivot_y"),
			                 m_pivot_y.decrement_bounds(), y_value);
			add_widget_value(out, "pivot_y_plus", widget_kind::button, lang::get("object_editor.pivot_y"),
			                 m_pivot_y.increment_bounds(), y_value);
			add_widget(out, "pivot_revert", widget_kind::button, lang::get("object_editor.pivot_revert"),
			           m_pivot_revert.bounds(), m_pivot_revert.enabled());
			add_widget(out, "pivot_save", widget_kind::button, lang::get("object_editor.pivot_save"),
			           m_pivot_save.bounds(), m_pivot_save.enabled());
			add_widget_value(out, "ground_layer", widget_kind::checkbox, lang::get("object_editor.ground_layer"),
			                 m_ground.bounds(), std::string(checkbox_value(m_ground.value())));
			return;
		}
		if (!m_has_target)
		{
			return;
		}
		if (footprint_page())
		{
			add_widget(out, "footprint_revert", widget_kind::button, footprint_revert_label(),
			           m_revert_type.bounds(), m_revert_type.enabled());
			add_widget(out, "footprint_clear", widget_kind::button, lang::get("object_editor.footprint_clear"),
			           m_clear.bounds(), m_clear.enabled());
			add_widget(out, "done", widget_kind::button, lang::get("shadow_editor.close"), m_footprint_close.bounds());
			return;
		}
		add_widget_value(out, "casts", widget_kind::checkbox, lang::get("shadow_editor.casts"), m_casts.bounds(),
		                 std::string(checkbox_value(m_casts.value())));
		for (const knob_row& row : m_knobs)
		{
			const std::string stem(row.id);
			const std::string value = std::to_string(row.get(m_entry));
			add_widget_value(out, stem + "_minus", widget_kind::button, lang::get(row.lang_key),
			                 row.stepper.decrement_bounds(), value, row.get(m_entry) > row.low);
			add_widget_value(out, stem + "_plus", widget_kind::button, lang::get(row.lang_key),
			                 row.stepper.increment_bounds(), value, row.get(m_entry) < row.high);
		}
		add_widget_value(out, "time", widget_kind::slider, lang::get("shadow_editor.time"), m_time.bounds(),
		                 m_time_text);
		if (!out.empty())
		{
			out.back().track = m_time.track_rect();
			out.back().thumb = m_time.thumb_rect();
		}
		add_widget(out, "add", widget_kind::button, lang::get("shadow_editor.add"), m_add.bounds(), m_add.enabled());
		add_widget(out, "remove", widget_kind::button, lang::get("shadow_editor.remove"), m_remove.bounds(),
		           m_remove.enabled());
		add_widget(out, "revert", widget_kind::button, lang::get("shadow_editor.revert"), m_revert.bounds());
		add_widget(out, "save", widget_kind::button, lang::get("shadow_editor.save"), m_save.bounds());
		add_widget(out, "done", widget_kind::button, lang::get("shadow_editor.close"), m_close.bounds());
	}

	void object_editor_dialog::cancel_page_press()
	{
		m_add.cancel_press();
		m_remove.cancel_press();
		m_revert.cancel_press();
		m_save.cancel_press();
		m_close.cancel_press();
		m_revert_type.cancel_press();
		m_clear.cancel_press();
		m_footprint_close.cancel_press();
		m_casts.cancel_press();
		m_time.cancel_press();
		m_pivot_x.cancel_press();
		m_pivot_y.cancel_press();
		m_pivot_revert.cancel_press();
		m_pivot_save.cancel_press();
		m_ground.cancel_press();
		m_remove_last.cancel_press();
		m_stop.cancel_press();
		m_pick_move.cancel_press();
		m_pick_remove.cancel_press();
		m_pick_revert.cancel_press();
		for (knob_row& row : m_knobs)
		{
			row.stepper.cancel_press();
		}
	}

} // namespace hb::client

#endif
