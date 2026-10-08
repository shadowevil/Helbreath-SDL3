#pragma once

#include "server/scripts/entity/attack_modules/combat_script.h"
#include "server/scripts/entity/attack_modules/creature_spells.h"

#include <array>
#include <string_view>

// The Tiger Worm (BOSS) (HB-0413, user 2026-10-08): the combat modules (combat_script.h) on creature type 46.

namespace hb::server::scripts
{

	struct tigerworm_settings : combat_settings<physical_attack_settings, spellcasting_settings>
	{
		static constexpr physical_attack_defaults physical = {.critical_reach_tiles = 4, .critical_adds_bonus_damage = true};
		static constexpr std::array<spell_default, 1> spell_table = {
			{{.spell = creature_spells::lightning_strike, .to_tiles = 6, .chance_percent = default_cast_chance_percent}}};

		tigerworm_settings() : combat_settings(physical, spell_table) {}
	};

	class entity_tigerworm final : public combat_script<entity_tigerworm, tigerworm_settings>
	{
	public:
		static constexpr script_flags flags = {.boss_mode = true, .summon_use = false};
		static constexpr std::string_view script_name = "tigerworm";
		static constexpr creature_ref creature = {.id = 46, .internal_name = "tigerworm"};

		using combat_script::combat_script;
	};

} // namespace hb::server::scripts
