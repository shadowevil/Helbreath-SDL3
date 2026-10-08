#pragma once

#include "server/scripts/entity/attack_modules/combat_script.h"
#include "server/scripts/entity/attack_modules/creature_spells.h"

#include <array>
#include <string_view>

// The Dragon (HB-0413, user 2026-10-08): the combat modules (combat_script.h) on creature type 35.
// Creature 35 is bound by id: its internal name changes from barlog to dragon (migration 0026).

namespace hb::server::scripts
{

	struct dragon_settings : combat_settings<physical_attack_settings, spellcasting_settings>
	{
		static constexpr physical_attack_defaults physical = {.critical_reach_tiles = 2};
		static constexpr std::array<spell_default, 1> spell_table = {
			{{.spell = creature_spells::mass_fire_strike, .to_tiles = 6, .chance_percent = default_cast_chance_percent}}};

		dragon_settings() : combat_settings(physical, spell_table) {}
	};

	class entity_dragon final : public combat_script<entity_dragon, dragon_settings>
	{
	public:
		static constexpr std::string_view script_name = "dragon";
		static constexpr creature_ref creature = {.id = 35, .internal_name = "dragon"};
		static constexpr bool bind_by_id_only = true; // its internal name is mid-change

		using combat_script::combat_script;
	};

} // namespace hb::server::scripts
