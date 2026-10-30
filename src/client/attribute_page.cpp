#include "attribute_page.h"

#include "content_box.h"
#include "events.h"
#include "font.h"
#include "lang.h"
#include "screen.h"
#include "sound_manager.h"
#include "sprite.h"
#include "ui_colors.h"
#include "ui_layout.h" // draw_pane_box, draw_footer_rule

#include <algorithm>
#include <string>

namespace hb::client
{

	attribute_page::attribute_page()
	{
		m_steppers.fill(kit_stepper{stepper_glyphs::minus_plus, true}); // the middle-button hold repeats
	}

	void attribute_page::set_state(const attribute_values& attributes, int unspent, int cap, int total_max)
	{
		m_attributes = attributes;
		m_unspent = unspent;
		m_cap = cap;
		m_total_max = total_max;
		// a lowered per-stat cap trims each stage to the headroom left under it
		for (std::size_t i = 0; i < m_staged.size(); ++i)
		{
			m_staged[i] = std::clamp(m_staged[i], 0, std::max(0, m_cap - m_attributes[i]));
		}
		// drop a stage the pool or the total max no longer covers, so the UI never submits more than the server takes
		if (staged_total() > spend_limit())
		{
			m_staged.fill(0);
		}
	}

	int attribute_page::staged_total() const
	{
		int total = 0;
		for (const int staged : m_staged)
		{
			total += staged;
		}
		return total;
	}

	int attribute_page::spend_limit() const
	{
		int attribute_sum = 0;
		for (const int value : m_attributes)
		{
			attribute_sum += value;
		}
		return std::min(m_unspent, std::max(0, m_total_max - attribute_sum));
	}

	int attribute_page::points_remaining() const
	{
		return spend_limit() - staged_total();
	}

	bool attribute_page::can_add(std::size_t index) const
	{
		return points_remaining() > 0 && m_attributes[index] + m_staged[index] < m_cap;
	}

	int attribute_page::click_step(screen_context& ctx, int stat_index, bool is_plus) const
	{
		const auto idx = static_cast<std::size_t>(stat_index);
		if (ctx.ctrl_down && ctx.shift_down)
		{
			return is_plus ? points_remaining() : m_staged[idx];
		}
		// the kit's 1 / 5 / 10 (the same numbers this page always used); only Ctrl+Shift stays the page's own "all"
		return kit_stepper::click_amount(input_modifiers{ctx.shift_down, ctx.ctrl_down, false});
	}

	void attribute_page::stage_plus(int stat_index, int amount)
	{
		const auto idx = static_cast<std::size_t>(stat_index);
		const int room_pool = points_remaining();                         // points still spendable
		const int room_cap = m_cap - (m_attributes[idx] + m_staged[idx]); // headroom under the per-stat cap
		m_staged[idx] += std::max(0, std::min({amount, room_pool, room_cap}));
	}

	void attribute_page::stage_minus(int stat_index, int amount)
	{
		const auto idx = static_cast<std::size_t>(stat_index);
		m_staged[idx] -= std::max(0, std::min(amount, m_staged[idx])); // never below what is staged this session
	}

	std::string attribute_page::hint_text(std::size_t index) const
	{
		if (index == dexterity_row)
		{
			return lang::format("levelup.stat_hint",
			                    {lang::get("charsheet.hit_ratio"), std::to_string(m_hit_ratio)});
		}
		if (index == agility_row)
		{
			return lang::format("levelup.stat_hint", {lang::get("charsheet.dodge"), std::to_string(m_dodge)});
		}
		return {};
	}

	void attribute_page::measure(screen_context& /*ctx*/)
	{
		m_footer_height = footer_band_height(m_apply.frame_size().height);
	}

