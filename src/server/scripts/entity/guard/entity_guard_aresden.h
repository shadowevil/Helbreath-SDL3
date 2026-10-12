#pragma once

#include "server/scripts/entity/attack_modules/combat_script.h"
#include "server/scripts/entity/guard/guard_combat_settings.h"

#include <string_view>

// The Aresden guard (HB-0401): the combat modules (combat_script.h) on creature type 56.

namespace hb::server::scripts
{

	class entity_guard_aresden final : public combat_script<entity_guard_aresden, guard_combat_settings>
	{
	public:
		static constexpr std::string_view script_name = "guard_aresden";
		static constexpr creature_ref creature = {.id = 56, .internal_name = "guard_aresden"};

		using combat_script::combat_script;
	};

} // namespace hb::server::scripts
