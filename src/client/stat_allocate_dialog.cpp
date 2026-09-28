#include "stat_allocate_dialog.h"

#include "asset_ids.h"
#include "sound_manager.h"
#include "content_box.h" // draw_kit_button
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
	namespace
	{

		constexpr int view_height = 480; // the UI view is 480 tall; the window centres vertically in it
		constexpr int panel_width = 236;
		constexpr int panel_height = 268;

		constexpr int content_pad = 6;   // inner padding from the content-rect edges
		constexpr int points_line_h = 16; // the "points to spend" header line
		constexpr int header_gap = 6;
		constexpr int row_h = 18;         // one stat row
		constexpr int stepper_size = 14;  // +/- stud, scaled from the shared 30px art (like character creation)
		constexpr int stepper_gap = 6;    // between the + and - studs
		constexpr int btn_w = 74;         // kit_btn_l
		constexpr int btn_h = 17;
		constexpr int btn_gap = 8;
		constexpr int btn_bottom_pad = 8;

		// the seven primary attributes in canonical order (str, vit, dex, int, mag, spi, agi); reuse the character-
		// creation stat names (full words - there is room here).
		constexpr std::array<std::string_view, 7> stat_lang_ids{"charcreate.strength",     "charcreate.vitality",
		                                                        "charcreate.dexterity",    "charcreate.intelligence",
		                                                        "charcreate.magic",        "charcreate.spirit",
		                                                        "charcreate.agility"};

	} // namespace

	stat_allocate_dialog::stat_allocate_dialog()
		: closable_dialog(dialog_id::stat_allocate, std::string(lang::get("levelup.title")), dialog_tier::normal)
	{
		set_size(panel_width, panel_height);
	}

	void stat_allocate_dialog::on_open(screen_context& ctx)
	{
		center_in(ctx.target.ui_width(), view_height);
	}

	void stat_allocate_dialog::set_state(const std::array<int, 7>& attributes, int unspent, int cap)
	{
		m_attributes = attributes;
		m_unspent = unspent;
		m_cap = cap;
		// drop any staged spend that no longer fits the authoritative pool (e.g. the server rejected part of a
		// prior batch, or the cap moved), so the UI can never submit more than the server would accept.
		if (staged_total() > m_unspent)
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

	int stat_allocate_dialog::points_remaining() const
	{
		return m_unspent - staged_total();
	}

	int stat_allocate_dialog::click_step(screen_context& ctx, int stat_index, bool is_plus) const
	{
		const auto idx = static_cast<std::size_t>(stat_index);
		// Ctrl+Shift = all (the whole remaining pool for +, or every staged point for -); Shift = 10; Ctrl = 5.
		if (ctx.ctrl_down && ctx.shift_down)
		{
			return is_plus ? points_remaining() : m_staged[idx];
		}
		if (ctx.shift_down)
		{
			return 10;
		}
		if (ctx.ctrl_down)
		{
			return 5;
		}
		return 1;
	}

	void stat_allocate_dialog::stage_plus(int stat_index, int amount)
	{
		const auto idx = static_cast<std::size_t>(stat_index);
		const int room_pool = points_remaining();                          // points still unspent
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
		if (m_middle_plus < 0 && m_middle_minus < 0)
		{
			return;
		}
		constexpr double repeat_interval = 0.1; // the middle-button hold steps by 1 every 100ms, ignoring modifiers
		m_repeat_accum += step_seconds;
		while (m_repeat_accum >= repeat_interval)
		{
			m_repeat_accum -= repeat_interval;
			if (m_middle_plus >= 0)
			{
				stage_plus(m_middle_plus, 1);
			}
			else if (m_middle_minus >= 0)
			{
				stage_minus(m_middle_minus, 1);
			}
		}
	}

	int stat_allocate_dialog::page_content_height(int /*page*/) const
	{
		return 0; // fixed-size window, never scrolls (everything fits the content rect)
	}

	void stat_allocate_dialog::layout_page(int /*page*/, const rect& area, int /*top_y*/, screen_context& /*ctx*/)
	{
		const int rows_top = area.y + content_pad + points_line_h + header_gap;
		const int minus_x = area.x + area.width - content_pad - stepper_size;
		const int plus_x = minus_x - stepper_gap - stepper_size;
		for (int i = 0; i < 7; ++i)
		{
			const int row_y = rows_top + i * row_h;
			const int stud_y = row_y + (row_h - stepper_size) / 2;
			m_plus_rects[static_cast<std::size_t>(i)] = rect{plus_x, stud_y, stepper_size, stepper_size};
			m_minus_rects[static_cast<std::size_t>(i)] = rect{minus_x, stud_y, stepper_size, stepper_size};
		}
		// Apply / Reset, centred as a pair along the bottom
		const int pair_w = 2 * btn_w + btn_gap;
		const int by = area.y + area.height - btn_h - btn_bottom_pad;
		const int bx = area.x + (area.width - pair_w) / 2;
		m_apply_rect = rect{bx, by, btn_w, btn_h};
		m_reset_rect = rect{bx + btn_w + btn_gap, by, btn_w, btn_h};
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

		const auto draw_stud = [&](const rect& r, std::size_t base_frame, bool enabled, bool hovered)
		{
			std::size_t frame = base_frame;
			if (enabled && hovered)
			{
				frame = base_frame + 1;
			}
			steppers.draw_scaled(target, frame, r);
		};

		const int rows_top = area.y + content_pad + points_line_h + header_gap;
		for (int i = 0; i < 7; ++i)
		{
			const auto idx = static_cast<std::size_t>(i);
			const int row_y = rows_top + i * row_h;
			body.draw_text(target, lang::get(stat_lang_ids[idx]), area.x + content_pad, row_y, ui_colors::panel_hint);
			// the projected value (current + staged); highlighted while a spend is staged onto it
			const int projected = m_attributes[idx] + m_staged[idx];
			const std::string value = m_staged[idx] > 0 ? std::format("{} (+{})", projected, m_staged[idx])
			                                             : std::format("{}", projected);
			const color& value_color = m_staged[idx] > 0 ? ui_colors::dialog_good : ui_colors::panel_body;
			const int value_right = m_plus_rects[idx].x - stepper_gap;
			body.draw_text(target, value, value_right - body.measure_text(value), row_y, value_color);
			// + spends from the pool (enabled while points remain and the stat is below the cap); - refunds a
			// staged point (enabled only while one is staged on THIS stat - a committed point is never refundable here)
			const bool can_add = remaining > 0 && projected < m_cap;
			const bool can_refund = m_staged[idx] > 0;
			draw_stud(m_plus_rects[idx], ui_widgets::step_plus_n, can_add, m_hover_plus == i);
			draw_stud(m_minus_rects[idx], ui_widgets::step_minus_n, can_refund, m_hover_minus == i);
		}

		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		draw_kit_button(target, buttons, ctx.dialog_font_label, m_apply_rect, lang::get("levelup.apply"),
		                ui_widgets::kit_btn_l_normal, m_apply_hover, false);
		draw_kit_button(target, buttons, ctx.dialog_font_label, m_reset_rect, lang::get("levelup.reset"),
		                ui_widgets::kit_btn_l_normal, m_reset_hover, false);
	}

	bool stat_allocate_dialog::handle_page_event(const event& incoming, int /*page*/, screen_context& ctx)
	{
		if (incoming.type == event_type::mouse_move)
		{
			m_hover_plus = -1;
			m_hover_minus = -1;
			for (int i = 0; i < 7; ++i)
			{
				const auto idx = static_cast<std::size_t>(i);
				if (m_plus_rects[idx].contains(incoming.x, incoming.y)) m_hover_plus = i;
				if (m_minus_rects[idx].contains(incoming.x, incoming.y)) m_hover_minus = i;
			}
			m_apply_hover = m_apply_rect.contains(incoming.x, incoming.y);
			m_reset_hover = m_reset_rect.contains(incoming.x, incoming.y);
			return false;
		}
		// releasing the middle button ends an auto-repeat (it may release anywhere, hence page_is_capturing)
		if (incoming.type == event_type::mouse_button_up && incoming.button == mouse_button::middle)
		{
			const bool was_repeating = m_middle_plus >= 0 || m_middle_minus >= 0;
			m_middle_plus = -1;
			m_middle_minus = -1;
			return was_repeating;
		}
		if (incoming.type != event_type::mouse_button_down)
		{
			return false;
		}
		const bool left = incoming.button == mouse_button::left;
		const bool middle = incoming.button == mouse_button::middle;
		if (!left && !middle)
		{
			return false;
		}
		for (int i = 0; i < 7; ++i)
		{
			const auto idx = static_cast<std::size_t>(i);
			if (m_plus_rects[idx].contains(incoming.x, incoming.y))
			{
				// left click stages the modifier amount at once; the middle button stages 1 now and auto-repeats +1
				// every 100ms (in update) while held.
				if (left)
				{
					stage_plus(i, click_step(ctx, i, true));
				}
				else
				{
					m_middle_plus = i;
					m_middle_minus = -1;
					m_repeat_accum = 0.0;
					stage_plus(i, 1);
				}
				return true;
			}
			if (m_minus_rects[idx].contains(incoming.x, incoming.y))
			{
				if (left)
				{
					stage_minus(i, click_step(ctx, i, false));
				}
				else
				{
					m_middle_minus = i;
					m_middle_plus = -1;
					m_repeat_accum = 0.0;
					stage_minus(i, 1);
				}
				return true;
			}
		}
		if (left && m_apply_rect.contains(incoming.x, incoming.y))
		{
			ctx.audio.play_ui_click();
			if (staged_total() > 0 && m_on_apply)
			{
				m_on_apply(m_staged);
			}
			m_staged.fill(0); // the server's authoritative reply re-syncs; a rejected batch simply reverts
			return true;
		}
		if (left && m_reset_rect.contains(incoming.x, incoming.y))
		{
			ctx.audio.play_ui_click();
			m_staged.fill(0);
			return true;
		}
		return false;
	}

#ifdef DEF_CLAUDE_TESTING
	void stat_allocate_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
	{
		static_cast<void>(ctx);
		// the same can_add / can_refund the studs are DRAWN lit or dim by, so the report and the art agree
		const std::array<std::string_view, 7> stat_ids{"str", "vit", "dex", "int", "mag", "spi", "agi"};
		const int remaining = points_remaining();
		for (int i = 0; i < 7; ++i)
		{
			const auto idx = static_cast<std::size_t>(i);
			const int projected = m_attributes[idx] + m_staged[idx];
			const std::string value = std::to_string(projected);
			add_widget_value(out, std::string(stat_ids[idx]) + "_plus", widget_kind::button,
			                 lang::get(stat_lang_ids[idx]), m_plus_rects[idx], value,
			                 remaining > 0 && projected < m_cap);
			add_widget_value(out, std::string(stat_ids[idx]) + "_minus", widget_kind::button,
			                 lang::get(stat_lang_ids[idx]), m_minus_rects[idx], value, m_staged[idx] > 0);
		}
		// Apply with nothing staged is a silent no-op (it clicks, and sends nothing) - reported disabled
		add_widget(out, "apply", widget_kind::button, lang::get("levelup.apply"), m_apply_rect,
		           staged_total() > 0);
		add_widget(out, "reset", widget_kind::button, lang::get("levelup.reset"), m_reset_rect,
		           staged_total() > 0);
	}
#endif

} // namespace hb::client
