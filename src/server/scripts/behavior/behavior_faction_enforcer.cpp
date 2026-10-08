#include "server/scripts/behavior/behavior_faction_enforcer.h"

#include <algorithm>
#include <cstdint>
#include <optional>

namespace hb::server::scripts
{

	bool behavior_faction_enforcer::targets(const creature_template& creature)
	{
		return creature.is_aggressive && creature.faction != settings_type::monster_faction && !creature.invulnerable &&
		       !creature.interactable;
	}

	void behavior_faction_enforcer::initialize(hook_subscriptions& hooks)
	{
		hooks.subscribe<creature_choose_target>(this, &behavior_faction_enforcer::on_choose_target);
		hooks.subscribe<creature_hit>(this, &behavior_faction_enforcer::on_hit);
	}

	bool behavior_faction_enforcer::ignores_players(const creature_view& self) const
	{
		const creature_template* tmpl = self.template_of();
		return tmpl != nullptr && std::ranges::find(m_settings.ignores_players_factions, tmpl->faction) !=
		                              m_settings.ignores_players_factions.end();
	}

	hook_flow behavior_faction_enforcer::on_choose_target(creature_choose_target& hook)
	{
		const creature_view& self = hook.context.view();
		script_world& world = hook.context.world();
		const prey_scope scope = ignores_players(self) ? prey_scope::creatures : prey_scope::both;
		const std::optional<std::uint32_t> nearest = world.nearest_prey(self.guid(), scope);
		if (!nearest.has_value() || *nearest == hook.current_target_id)
		{
			return hook_flow::proceed; // nothing nearer to take: the default rules stand
		}
		// A chaser switches only to an enemy strictly nearer than the one it chases (no flip-flop on a tie).
		if (hook.current_target_id != 0)
		{
			const std::optional<int> current_gap = world.distance(self.guid(), hook.current_target_id);
			const std::optional<int> nearest_gap = world.distance(self.guid(), *nearest);
			if (current_gap.has_value() && nearest_gap.has_value() && *nearest_gap >= *current_gap)
			{
				return hook_flow::proceed;
			}
		}
		hook.target_id = *nearest;
		return hook_flow::stop; // the pick is the search's answer already
	}

	hook_flow behavior_faction_enforcer::on_hit(creature_hit& hook)
	{
		if (hook.retaliate && ignores_players(hook.context.view()) && hook.context.world().is_player(hook.attacker_id))
		{
			hook.retaliate = false;
		}
		return hook_flow::proceed;
	}

} // namespace hb::server::scripts
