#include "server/scripts/entity/guard/guard_combat.h"

#include <cstdint>
#include <optional>

namespace hb::server::scripts
{

	void guard_combat::initialize(hook_subscriptions& hooks)
	{
		hooks.subscribe<creature_choose_action>(this, &guard_combat::on_choose_action);
		hooks.subscribe<creature_cast_refused>(this, &guard_combat::on_cast_refused);
	}

	bool guard_combat::may_cast(script_world& world, std::uint32_t self_guid, std::int64_t now_ms) const
	{
		return m_settings.ranged_spell_id != settings_type::no_spell && now_ms >= m_next_cast_ms &&
		       world.can_afford(self_guid, m_settings.ranged_spell_id);
	}

	hook_flow guard_combat::on_choose_action(creature_choose_action& hook)
	{
		const creature_view& self = hook.context.view();
		script_world& world = hook.context.world();
		const std::int64_t now_ms = hook.context.now_ms();
		const bool can_cast = may_cast(world, self.guid(), now_ms);
		// It attacks out to the spell swing's reach when it can cast, else only within the critical reach; the chase
		// closes to whichever it chose.
		hook.reach_tiles = can_cast ? m_settings.cast_max_tiles : m_settings.critical_reach_tiles;
		hook.critical = true;
		const std::optional<int> gap = world.distance(self.guid(), hook.target_id);
		if (!can_cast || !gap.has_value() || *gap <= m_settings.critical_reach_tiles ||
		    *gap > m_settings.cast_max_tiles)
		{
			return hook_flow::proceed;
		}
		// Past the critical reach: the swing carries the spell, and the spell's damage is what lands.
		hook.critical = false;
		hook.spell_id = m_settings.ranged_spell_id;
		hook.spell_as_swing = true;
		m_pause_before_ms = m_next_cast_ms;
		m_next_cast_ms = now_ms + m_settings.cast_pause_ms;
		return hook_flow::proceed;
	}

	hook_flow guard_combat::on_cast_refused(creature_cast_refused& hook)
	{
		// A refused cast never went out, so it starts no pause - except one out of the spell's range, which keeps it:
		// a target past the spell's reach is then asked about once a pause, not at every tick of the chase.
		if (hook.spell_id == m_settings.ranged_spell_id && hook.reason != cast_refusal::out_of_range)
		{
			m_next_cast_ms = m_pause_before_ms;
		}
		return hook_flow::proceed;
	}

} // namespace hb::server::scripts
