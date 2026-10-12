#pragma once

#include "server/scripts/entity/attack_modules/combat_script.h"
#include "server/scripts/entity/attack_modules/creature_spells.h"

#include <array>
#include <string_view>

// The Giant Lizard (HB-0413, user 2026-10-08): the combat modules (combat_script.h) on creature type 41.

namespace hb::server::scripts
{

	struct giant_lizard_settings : combat_settings<physical_attack_settings, spellcasting_settings>
	{
		static constexpr physical_attack_defaults physical = {.critical_reach_tiles = 2};
		static constexpr std::array<spell_default, 2> spell_table = {
			{{.spell = creature_spells::paralyze, .to_tiles = 6, .chance_percent = 25},
			 {.spell = creature_spells::energy_strike, .to_tiles = 6, .chance_percent = default_cast_chance_percent}}};

		giant_lizard_settings() : combat_settings(physical, spell_table) {}
	};

	class entity_giant_lizard final : public combat_script<entity_giant_lizard, giant_lizard_settings>
	{
	public:
		static constexpr std::string_view script_name = "giant_lizard";
		static constexpr creature_ref creature = {.id = 41, .internal_name = "giant_lizard"};

		using combat_script::combat_script;
	};

} // namespace hb::server::scripts
