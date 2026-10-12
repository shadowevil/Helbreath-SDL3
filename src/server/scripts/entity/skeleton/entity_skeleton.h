#pragma once

#include "server/scripts/entity/attack_modules/combat_script.h"

#include <string_view>

// The Skeleton (HB-0413, user 2026-10-08): the combat modules (combat_script.h) on creature type 11.

namespace hb::server::scripts
{

	struct skeleton_settings : combat_settings<physical_attack_settings>
	{
		static constexpr physical_attack_defaults physical = {.critical_reach_tiles = 4};

		skeleton_settings() : combat_settings(physical) {}
	};

	class entity_skeleton final : public combat_script<entity_skeleton, skeleton_settings>
	{
	public:
		static constexpr std::string_view script_name = "skeleton";
		static constexpr creature_ref creature = {.id = 11, .internal_name = "skeleton"};

		using combat_script::combat_script;
	};

} // namespace hb::server::scripts
