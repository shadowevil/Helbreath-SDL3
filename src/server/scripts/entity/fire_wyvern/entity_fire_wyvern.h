#pragma once

#include "server/scripts/entity/attack_modules/combat_script.h"
#include "server/scripts/entity/attack_modules/creature_spells.h"

#include <array>
#include <string_view>

// The Fire Wyvern (BOSS) (HB-0413, user 2026-10-08): the combat modules (combat_script.h) on creature type 100.
// A basic swing adjacent, a critical at exactly 2.

namespace hb::server::scripts
{

	struct fire_wyvern_settings : combat_settings<physical_attack_settings, spellcasting_settings>
	{
		static constexpr physical_attack_defaults physical = {
			.critical_reach_tiles = 2,
			.critical_from_tiles = 2,
			.basic_reach_tiles = 1,
			.critical_adds_bonus_damage = true};
		static constexpr std::array<spell_default, 1> spell_table = {
			{{.spell = creature_spells::mass_fire_strike, .to_tiles = 6, .chance_percent = default_cast_chance_percent}}};

		fire_wyvern_settings() : combat_settings(physical, spell_table) {}
	};

	class entity_fire_wyvern final : public combat_script<entity_fire_wyvern, fire_wyvern_settings>
	{
	public:
		static constexpr script_flags flags = {.boss_mode = true, .summon_use = false};
		static constexpr std::string_view script_name = "fire_wyvern";
		static constexpr creature_ref creature = {.id = 100, .internal_name = "fire_wyvern"};

		using combat_script::combat_script;
	};

} // namespace hb::server::scripts
