#pragma once

#include "server/scripts/entity/attack_modules/combat_script.h"

#include <string_view>

// The Gargoyle (HB-0413, user 2026-10-08): the combat modules (combat_script.h) on creature type 39.

namespace hb::server::scripts
{

	struct gargoyle_settings : combat_settings<physical_attack_settings>
	{
		static constexpr physical_attack_defaults physical = {.critical_reach_tiles = 3};

		gargoyle_settings() : combat_settings(physical) {}
	};

	class entity_gargoyle final : public combat_script<entity_gargoyle, gargoyle_settings>
	{
	public:
		static constexpr std::string_view script_name = "gargoyle";
		static constexpr creature_ref creature = {.id = 39, .internal_name = "gargoyle"};

		using combat_script::combat_script;
	};

} // namespace hb::server::scripts
