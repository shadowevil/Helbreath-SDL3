#pragma once

#include "server/scripts/entity/attack_modules/combat_script.h"

#include <string_view>

// The Ettin (HB-0413, user 2026-10-08): the combat modules (combat_script.h) on creature type 36.

namespace hb::server::scripts
{

	struct ettin_settings : combat_settings<physical_attack_settings>
	{
		static constexpr physical_attack_defaults physical = {.critical_reach_tiles = 5};

		ettin_settings() : combat_settings(physical) {}
	};

	class entity_ettin final : public combat_script<entity_ettin, ettin_settings>
	{
	public:
		static constexpr std::string_view script_name = "ettin";
		static constexpr creature_ref creature = {.id = 36, .internal_name = "ettin"};

		using combat_script::combat_script;
	};

} // namespace hb::server::scripts
