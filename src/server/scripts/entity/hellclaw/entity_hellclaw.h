#pragma once

#include "server/scripts/entity/attack_modules/combat_script.h"

#include <string_view>

// The Hellclaw (BOSS) (HB-0413, user 2026-10-08): the combat modules (combat_script.h) on creature type 45.

namespace hb::server::scripts
{

	struct hellclaw_settings : combat_settings<physical_attack_settings>
	{
		static constexpr physical_attack_defaults physical = {.critical_reach_tiles = 4, .critical_adds_bonus_damage = true};

		hellclaw_settings() : combat_settings(physical) {}
	};

	class entity_hellclaw final : public combat_script<entity_hellclaw, hellclaw_settings>
	{
	public:
		static constexpr script_flags flags = {.boss_mode = true, .summon_use = false};
		static constexpr std::string_view script_name = "hellclaw";
		static constexpr creature_ref creature = {.id = 45, .internal_name = "hellclaw"};

		using combat_script::combat_script;
	};

} // namespace hb::server::scripts
