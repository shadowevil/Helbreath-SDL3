#pragma once

#include "server/scripts/entity/attack_modules/combat_script.h"
#include "server/scripts/entity/guard/guard_combat_settings.h"

#include <string_view>

// The Elvine guard (HB-0401): the combat modules (combat_script.h) on creature type 57.

namespace hb::server::scripts
{

	class entity_guard_elvine final : public combat_script<entity_guard_elvine, guard_combat_settings>
	{
	public:
		static constexpr std::string_view script_name = "guard_elvine";
		static constexpr creature_ref creature = {.id = 57, .internal_name = "guard_elvine"};

		using combat_script::combat_script;
	};

} // namespace hb::server::scripts
