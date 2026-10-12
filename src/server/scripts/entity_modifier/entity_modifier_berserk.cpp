#include "server/scripts/entity_modifier/entity_modifier_berserk.h"

namespace hb::server::scripts
{

	void entity_modifier_berserk::subscribe_more(hook_subscriptions& hooks)
	{
		hooks.subscribe<hook_creature_on_attack, entity_modifier_berserk>(
			this, &entity_modifier_berserk::handle_on_attack);
	}

	hook_flow entity_modifier_berserk::handle_on_attack(hook_creature_on_attack& hook)
	{
		if (hook.delivery == delivery_kind::melee)
		{
			hook.damage = scale_damage(hook.damage, m_settings.melee_damage_percent);
		}
		return hook_flow::continue_chain;
	}

} // namespace hb::server::scripts
