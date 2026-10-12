#include "server/scripts/behavior/behavior_faction_enforcer.h"

#include <algorithm>
#include <cstdint>
#include <optional>

namespace hb::server::scripts
{

	bool behavior_faction_enforcer::applies_to(const creature_template& creature)
	{
		return creature.is_aggressive && creature.faction != settings_type::monster_faction && !creature.invulnerable &&
		       !creature.interactable;
	}

	void behavior_faction_enforcer::initialize(hook_subscriptions& hooks)
	{
		hooks.subscribe<hook_creature_before_engage>(this, &behavior_faction_enforcer::handle_before_engage);
		hooks.subscribe<hook_creature_before_retaliate>(this, &behavior_faction_enforcer::handle_before_retaliate);
	}

	bool behavior_faction_enforcer::ignores_players(const creature_view& self) const
	{
		const creature_template* tmpl = self.creature_type();
		return tmpl != nullptr && std::ranges::find(m_settings.ignores_players_factions, tmpl->faction) !=
		                              m_settings.ignores_players_factions.end();
	}

	hook_flow behavior_faction_enforcer::handle_before_engage(hook_creature_before_engage& hook)
	{
		const creature_view& self = hook.context.self();
		script_world& world = hook.context.world();
		const prey_scope scope = ignores_players(self) ? prey_scope::creatures : prey_scope::both;
		const std::optional<std::uint32_t> nearest = world.nearest_prey(self.id(), scope);
		if (!nearest.has_value() || *nearest == hook.current_target_id)
		{
			return hook_flow::continue_chain; // nothing nearer to take: the default search stands
		}
		// A chaser switches only to an enemy strictly nearer than the one it chases (no flip-flop on a tie).
		if (hook.current_target_id != 0)
		{
			const std::optional<int> current_gap = world.distance_tiles(self.id(), hook.current_target_id);
			const std::optional<int> nearest_gap = world.distance_tiles(self.id(), *nearest);
			if (current_gap.has_value() && nearest_gap.has_value() && *nearest_gap >= *current_gap)
			{
				return hook_flow::continue_chain;
			}
		}
		hook.target_id = *nearest; // prey by the search's own rules, so it replaces the search
		return hook_flow::continue_chain;
	}

	hook_flow behavior_faction_enforcer::handle_before_retaliate(hook_creature_before_retaliate& hook)
	{
		if (hook.retaliate && ignores_players(hook.context.self()) && hook.context.world().is_player(hook.attacker_id))
		{
			hook.retaliate = false;
		}
		return hook_flow::continue_chain;
	}

} // namespace hb::server::scripts
