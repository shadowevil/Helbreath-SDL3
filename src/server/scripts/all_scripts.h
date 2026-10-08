#pragma once

#include "server/scripts/behavior_scripts.h"
#include "server/scripts/entity_modifiers.h"
#include "server/scripts/entity_scripts.h"
#include "server/scripts/global_event_scripts.h"
#include "server/scripts/item_scripts.h"
#include "server/scripts/map_scripts.h"
#include "server/scripts/script_registry.h"

// Every kind's register list (HB-0395): what the script host and --list-script-targets fill a registry from.

namespace hb::server::scripts
{

	inline void register_all(script_registry& registry)
	{
		register_entity_scripts(registry);
		register_behavior_scripts(registry);
		register_entity_modifiers(registry);
		register_item_scripts(registry);
		register_map_scripts(registry);
		register_global_event_scripts(registry);
	}

} // namespace hb::server::scripts
