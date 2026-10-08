#pragma once

#include "server/scripts/entity/critical_and_spell/critical_and_spell_combat.h"

#include <string_view>

// The Cyclops (HB-0410, user 2026-10-08: "the cyclops has a 3 tile critical strike and a 6 tile lightning range. So 3,
// then 3 more for lightning"): the critical-and-spell combat style (critical_and_spell_combat.h) on creature type 19.

namespace hb::server::scripts
{

	struct cyclops_settings : critical_and_spell_settings
	{
		static constexpr critical_and_spell_defaults defaults = {
			.critical_reach_tiles = 3, .ranged_spell_id = lightning.id, .cast_max_tiles = 6, .cast_pause_ms = 0};

		cyclops_settings() : critical_and_spell_settings(defaults) {}
	};

	class entity_cyclops final : public critical_and_spell_script<entity_cyclops, cyclops_settings>
	{
	public:
		static constexpr std::string_view script_name = "cyclops";
		static constexpr creature_ref creature = {.id = 19, .internal_name = "cyclops"};

		using critical_and_spell_script::critical_and_spell_script;
	};

} // namespace hb::server::scripts
