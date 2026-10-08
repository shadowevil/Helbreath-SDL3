#pragma once

#include "server/scripts/entity/attack_modules/combat_script.h"

#include <string_view>

// The Stalker (HB-0413, user 2026-10-08): the combat modules (combat_script.h) on creature type 30.

namespace hb::server::scripts
{

	struct stalker_settings : combat_settings<physical_attack_settings>
	{
		static constexpr physical_attack_defaults physical = {.critical_reach_tiles = 3};

		stalker_settings() : combat_settings(physical) {}
	};

	class entity_stalker final : public combat_script<entity_stalker, stalker_settings>
	{
	public:
		static constexpr std::string_view script_name = "stalker";
		static constexpr creature_ref creature = {.id = 30, .internal_name = "stalker"};

		using combat_script::combat_script;
	};

} // namespace hb::server::scripts