	void attribute_page::layout(const rect& area, screen_context& ctx)
	{
		if (!m_label_stamp.current(ctx.dialog_font_regular) || !m_value_stamp.current(ctx.dialog_font_bold))
		{
			m_label_column = 0;
			for (const std::string_view id : attribute_lang_ids)
			{
				m_label_column = std::max(m_label_column, ctx.dialog_font_regular.measure_text(lang::get(id)));
			}
			m_value_width = ctx.dialog_font_bold.measure_text(value_sample);
			m_label_stamp.take(ctx.dialog_font_regular);
			m_value_stamp.take(ctx.dialog_font_bold);
		}
		m_box = area;
		const int inner_x = area.x + pane_pad;
		const int inner_w = std::max(0, area.width - 2 * pane_pad);
		const int line_h = ctx.dialog_font_bold.get_line_height();
		m_points_line = rect{inner_x, area.y + pane_pad, inner_w, line_h};
		const int rows_top = m_points_line.y + line_h + header_gap;
		const int rows_h = std::max(0, (area.y + area.height - pane_pad) - rows_top);
		const int row_h = std::min(row_h_max, rows_h / attribute_rows);
		const int value_right = inner_x + m_label_column + column_gap + m_value_width;
		const int steppers_x = value_right + column_gap;
		m_hint_right = inner_x + inner_w;
		for (int i = 0; i < attribute_rows; ++i)
		{
			const auto idx = static_cast<std::size_t>(i);
			m_rows[idx] = rect{inner_x, rows_top + i * row_h, inner_w, row_h};
			m_value_right[idx] = value_right;
			const int stud_y = m_rows[idx].y + (row_h - stepper_size) / 2;
			// the mockup's order: [-] then [+]
			m_steppers[idx].place(rect{steppers_x, stud_y, stepper_size, stepper_size},
			                      rect{steppers_x + stepper_size + stepper_gap, stud_y, stepper_size, stepper_size});
			// + spends from the pool while points remain under the cap; - refunds only a point staged on THIS stat
			m_steppers[idx].set_enabled(m_staged[idx] > 0, can_add(idx));
		}
	}

	void attribute_page::render(renderer& target, screen_context& ctx)
	{
		draw_pane_box(target, m_box);
		font& body = ctx.dialog_font_regular;
		font& strong = ctx.dialog_font_bold;
		sprite& steppers = ctx.ui_widgets[ui_widgets::steppers];

		// the running pool: how many points are left to spend after the staged batch
		const int remaining = points_remaining();
		strong.draw_text(target,
		                 lang::format("levelup.points_to_spend", {std::to_string(remaining)}),
		                 m_points_line.x, m_points_line.y, ui_colors::gold_title);

		for (int i = 0; i < attribute_rows; ++i)
		{
			const auto idx = static_cast<std::size_t>(i);
			const rect& row = m_rows[idx];
			// the projected value (current + staged); highlighted while a spend is staged onto it
			const int projected = m_attributes[idx] + m_staged[idx];
			const std::string value =
				m_staged[idx] > 0
					? lang::format("levelup.staged_value", {std::to_string(projected), std::to_string(m_staged[idx])})
					: std::to_string(projected);
			const label_value_style style{.label_ink = ui_colors::panel_hint,
			                              .value_ink = m_staged[idx] > 0 ? ui_colors::dialog_good : ui_colors::panel_body};
			m_value_line.draw(target, body, lang::get(attribute_lang_ids[idx]), strong, value, row, m_value_right[idx],
			                  style);
			m_steppers[idx].render(target, steppers);
			const std::string hint = hint_text(idx);
			if (!hint.empty())
			{
				ctx.dialog_font_label.draw_text(target, hint, m_hint_right - ctx.dialog_font_label.measure_text(hint),
				                                row.y + (row.height - ctx.dialog_font_label.get_line_height()) / 2,
				                                ui_colors::panel_hint);
			}
		}
	}

	bool attribute_page::handle_event(const event& incoming, screen_context& ctx)
	{
		// every stepper hears the event (a release lets go of another row's stale press)
		bool consumed = false;
		for (int i = 0; i < attribute_rows; ++i)
		{
			stepper_step step;
			consumed = m_steppers[static_cast<std::size_t>(i)].handle_event(incoming, step) || consumed;
			if (step.direction == 0)
			{
				continue;
			}
			// a left click stages the modifier amount; the middle-button hold steps by one
			const bool is_plus = step.direction > 0;
			const int amount = step.from_hold ? kit_stepper::step_plain : click_step(ctx, i, is_plus);
			if (is_plus)
			{
				stage_plus(i, amount);
			}
			else
			{
				stage_minus(i, amount);
			}
		}
		return consumed;
	}

