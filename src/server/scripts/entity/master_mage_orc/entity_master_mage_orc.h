#pragma once

#include "server/scripts/entity/attack_modules/combat_script.h"
#include "server/scripts/entity/attack_modules/creature_spells.h"

#include <array>
#include <string_view>

// The Master Mage Orc (HB-0413, user 2026-10-08): the combat modules (combat_script.h) on creature type 42.

namespace hb::server::scripts
{

	struct master_mage_orc_settings : combat_settings<physical_attack_settings, spellcasting_settings>
	{
		static constexpr physical_attack_defaults physical = {.critical_reach_tiles = 2};
		static constexpr std::array<spell_default, 1> spell_table = {
			{{.spell = creature_spells::mass_fire_strike, .to_tiles = 6, .chance_percent = default_cast_chance_percent}}};

		master_mage_orc_settings() : combat_settings(physical, spell_table) {}
	};

	class entity_master_mage_orc final : public combat_script<entity_master_mage_orc, master_mage_orc_settings>
	{
	public:
		static constexpr std::string_view script_name = "master_mage_orc";
		static constexpr creature_ref creature = {.id = 42, .internal_name = "master_mage_orc"};

		using combat_script::combat_script;
	};

} // namespace hb::server::scripts
