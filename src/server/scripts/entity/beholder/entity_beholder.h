#pragma once

#include "server/scripts/entity/attack_modules/combat_script.h"

#include <string_view>

// The Beholder (HB-0413, user 2026-10-08): the combat modules (combat_script.h) on creature type 21.

namespace hb::server::scripts
{

	struct beholder_settings : combat_settings<physical_attack_settings>
	{
		static constexpr physical_attack_defaults physical = {.critical_reach_tiles = 3};

		beholder_settings() : combat_settings(physical) {}
	};

	class entity_beholder final : public combat_script<entity_beholder, beholder_settings>
	{
	public:
		static constexpr std::string_view script_name = "beholder";
		static constexpr creature_ref creature = {.id = 21, .internal_name = "beholder"};

		using combat_script::combat_script;
	};

} // namespace hb::server::scripts
