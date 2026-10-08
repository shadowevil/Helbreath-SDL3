#pragma once

#include "server/scripts/entity/attack_modules/combat_script.h"
#include "server/scripts/entity/attack_modules/creature_spells.h"

#include <array>
#include <string_view>

// The Wyvern (BOSS) (HB-0413, user 2026-10-08): the combat modules (combat_script.h) on creature type 47.
// A basic swing adjacent, a critical at exactly 2; Blizzard lands a random 0-2 tiles past its target.

namespace hb::server::scripts
{

	struct wyvern_settings : combat_settings<physical_attack_settings, spellcasting_settings>
	{
		static constexpr physical_attack_defaults physical = {
			.critical_reach_tiles = 2,
			.critical_from_tiles = 2,
			.basic_reach_tiles = 1,
			.critical_adds_bonus_damage = true};
		static constexpr std::array<spell_default, 2> spell_table = {
			{{.spell = creature_spells::blizzard,
			  .to_tiles = 6,
			  .chance_percent = 25,
			  .aim_behind_tiles = 2,
			  .aim_behind_random = true},
			 {.spell = creature_spells::mass_chill_wind, .to_tiles = 6, .chance_percent = 25}}};

		wyvern_settings() : combat_settings(physical, spell_table) {}
	};

	class entity_wyvern final : public combat_script<entity_wyvern, wyvern_settings>
	{
	public:
		static constexpr script_flags flags = {.boss_mode = true, .summon_use = false};
		static constexpr std::string_view script_name = "wyvern";
		static constexpr creature_ref creature = {.id = 47, .internal_name = "wyvern"};

		using combat_script::combat_script;
	};

} // namespace hb::server::scripts
