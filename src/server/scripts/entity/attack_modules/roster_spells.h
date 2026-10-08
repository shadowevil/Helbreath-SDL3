#pragma once

#include "server/scripts/script_types.h"

// The spells the roster's entity scripts cast (HB-0413), one copy each, checked against the spell catalog at link
// (a renumbered or renamed spell faults the scripts naming it). Ids and names are hb_world.spells.

namespace hb::server::scripts::roster_spells
{

	inline constexpr spell_ref blizzard = {.id = 7, .internal_name = "blizzard"};
	inline constexpr spell_ref fire_ball = {.id = 13, .internal_name = "fire_ball"};
	inline constexpr spell_ref mass_fire_strike = {.id = 16, .internal_name = "mass_fire_strike"};
	inline constexpr spell_ref lightning = {.id = 18, .internal_name = "lightning"};
	inline constexpr spell_ref energy_strike = {.id = 21, .internal_name = "energy_strike"};
	inline constexpr spell_ref lightning_strike = {.id = 22, .internal_name = "lightning_strike"};
	inline constexpr spell_ref lightning_bolt = {.id = 25, .internal_name = "lightning_bolt"};
	inline constexpr spell_ref bloody_shock_wave = {.id = 26, .internal_name = "bloody_shock_wave"};
	inline constexpr spell_ref ice_strike = {.id = 28, .internal_name = "ice_strike"};
	inline constexpr spell_ref mass_chill_wind = {.id = 29, .internal_name = "mass_chill_wind"};
	inline constexpr spell_ref paralyze = {.id = 45, .internal_name = "paralyze"};

} // namespace hb::server::scripts::roster_spells
