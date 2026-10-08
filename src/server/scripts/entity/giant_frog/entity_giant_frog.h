#pragma once

#include "server/scripts/entity/attack_modules/combat_script.h"

#include <string_view>

// The Giant Frog (HB-0413, user 2026-10-08): the combat modules (combat_script.h) on creature type 16.

namespace hb::server::scripts
{

	struct giant_frog_settings : combat_settings<physical_attack_settings>
	{
		static constexpr physical_attack_defaults physical = {.critical_reach_tiles = 4};

		giant_frog_settings() : combat_settings(physical) {}
	};

	class entity_giant_frog final : public combat_script<entity_giant_frog, giant_frog_settings>
	{
	public:
		static constexpr std::string_view script_name = "giant_frog";
		static constexpr creature_ref creature = {.id = 16, .internal_name = "giant_frog"};

		using combat_script::combat_script;
	};

} // namespace hb::server::scripts
