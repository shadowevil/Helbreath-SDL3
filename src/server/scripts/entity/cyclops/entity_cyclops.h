#pragma once

#include "server/scripts/entity/attack_modules/combat_script.h"
#include "server/scripts/entity/attack_modules/creature_spells.h"

#include <array>
#include <string_view>

// The Cyclops (HB-0410, user 2026-10-08: "the cyclops has a 3 tile critical strike and a 6 tile lightning range"; HB-0413):
// the combat modules (combat_script.h) on creature type 19 - a critical within 3 tiles with no bonus damage, Lightning
// out to 6 at a 50% chance.

namespace hb::server::scripts
{

	struct cyclops_settings : combat_settings<physical_attack_settings, spellcasting_settings>
	{
		static constexpr physical_attack_defaults physical = {.critical_reach_tiles = 3};
		static constexpr std::array<spell_default, 1> spell_table = {
			{{.spell = creature_spells::lightning, .to_tiles = 6, .chance_percent = default_cast_chance_percent}}};

		cyclops_settings() : combat_settings(physical, spell_table) {}
	};

	class entity_cyclops final : public combat_script<entity_cyclops, cyclops_settings>
	{
	public:
		static constexpr std::string_view script_name = "cyclops";
		static constexpr creature_ref creature = {.id = 19, .internal_name = "cyclops"};

		using combat_script::combat_script;
	};

} // namespace hb::server::scripts
