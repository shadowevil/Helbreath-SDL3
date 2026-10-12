#include "server/scripts/entity_modifier/entity_modifier_venomous.h"

namespace hb::server::scripts
{

	void entity_modifier_venomous::subscribe_more(hook_subscriptions& hooks)
	{
		poisoning_modifier::subscribe_more(hooks);
		hooks.subscribe<hook_creature_after_attack, entity_modifier_venomous>(this, &entity_modifier_venomous::handle_after_attack);
	}

	hook_flow entity_modifier_venomous::handle_after_attack(hook_creature_after_attack& hook)
	{
		const bool melee_blow = hook.delivery == delivery_kind::melee && hook.damage > 0 && !hook.killed;
		if (melee_blow)
		{
			poison(hook.context, hook.victim_id);
		}
		return hook_flow::continue_chain;
	}

} // namespace hb::server::scripts
