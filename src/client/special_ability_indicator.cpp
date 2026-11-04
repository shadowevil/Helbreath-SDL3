#include "special_ability_indicator.h"

#include "content_cache.h"
#include "screen.h" // screen_context
#include "ui_cooldown_slot.h"

#include "shared/util/units.h"

#include <algorithm>

namespace hb::client
{
	namespace net = hb::shared::net;

	namespace
	{
		constexpr int bar_gap = 6; // clear air between the slot and the action bar's top edge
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
		const rect box{(target.ui_width() - cooldown_slot_size) / 2, bar_top - bar_gap - cooldown_slot_size,
		               cooldown_slot_size, cooldown_slot_size};
		draw_cooldown_slot(target, ctx, box, m_icon, wearer_sex, look, fraction);
	}

} // namespace hb::client
