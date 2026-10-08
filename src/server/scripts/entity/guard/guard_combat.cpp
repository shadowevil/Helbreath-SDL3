#include "server/scripts/entity/guard/guard_combat.h"

#include <cstdint>
#include <optional>

namespace hb::server::scripts
{

	void guard_combat::initialize(hook_subscriptions& hooks)
	{
		hooks.subscribe<creature_choose_action>(this, &guard_combat::on_choose_action);
	}

	bool guard_combat::in_spell_swing_range(std::optional<int> tiles_to_target) const
	{
		if (!tiles_to_target.has_value())
		{
			return false;
		}
		const bool past_critical_reach = *tiles_to_target > m_settings.critical_reach_tiles;
		const bool within_spell_reach = *tiles_to_target <= m_settings.cast_max_tiles;
		return past_critical_reach && within_spell_reach;
	}

	hook_flow guard_combat::on_choose_action(creature_choose_action& hook)
	{
		script_world& world = hook.context.world();
		const std::uint32_t guard_id = hook.context.self().guid();
		const bool spell_ready = world.can_cast(guard_id, m_settings.ranged_spell_id);
		const std::optional<int> tiles_to_target = world.distance(guard_id, hook.target_id);

		// The chase closes to the spell swing's reach while the spell is ready, else to the critical reach.
		hook.reach_tiles = spell_ready ? m_settings.cast_max_tiles : m_settings.critical_reach_tiles;

		if (spell_ready && in_spell_swing_range(tiles_to_target))
		{
			// A spell swing: the motion carries the spell, and the spell's damage is what lands.
			hook.critical = false;
			hook.spell_id = m_settings.ranged_spell_id;
			hook.spell_as_swing = true;
			hook.cast_cooldown_ms = m_settings.cast_pause_ms;
		}
		else
		{
			hook.critical = true;
		}
		return hook_flow::proceed;
	}

} // namespace hb::server::scripts
