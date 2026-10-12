#pragma once

#include "server/scripts/entity/attack_modules/combat_script.h"
#include "server/scripts/entity/attack_modules/creature_spells.h"

#include <array>
#include <string_view>

// The Frost (HB-0413, user 2026-10-08): the combat modules (combat_script.h) on creature type 33.

namespace hb::server::scripts
{

	struct frost_settings : combat_settings<physical_attack_settings, spellcasting_settings>
	{
		static constexpr physical_attack_defaults physical = {.critical_reach_tiles = 3};
		static constexpr std::array<spell_default, 1> spell_table = {
			{{.spell = creature_spells::ice_strike, .to_tiles = 6, .chance_percent = default_cast_chance_percent}}};

		frost_settings() : combat_settings(physical, spell_table) {}
	};

	class entity_frost final : public combat_script<entity_frost, frost_settings>
	{
	public:
		static constexpr std::string_view script_name = "frost";
		static constexpr creature_ref creature = {.id = 33, .internal_name = "frost"};

		using combat_script::combat_script;
	};

} // namespace hb::server::scripts
