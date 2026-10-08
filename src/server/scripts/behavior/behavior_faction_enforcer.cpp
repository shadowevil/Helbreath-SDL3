#include "server/scripts/behavior/behavior_faction_enforcer.h"

#include <algorithm>
#include <format>
#include <optional>
#include <utility>

namespace hb::server::scripts
{

	bool behavior_faction_enforcer::targets(const creature_template& creature)
	{
		return creature.is_aggressive && creature.faction != monster_faction && !creature.invulnerable &&
		       !creature.interactable;
	}

	behavior_faction_enforcer::settings_type behavior_faction_enforcer::default_settings()
	{
		// The neutral guard: "attack only NPCs" (user, 2026-10-07), taken literally - not even a player who strikes it.
		return {.creatures_only_factions = {neutral_faction}, .creatures_only_answer_players = false};
	}

	bool behavior_faction_enforcer::read_settings(const nlohmann::json& document, settings_type& settings,
	                                              std::string& fault)
	{
		if (const auto factions = document.find("creatures_only_factions"); factions != document.end())
		{
			if (!factions->is_array())
			{
				fault = "'creatures_only_factions' must be a list of faction codes";
				return false;
			}
			std::vector<int> read;
			for (const nlohmann::json& code : *factions)
			{
				const std::int64_t value = code.is_number_integer() ? code.get<std::int64_t>() : lowest_faction - 1;
				if (value < lowest_faction || value > highest_faction)
				{
					fault = std::format("'creatures_only_factions' holds faction codes from {} to {}", lowest_faction,
					                    highest_faction);
					return false;
				}
				read.push_back(static_cast<int>(value));
			}
			settings.creatures_only_factions = std::move(read);
		}
		if (const auto answer = document.find("creatures_only_answer_players"); answer != document.end())
		{
			if (!answer->is_boolean())
			{
				fault = "'creatures_only_answer_players' must be true or false";
				return false;
			}
			settings.creatures_only_answer_players = answer->get<bool>();
		}
		return true;
	}

	nlohmann::json behavior_faction_enforcer::write_settings(const settings_type& settings)
	{
		return {{"creatures_only_factions", settings.creatures_only_factions},
		        {"creatures_only_answer_players", settings.creatures_only_answer_players}};
	}

	void behavior_faction_enforcer::subscribe(hook_subscriptions& hooks)
	{
		hooks.subscribe<creature_choose_target>(this, &behavior_faction_enforcer::on_choose_target);
		hooks.subscribe<creature_hit>(this, &behavior_faction_enforcer::on_hit);
	}

	bool behavior_faction_enforcer::creatures_only(const creature_view& self) const
	{
		const creature_template* tmpl = self.template_of();
		return tmpl != nullptr && std::ranges::find(m_settings.creatures_only_factions, tmpl->faction) !=
		                              m_settings.creatures_only_factions.end();
	}

	hook_flow behavior_faction_enforcer::on_choose_target(creature_choose_target& hook)
	{
		const creature_view& self = hook.context.view();
		script_world& world = hook.context.world();
		const prey_scope scope = creatures_only(self) ? prey_scope::creatures : prey_scope::both;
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
		if (hook.retaliate && !m_settings.creatures_only_answer_players && creatures_only(hook.context.view()) &&
		    hook.context.world().is_player(hook.attacker_id))
		{
			hook.retaliate = false;
		}
		return hook_flow::proceed;
	}

} // namespace hb::server::scripts
