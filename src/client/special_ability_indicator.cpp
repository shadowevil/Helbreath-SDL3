#include "special_ability_indicator.h"

#include "content_cache.h"
#include "font.h"
#include "font_cache.h"
#include "item_text.h" // effect_markup, ability_time_text
#include "lang.h"
#include "rich_text.h"
#include "screen.h" // screen_context
#include "tooltip_style.h"
#include "ui_colors.h"
#include "ui_cooldown_slot.h"

#include "shared/util/units.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>

namespace hb::client
{
	namespace net = hb::shared::net;
	namespace ts = tooltip_style;

	namespace
	{
		constexpr int bar_gap = 6; // clear air between the slot and the action bar's top edge
		// the slot at 75% of the kit size (user, 2026-11-04: "25% smaller")
		constexpr int indicator_size = cooldown_slot_size * 3 / 4; // scale-ok: user asked 2026-11-04, HB-0869
		constexpr double countdown_minutes_above_seconds = 60.0; // whole minutes above a minute, seconds at 60 and under
		constexpr double countdown_seconds_per_minute = 60.0;

		// "19m" while more than 60 s remain, "45s" at 60 s and under: whole minutes or seconds, rounded up
		[[nodiscard]] bool countdown_in_minutes(double seconds)
		{
			return seconds > countdown_minutes_above_seconds;
		}

		[[nodiscard]] int countdown_value(double seconds)
		{
			return static_cast<int>(std::ceil(countdown_in_minutes(seconds) ? seconds / countdown_seconds_per_minute : seconds));
		}
	}

