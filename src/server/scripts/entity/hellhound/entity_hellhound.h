#pragma once

#include "server/scripts/entity/critical_and_spell/critical_and_spell_combat.h"

#include <string_view>

// The Hellhound (HB-0410, user 2026-10-08: a 2 tile critical strike and a 6 tile lightning cast): the
// critical-and-spell combat style (critical_and_spell_combat.h) on creature type 15.

namespace hb::server::scripts
{

	struct hellhound_settings : critical_and_spell_settings
	{
		static constexpr critical_and_spell_defaults defaults = {
			.critical_reach_tiles = 2, .ranged_spell_id = lightning.id, .cast_max_tiles = 6, .cast_pause_ms = 0};

		hellhound_settings() : critical_and_spell_settings(defaults) {}
	};

	class entity_hellhound final : public critical_and_spell_script<entity_hellhound, hellhound_settings>
	{
	public:
		static constexpr std::string_view script_name = "hellhound";
		static constexpr creature_ref creature = {.id = 15, .internal_name = "hellhound"};

		using critical_and_spell_script::critical_and_spell_script;
	};

} // namespace hb::server::scripts
