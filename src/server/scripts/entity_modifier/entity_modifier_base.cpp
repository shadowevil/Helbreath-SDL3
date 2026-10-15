#include "server/scripts/entity_modifier/entity_modifier_base.h"

#include "shared/game/entity.h"
#include "shared/util/log.h"

#include <algorithm>

namespace hb::server::scripts
{

	localization_block modifier_subtitle_text(std::string_view text)
	{
		return {{"enUS", {{std::string(modifier_subtitle_key), std::string(text)}}}};
	}

	bool modifier_may_target(const creature_template& creature)
	{
		return creature.faction == static_cast<int>(hb::shared::game::faction::enemy) && creature.is_aggressive &&
		       !creature.invulnerable && !creature.interactable;
	}

	int scale_damage(int damage, int percent)
	{
		if (damage <= 0)
		{
			return damage;
		}
		const int scaled = static_cast<int>(static_cast<std::int64_t>(damage) * percent / modifier_limits::percent_whole);
		return std::max(scaled, modifier_limits::min_damage);
	}

	std::uint64_t raise_experience(std::uint64_t experience, int bonus_percent)
	{
		return experience * static_cast<std::uint64_t>(modifier_limits::percent_whole + bonus_percent) /
		       modifier_limits::percent_whole;
	}

	// --- labelled_modifier ---

	void labelled_modifier::initialize(hook_subscriptions& hooks)
	{
		hooks.subscribe<hook_creature_after_spawn, labelled_modifier>(this, &labelled_modifier::handle_after_spawn);
		subscribe_more(hooks);
	}

	hook_flow labelled_modifier::handle_after_spawn(hook_creature_after_spawn& hook)
	{
		if (shows_subtitle())
		{
			hook.context.set_subtitle(modifier_subtitle_key, m_colour);
		}
		set_aura(hook.context);
		spawned(hook);
		return hook_flow::continue_chain;
	}

	void labelled_modifier::set_aura(const hook_context& context) const
	{
		if (m_aura.aura.empty() || context.world().set_aura(context.self().id(), m_aura.aura) || m_aura.refusal_logged)
		{
			return;
		}
		m_aura.refusal_logged = true;
		log::warning("scripts: '{}' could not put its aura '{}' on a creature - its creatures spawn without it",
		             context.caller_name(), m_aura.aura);
	}

	// --- absorbing_modifier ---

	bool absorbing_settings::check(std::string& fault) const
	{
		if (absorb_min_percent <= absorb_max_percent)
		{
			return true;
		}
		fault = "'absorb_min_percent' must not exceed 'absorb_max_percent'";
		return false;
	}

	nlohmann::json absorbing_modifier::save_state() const
	{
		return {{std::string(state_key), m_absorbed_percent}};
	}

	bool absorbing_modifier::load_state(const nlohmann::json& state)
	{
		const auto found = state.find(state_key);
		if (found == state.end() || !found->is_number_integer())
		{
			return false;
		}
		m_absorbed_percent = std::clamp(found->get<int>(), 0, modifier_limits::max_absorb_percent);
		return true;
	}

	void absorbing_modifier::spawned(hook_creature_after_spawn& hook)
	{
		if (m_absorbed_percent == 0)
		{
			m_absorbed_percent = hook.context.world().roll_between(m_settings.absorb_min_percent,
			                                                       m_settings.absorb_max_percent);
		}
	}

	void absorbing_modifier::subscribe_more(hook_subscriptions& hooks)
	{
		hooks.subscribe<hook_creature_on_hit, absorbing_modifier>(this, &absorbing_modifier::handle_on_hit);
		hooks.subscribe<hook_creature_on_death, absorbing_modifier>(this, &absorbing_modifier::handle_on_death);
	}

	hook_flow absorbing_modifier::handle_on_hit(hook_creature_on_hit& hook)
	{
		if (m_absorbs(hook.delivery))
		{
			hook.damage = scale_damage(hook.damage, modifier_limits::percent_whole - m_absorbed_percent);
		}
		return hook_flow::continue_chain;
	}

	hook_flow absorbing_modifier::handle_on_death(hook_creature_on_death& hook)
	{
		if (m_settings.experience_follows_absorption != 0)
		{
			hook.experience = raise_experience(hook.experience, m_absorbed_percent);
		}
		return hook_flow::continue_chain;
	}

	// --- poisoning_modifier ---

	void poisoning_modifier::subscribe_more(hook_subscriptions& hooks)
	{
		hooks.subscribe<hook_creature_on_death, poisoning_modifier>(this, &poisoning_modifier::handle_on_death);
	}

	void poisoning_modifier::poison(const hook_context& context, std::uint32_t target_id) const
	{
		script_world& world = context.world();
		if (!world.roll_percent(m_settings.chance_percent))
		{
			return;
		}
		static_cast<void>(world.set_status_effect(target_id, poison_status_name, m_settings.poison_max_damage_per_tick,
		                                     m_settings.poison_duration_ms, context.self().id()));
	}

	hook_flow poisoning_modifier::handle_on_death(hook_creature_on_death& hook)
	{
		hook.experience = raise_experience(hook.experience, m_settings.experience_bonus_percent);
		return hook_flow::continue_chain;
	}

} // namespace hb::server::scripts
