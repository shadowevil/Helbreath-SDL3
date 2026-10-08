#pragma once

#include "server/scripts/entity/attack_modules/combat_script.h"

#include <string_view>

// The Ogre (HB-0413, user 2026-10-08): the combat modules (combat_script.h) on creature type 23.

namespace hb::server::scripts
{

	struct ogre_settings : combat_settings<physical_attack_settings>
	{
		static constexpr physical_attack_defaults physical = {.critical_reach_tiles = 3};

		ogre_settings() : combat_settings(physical) {}
	};

	class entity_ogre final : public combat_script<entity_ogre, ogre_settings>
	{
	public:
		static constexpr std::string_view script_name = "ogre";
		static constexpr creature_ref creature = {.id = 23, .internal_name = "ogre"};

		using combat_script::combat_script;
	};

} // namespace hb::server::scripts
