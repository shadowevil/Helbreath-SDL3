#pragma once

#include "server/scripts/entity/attack_modules/combat_script.h"
#include "server/scripts/entity/attack_modules/creature_spells.h"

#include <array>

// The three guards' shared settings file (HB-0401, user 2026-10-07; HB-0413): a critical swing within 4 tiles with no
// bonus damage, and Lightning over the whole reach out to 6 at a 50% chance (user 2026-10-08: spell casts for all mobs
// are a 50% chance at any point), the cadence the attack delay (no cast pause).

namespace hb::server::scripts
{

	struct guard_combat_settings : combat_settings<physical_attack_settings, spellcasting_settings>
	{
		static constexpr physical_attack_defaults physical = {.critical_reach_tiles = 4};
		static constexpr std::array<spell_default, 1> spell_table = {
			{{.spell = creature_spells::lightning, .to_tiles = 6, .chance_percent = default_cast_chance_percent}}};

		guard_combat_settings() : combat_settings(physical, spell_table) {}
	};

} // namespace hb::server::scripts
