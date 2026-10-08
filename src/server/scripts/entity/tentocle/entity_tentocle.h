#pragma once

#include "server/scripts/entity/attack_modules/combat_script.h"

#include <string_view>

// The Tentocle (HB-0413, user 2026-10-08): the combat modules (combat_script.h) on creature type 26.

namespace hb::server::scripts
{

	struct tentocle_settings : combat_settings<physical_attack_settings>
	{
		static constexpr physical_attack_defaults physical = {.critical_reach_tiles = 4};

		tentocle_settings() : combat_settings(physical) {}
	};

	class entity_tentocle final : public combat_script<entity_tentocle, tentocle_settings>
	{
	public:
		static constexpr std::string_view script_name = "tentocle";
		static constexpr creature_ref creature = {.id = 26, .internal_name = "tentocle"};

		using combat_script::combat_script;
	};

} // namespace hb::server::scripts
