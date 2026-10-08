#pragma once

#include "server/scripts/entity/attack_modules/combat_script.h"
#include "server/scripts/entity/attack_modules/creature_spells.h"

#include <array>
#include <string_view>

// The Demon (BOSS) (HB-0413, user 2026-10-08): the combat modules (combat_script.h) on creature type 37.
// Bloody Shock Wave lands exactly 3 tiles past its target.

namespace hb::server::scripts
{

	struct demon_settings : combat_settings<physical_attack_settings, spellcasting_settings>
	{
		static constexpr physical_attack_defaults physical = {.critical_reach_tiles = 4};
		static constexpr std::array<spell_default, 1> spell_table = {
			{{.spell = creature_spells::bloody_shock_wave,
			  .to_tiles = 6,
			  .chance_percent = default_cast_chance_percent,
			  .aim_behind_tiles = 3}}};

		demon_settings() : combat_settings(physical, spell_table) {}
	};

	class entity_demon final : public combat_script<entity_demon, demon_settings>
	{
	public:
		static constexpr script_flags flags = {.boss_mode = true, .summon_use = false};
		static constexpr std::string_view script_name = "demon";
		static constexpr creature_ref creature = {.id = 37, .internal_name = "demon"};

		using combat_script::combat_script;
	};

} // namespace hb::server::scripts
