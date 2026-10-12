#pragma once

#include "server/scripts/entity/attack_modules/combat_script.h"
#include "server/scripts/entity/guard/guard_combat_settings.h"

#include <string_view>

// The Neutral guard (HB-0401): the combat modules (combat_script.h) on creature type 58.

namespace hb::server::scripts
{

	class entity_guard_neutral final : public combat_script<entity_guard_neutral, guard_combat_settings>
	{
	public:
		static constexpr std::string_view script_name = "guard_neutral";
		static constexpr creature_ref creature = {.id = 58, .internal_name = "guard_neutral"};

		using combat_script::combat_script;
	};

} // namespace hb::server::scripts
