#pragma once

#include "server/scripts/entity/attack_modules/combat_script.h"
#include "server/scripts/entity/attack_modules/creature_spells.h"

#include <array>
#include <string_view>

// The Hellhound (HB-0410, user 2026-10-08: a 2 tile critical strike and a 6 tile lightning cast; HB-0413): the combat
// modules (combat_script.h) on creature type 15 - a critical within 2 tiles with no bonus damage, Lightning out to 6
// at a 50% chance.

namespace hb::server::scripts
{

	struct hellhound_settings : combat_settings<physical_attack_settings, spellcasting_settings>
	{
		static constexpr physical_attack_defaults physical = {.critical_reach_tiles = 2};
		static constexpr std::array<spell_default, 1> spell_table = {
			{{.spell = creature_spells::lightning, .to_tiles = 6, .chance_percent = default_cast_chance_percent}}};

		hellhound_settings() : combat_settings(physical, spell_table) {}
	};

	class entity_hellhound final : public combat_script<entity_hellhound, hellhound_settings>
	{
	public:
		static constexpr std::string_view script_name = "hellhound";
		static constexpr creature_ref creature = {.id = 15, .internal_name = "hellhound"};

		using combat_script::combat_script;
	};

} // namespace hb::server::scripts