	void special_ability_indicator::apply(const net::special_ability_state& state,
	                                      std::chrono::steady_clock::time_point received_at, double span_seconds)
	{
		if (state.phase == net::special_ability_phase::none)
		{
			clear();
			return;
		}
		const double remaining = static_cast<double>(state.remaining_ms) / hb::shared::units::milliseconds_per_second;
		m_phase = state.phase;
		m_item_id = state.item_id;
		m_effect_id = state.effect_id;
		m_deadline = received_at + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
		                               std::chrono::duration<double>(remaining));
		m_span_seconds = std::max(span_seconds, remaining);
		m_icon = panel_item{}; // the item may have changed; the look is rebuilt at the next draw
	}

	void special_ability_indicator::clear()
	{
		*this = special_ability_indicator{};
	}

	bool special_ability_indicator::shown() const
	{
		return m_phase != net::special_ability_phase::none;
	}

	double special_ability_indicator::remaining_seconds_at(std::chrono::steady_clock::time_point now) const
	{
		return std::max(0.0, std::chrono::duration<double>(m_deadline - now).count());
	}

	net::special_ability_phase special_ability_indicator::phase_at(std::chrono::steady_clock::time_point now) const
	{
		if (m_phase == net::special_ability_phase::cooling && remaining_seconds_at(now) <= 0.0)
		{
			return net::special_ability_phase::ready;
		}
		return m_phase;
	}

	void special_ability_indicator::render(renderer& target, screen_context& ctx, int bar_top, int wearer_sex)
	{
		if (!shown())
		{
			return;
		}
		if (m_icon.display_id == 0)
		{
			const net::item_cache_row* row = ctx.content.item_of(m_item_id);
			if (row == nullptr)
			{
				return; // the cache row has not arrived; draw nothing rather than a blank well
			}
			m_icon.item_id = m_item_id;
			m_icon.display_id = row->display_id;
			m_icon.name = row->item_name;
		}
		const auto now = std::chrono::steady_clock::now();
		const net::special_ability_phase phase = phase_at(now);
		cooldown_slot_phase look = cooldown_slot_phase::ready;
		if (phase == net::special_ability_phase::cooling)
		{
			look = cooldown_slot_phase::cooling;
		}
		else if (phase == net::special_ability_phase::active)
		{
			look = cooldown_slot_phase::active;
		}
		const double fraction = m_span_seconds > 0.0 ? remaining_seconds_at(now) / m_span_seconds : 0.0;
		m_box = rect{(target.ui_width() - indicator_size) / 2, bar_top - bar_gap - indicator_size, indicator_size,
		             indicator_size};
		if (look == cooldown_slot_phase::ready)
		{
			m_countdown_value = -1;
			m_countdown_text.clear();
		}
		else
		{
			// formatted again only when the shown figure or its unit changes (once a second at most)
			const double seconds = remaining_seconds_at(now);
			const bool minutes = countdown_in_minutes(seconds);
			const int value = countdown_value(seconds);
			if (value != m_countdown_value || minutes != m_countdown_minutes)
			{
				m_countdown_value = value;
				m_countdown_minutes = minutes;
				m_countdown_text = lang::format(minutes ? "special_ability.countdown_minutes"
				                                        : "special_ability.countdown_seconds",
				                                {std::to_string(value)});
			}
		}
		draw_cooldown_slot(target, ctx, m_box, m_icon, wearer_sex, look, fraction, m_countdown_text);
	}

	void special_ability_indicator::render_tooltip(renderer& target, screen_context& ctx,
	                                               const tooltip_style::scope& tip, const panel_item* worn) const
	{
		if (!shown() || m_box.width <= 0 || !m_box.contains(ctx.mouse_x, ctx.mouse_y))
		{
			return;
		}
		const auto now = std::chrono::steady_clock::now();
		std::string_view state_key = "special_ability.tooltip.state_ready";
		switch (phase_at(now))
		{
		case net::special_ability_phase::cooling:
			state_key = "special_ability.tooltip.state_cooling";
			break;
		case net::special_ability_phase::active:
			state_key = "special_ability.tooltip.state_active";
			break;
		default:
			break;
		}
		const std::string state_word = lang::localized(state_key);
		ts::stat_line state_line{lang::format("special_ability.tooltip.state", {state_word})};
		ts::stat_line time_line;
		if (phase_at(now) != net::special_ability_phase::ready)
		{
			time_line.text = lang::format("special_ability.tooltip.remaining",
			                              {item_text::ability_time_text(remaining_seconds_at(now))});
		}

		// HB-0872: the item tooltip's look at the UI scale (tip), like every other tooltip
		const ts::fonts faces = ts::bind_fonts(ctx, tip, font_face::general_bold, ts::item_name_scale,
		                                       ts::item_stat_scale, ts::item_desc_scale);
		const ts::section_faces section_faces{.name = faces.name,
		                                      .name_scale = ts::item_name_scale,
		                                      .stat = faces.stat,
		                                      .stat_scale = ts::item_stat_scale,
		                                      .desc = rich_text::faces{faces.desc, nullptr, nullptr, nullptr,
		                                                               ts::item_desc_scale}};
		ts::sections content;
		const std::string display_name = item_text::display_name(ctx.content, m_icon.name); // localized, raw as fallback
		content.name = display_name;
		// the item tooltip's ink: the worn copy's dye > affix > type colour (type only when no copy is found)
		content.name_ink = item_text::copy_name_ink(ctx.content, m_item_id, worn != nullptr ? worn->color_id : 0,
		                                            worn != nullptr ? worn->affix_id : 0, ui_colors::tooltip_name);
		content.desc_ink = ui_colors::tooltip_effect; // the item tooltip's effect-line ink
		content.stats = {state_line, time_line};
		if (const net::item_effect_cache_row* effect = ctx.content.item_effect_of(m_effect_id); effect != nullptr)
		{
			content.desc = rich_text::layout(
				rich_text::parse(item_text::effect_markup(ctx.content, *effect), {}, rich_text::all_syntax),
				section_faces.desc, ts::desc_wrap);
		}
		const rect size = ts::measure_sections(section_faces, content);
		if (size.width <= 0)
		{
			return;
		}
		const ts::anchor_point at = ts::cursor_anchor(ctx, tip, size.width, size.height, native_height);
		ts::draw_sections(target, section_faces, content, rect{at.x, at.y, size.width, size.height});
	}

} // namespace hb::client
