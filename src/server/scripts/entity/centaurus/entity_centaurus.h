#pragma once

#include "server/scripts/entity/attack_modules/combat_script.h"

#include <string_view>

// The Centaur (HB-0413, user 2026-10-08): the combat modules (combat_script.h) on creature type 40.

namespace hb::server::scripts
{

	struct centaurus_settings : combat_settings<physical_attack_settings>
	{
		static constexpr physical_attack_defaults physical = {.critical_reach_tiles = 3};

		centaurus_settings() : combat_settings(physical) {}
	};

	class entity_centaurus final : public combat_script<entity_centaurus, centaurus_settings>
	{
	public:
		static constexpr std::string_view script_name = "centaurus";
		static constexpr creature_ref creature = {.id = 40, .internal_name = "centaurus"};

		using combat_script::combat_script;
	};

} // namespace hb::server::scripts
