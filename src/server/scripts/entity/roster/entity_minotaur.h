#pragma once

#include "server/scripts/entity/attack_modules/combat_script.h"

#include <string_view>

// The Minotaur (HB-0413, user 2026-10-08): the combat modules (combat_script.h) on creature type 43.

namespace hb::server::scripts
{

	struct minotaur_settings : combat_settings<physical_attack_settings>
	{
		static constexpr physical_attack_defaults physical = {.critical_reach_tiles = 3};

		minotaur_settings() : combat_settings(physical) {}
	};

	class entity_minotaur final : public combat_script<entity_minotaur, minotaur_settings>
	{
	public:
		static constexpr std::string_view script_name = "minotaur";
		static constexpr creature_ref creature = {.id = 43, .internal_name = "minotaur"};

		using combat_script::combat_script;
	};

} // namespace hb::server::scripts
