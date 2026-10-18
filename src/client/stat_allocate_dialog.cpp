#include "stat_allocate_dialog.h"

#include "asset_ids.h"
#include "sound_manager.h"
#include "content_box.h" // kit_button
#include "font.h"
#include "lang.h"
#include "screen.h"
#include "sprite.h"
#include "ui_colors.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	stat_allocate_dialog::stat_allocate_dialog()
		: closable_dialog(dialog_id::stat_allocate, std::string(lang::get("levelup.title")), dialog_tier::normal)
	{
		set_size(panel_width, panel_height);
		m_steppers.fill(kit_stepper{stepper_glyphs::minus_plus, true}); // the middle-button hold repeats
	}

	void stat_allocate_dialog::set_state(const attribute_values& attributes, int unspent, int cap, int total_max)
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

	int stat_allocate_dialog::staged_total() const
	{
		int total = 0;
		for (const int staged : m_staged)
		{
			total += staged;
		}
		return total;
	}

	int stat_allocate_dialog::spend_limit() const
	{
		int attribute_sum = 0;
		for (const int value : m_attributes)
		{
			attribute_sum += value;
		}
		return std::min(m_unspent, std::max(0, m_total_max - attribute_sum));
	}

	int stat_allocate_dialog::points_remaining() const
	{
		return spend_limit() - staged_total();
	}

	int stat_allocate_dialog::click_step(screen_context& ctx, int stat_index, bool is_plus) const
	{
		const auto idx = static_cast<std::size_t>(stat_index);
		if (ctx.ctrl_down && ctx.shift_down)
		{
			return is_plus ? points_remaining() : m_staged[idx];
		}
		if (ctx.shift_down)
		{
			return shift_step;
		}
		if (ctx.ctrl_down)
		{
			return ctrl_step;
		}
		return plain_step;
	}

	void stat_allocate_dialog::stage_plus(int stat_index, int amount)
	{
		const auto idx = static_cast<std::size_t>(stat_index);
		const int room_pool = points_remaining();                          // points still spendable
		const int room_cap = m_cap - (m_attributes[idx] + m_staged[idx]); // headroom under the per-stat cap
		const int add = std::max(0, std::min({amount, room_pool, room_cap}));
		m_staged[idx] += add;
	}

	void stat_allocate_dialog::stage_minus(int stat_index, int amount)
	{
		const auto idx = static_cast<std::size_t>(stat_index);
		const int refund = std::max(0, std::min(amount, m_staged[idx])); // never below what is staged this session
		m_staged[idx] -= refund;
	}

	void stat_allocate_dialog::update(double step_seconds)
	{
		closable_dialog::update(step_seconds);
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

	bool stat_allocate_dialog::page_is_capturing() const
	{
		// a middle-button hold keeps the event stream, so its release is heard even off the stud
		for (const kit_stepper& stepper : m_steppers)
		{
			if (stepper.holding())
			{
				return true;
			}
		}
		return false;
	}

	int stat_allocate_dialog::page_content_height(int /*page*/) const
	{
		return 0; // fixed-size window, never scrolls (everything fits the content rect)
	}

	void stat_allocate_dialog::layout_page(int /*page*/, const rect& area, int /*top_y*/, screen_context& ctx)
	{
		const int rows_top = area.y + content_pad + points_line_h + header_gap;
		const int minus_x = area.x + area.width - content_pad - stepper_size;
		const int plus_x = minus_x - stepper_gap - stepper_size;
		for (int i = 0; i < attribute_rows; ++i)
		{
			const int row_y = rows_top + i * row_h;
			const int stud_y = row_y + (row_h - stepper_size) / 2;
			const auto idx = static_cast<std::size_t>(i);
			m_steppers[idx].place(rect{minus_x, stud_y, stepper_size, stepper_size},
			                      rect{plus_x, stud_y, stepper_size, stepper_size});
			// + spends from the pool while points remain under the cap; - refunds only a point staged on THIS stat
			const int projected = m_attributes[idx] + m_staged[idx];
			m_steppers[idx].set_enabled(m_staged[idx] > 0, points_remaining() > 0 && projected < m_cap);
		}
		// Apply / Reset, centred as a pair along the bottom
		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		const int by = area.y + area.height - m_apply.frame_size(buttons).height - btn_bottom_pad;
		kit_button::place_centred_pair(buttons, m_apply, m_reset, area, by, btn_gap);
	}

	void stat_allocate_dialog::render_contents(renderer& target, int /*page*/, const rect& area, screen_context& ctx)
	{
		font& body = ctx.dialog_font_regular;
		sprite& steppers = ctx.ui_widgets[ui_widgets::steppers];

		// the running pool: how many points are left to spend after the staged batch
		const int remaining = points_remaining();
		const std::string points =
			std::vformat(std::string(lang::get("levelup.points_to_spend")), std::make_format_args(remaining));
		body.draw_text(target, points, area.x + content_pad, area.y + content_pad, ui_colors::panel_hint);

		const int rows_top = area.y + content_pad + points_line_h + header_gap;
		for (int i = 0; i < attribute_rows; ++i)
		{
			const auto idx = static_cast<std::size_t>(i);
			const int row_y = rows_top + i * row_h;
			body.draw_text(target, lang::get(attribute_lang_ids[idx]), area.x + content_pad, row_y, ui_colors::panel_hint);
			// the projected value (current + staged); highlighted while a spend is staged onto it
			const int projected = m_attributes[idx] + m_staged[idx];
			const std::string value = m_staged[idx] > 0 ? std::format("{} (+{})", projected, m_staged[idx])
			                                             : std::format("{}", projected);
			const color& value_color = m_staged[idx] > 0 ? ui_colors::dialog_good : ui_colors::panel_body;
			const int value_right = m_steppers[idx].increment_bounds().x - stepper_gap;
			body.draw_text(target, value, value_right - body.measure_text(value), row_y, value_color);
			m_steppers[idx].render(target, steppers);
		}

		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		m_apply.render(target, buttons, ctx.dialog_font_label, lang::get("levelup.apply"));
		m_reset.render(target, buttons, ctx.dialog_font_label, lang::get("levelup.reset"));
	}

	bool stat_allocate_dialog::handle_page_event(const event& incoming, int /*page*/, screen_context& ctx)
	{
		bool activated = false;
		if (m_apply.handle_event(incoming, ctx.audio, activated))
		{
			if (activated)
			{
				if (staged_total() > 0 && m_on_apply)
				{
					m_on_apply(m_staged);
				}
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
			const int amount = step.from_hold ? plain_step : click_step(ctx, i, is_plus);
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

#ifdef DEF_CLAUDE_TESTING
	void stat_allocate_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
	{
		static_cast<void>(ctx);
		// the same can_add / can_refund the studs are DRAWN lit or dim by, so the report and the art agree
		const int remaining = points_remaining();
		for (int i = 0; i < attribute_rows; ++i)
		{
			const auto idx = static_cast<std::size_t>(i);
			const int projected = m_attributes[idx] + m_staged[idx];
			const std::string value = std::to_string(projected);
			add_widget_value(out, std::string(attribute_short_ids[idx]) + "_plus", widget_kind::button,
			                 lang::get(attribute_lang_ids[idx]), m_steppers[idx].increment_bounds(), value,
			                 remaining > 0 && projected < m_cap);
			add_widget_value(out, std::string(attribute_short_ids[idx]) + "_minus", widget_kind::button,
			                 lang::get(attribute_lang_ids[idx]), m_steppers[idx].decrement_bounds(), value,
			                 m_staged[idx] > 0);
		}
		// Apply with nothing staged is a silent no-op (it clicks, and sends nothing) - reported disabled
		add_widget(out, "apply", widget_kind::button, lang::get("levelup.apply"), m_apply.bounds(),
		           staged_total() > 0);
		add_widget(out, "reset", widget_kind::button, lang::get("levelup.reset"), m_reset.bounds(),
		           staged_total() > 0);
	}
#endif

	void stat_allocate_dialog::cancel_page_press()
	{
		m_apply.cancel_press();
		m_reset.cancel_press();
		for (kit_stepper& stepper : m_steppers)
		{
			stepper.cancel_press(); // a middle-button hold stops repeating
		}
	}

} // namespace hb::client
