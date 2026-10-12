#pragma once

#include "server/scripts/entity/attack_modules/combat_script.h"
#include "server/scripts/entity/attack_modules/creature_spells.h"

#include <array>
#include <string_view>

// The Orc Mage (HB-0413, user 2026-10-08): the combat modules (combat_script.h) on creature type 12.

namespace hb::server::scripts
{

	struct orc_mage_settings : combat_settings<physical_attack_settings, spellcasting_settings>
	{
		static constexpr physical_attack_defaults physical = {.basic_reach_tiles = 1};
		static constexpr std::array<spell_default, 1> spell_table = {
			{{.spell = creature_spells::fire_ball, .to_tiles = 8, .chance_percent = default_cast_chance_percent}}};

		orc_mage_settings() : combat_settings(physical, spell_table) {}
	};

	class entity_orc_mage final : public combat_script<entity_orc_mage, orc_mage_settings>
	{
	public:
		static constexpr std::string_view script_name = "orc_mage";
		static constexpr creature_ref creature = {.id = 12, .internal_name = "orc_mage"};

		using combat_script::combat_script;
	};

} // namespace hb::server::scripts
