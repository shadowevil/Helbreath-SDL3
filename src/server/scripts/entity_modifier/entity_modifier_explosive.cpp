#include "server/scripts/entity_modifier/entity_modifier_explosive.h"

namespace hb::server::scripts
{

	void entity_modifier_explosive::subscribe_more(hook_subscriptions& hooks)
	{
		hooks.subscribe<hook_creature_before_death, entity_modifier_explosive>(
			this, &entity_modifier_explosive::handle_before_death);
		hooks.subscribe<hook_creature_on_cast, entity_modifier_explosive>(this,
		                                                                  &entity_modifier_explosive::handle_on_cast);
		hooks.subscribe<hook_creature_on_death, entity_modifier_explosive>(
			this, &entity_modifier_explosive::handle_on_death);
	}

	hook_flow entity_modifier_explosive::handle_before_death(hook_creature_before_death& hook)
	{
		if (m_settings.death_spell_id == settings_type::no_spell)
		{
			return hook_flow::continue_chain;
		}
		hook.death_spell_id = m_settings.death_spell_id;
		hook.death_spell_hits = m_settings.hits_everyone != 0 ? spell_hits::everyone : spell_hits::enemies_only;
		m_blast_set = true;
		return hook_flow::continue_chain;
	}

	hook_flow entity_modifier_explosive::handle_on_cast(hook_creature_on_cast& hook)
	{
		// 1999 gave the blast its own mana: the death cast costs nothing, whatever the creature held.
		if (m_blast_set && hook.spell_id == m_settings.death_spell_id)
		{
			hook.mana_cost = 0;
			m_blast_set = false;
		}
		return hook_flow::continue_chain;
	}

	hook_flow entity_modifier_explosive::handle_on_death(hook_creature_on_death& hook)
	{
		hook.experience = raise_experience(hook.experience, m_settings.experience_bonus_percent);
		return hook_flow::continue_chain;
	}

} // namespace hb::server::scripts