	void attribute_page::place_buttons(const rect& footer)
	{
		const int by = footer.y + (footer.height - m_apply.frame_size().height) / 2;
		kit_button::place_centred_pair(m_apply, m_reset, footer, by, button_gap);
		m_apply.set_enabled(staged_total() > 0); // Apply with nothing staged would be a silent no-op
		m_reset.set_enabled(staged_total() > 0);
	}

	void attribute_page::render_footer(renderer& target, const rect& footer, screen_context& ctx)
	{
		draw_footer_rule(target, footer);
		place_buttons(footer);
		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		m_apply.render(target, buttons, ctx.dialog_font_label, lang::get("levelup.apply"));
		m_reset.render(target, buttons, ctx.dialog_font_label, lang::get("levelup.reset"));
	}

	bool attribute_page::handle_footer_event(const event& incoming, const rect& footer, screen_context& ctx)
	{
		place_buttons(footer);
		bool activated = false;
		if (m_apply.handle_event(incoming, ctx.audio, activated))
		{
			if (activated && staged_total() > 0 && m_on_apply)
			{
				m_on_apply(m_staged);
				m_staged.fill(0); // the server's authoritative reply re-syncs; a rejected batch simply reverts
			}
			return true;
		}
		if (m_reset.handle_event(incoming, ctx.audio, activated))
		{
			if (activated)
			{
				m_staged.fill(0);
			}
			return true;
		}
		return false;
	}

	void attribute_page::update(double step_seconds)
	{
		for (int i = 0; i < attribute_rows; ++i)
		{
			const int steps = m_steppers[static_cast<std::size_t>(i)].update(step_seconds);
			if (steps > 0)
			{
				stage_plus(i, steps);
			}
			else if (steps < 0)
			{
				stage_minus(i, -steps);
			}
		}
	}

	bool attribute_page::capturing() const
	{
		for (const kit_stepper& stepper : m_steppers)
		{
			if (stepper.holding())
			{
				return true;
			}
		}
		return false;
	}

	void attribute_page::cancel_press()
	{
		m_apply.cancel_press();
		m_reset.cancel_press();
		for (kit_stepper& stepper : m_steppers)
		{
			stepper.cancel_press(); // a middle-button hold stops repeating
		}
	}

#ifdef DEF_CLAUDE_TESTING
	void attribute_page::agent_widgets(std::vector<agent_widget>& out, const rect& footer)
	{
		// the same enable the studs are DRAWN lit or dim by, so the report and the art agree; value = projected
		for (int i = 0; i < attribute_rows; ++i)
		{
			const auto idx = static_cast<std::size_t>(i);
			const std::string value = std::to_string(m_attributes[idx] + m_staged[idx]);
			add_widget_value(out, std::string(attribute_short_ids[idx]) + "_plus", widget_kind::button,
			                 lang::get(attribute_lang_ids[idx]), m_steppers[idx].increment_bounds(), value, can_add(idx));
			add_widget_value(out, std::string(attribute_short_ids[idx]) + "_minus", widget_kind::button,
			                 lang::get(attribute_lang_ids[idx]), m_steppers[idx].decrement_bounds(), value,
			                 m_staged[idx] > 0);
		}
		place_buttons(footer);
		// value = the points still to spend
		add_widget_value(out, "apply", widget_kind::button, lang::get("levelup.apply"), m_apply.bounds(),
		                 std::to_string(points_remaining()), m_apply.enabled());
		add_widget_value(out, "reset", widget_kind::button, lang::get("levelup.reset"), m_reset.bounds(),
		                 std::to_string(points_remaining()), m_reset.enabled());
	}
#endif

} // namespace hb::client
