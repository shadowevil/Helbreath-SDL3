#include "server/scripts/entity_modifier/entity_modifier_poisonous.h"

namespace hb::server::scripts
{

	void entity_modifier_poisonous::subscribe_more(hook_subscriptions& hooks)
	{
		poisoning_modifier::subscribe_more(hooks);
		hooks.subscribe<hook_creature_after_hit, entity_modifier_poisonous>(this, &entity_modifier_poisonous::handle_after_hit);
	}

	hook_flow entity_modifier_poisonous::handle_after_hit(hook_creature_after_hit& hook)
	{
		const bool melee_touch = hook.delivery == delivery_kind::melee && !hook.killed && hook.attacker_id != 0;
		if (melee_touch)
		{
			poison(hook.context, hook.attacker_id);
		}
		return hook_flow::continue_chain;
	}

} // namespace hb::server::scripts
