#pragma once

#include "server/scripts/entity/critical_and_spell/critical_and_spell_combat.h"

// The three guards' shared settings file (HB-0401, user 2026-10-07): a critical swing within 4 tiles, Lightning "farther
// than 4 tiles away up to 6", the cadence the attack delay (no cast pause).

namespace hb::server::scripts
{

	struct guard_combat_settings : critical_and_spell_settings
	{
		static constexpr critical_and_spell_defaults defaults = {
			.critical_reach_tiles = 4, .ranged_spell_id = lightning.id, .cast_max_tiles = 6, .cast_pause_ms = 0};

		guard_combat_settings() : critical_and_spell_settings(defaults) {}
	};

} // namespace hb::server::scripts
