#pragma once

#include "server/scripts/entity/critical_and_spell/critical_and_spell_combat.h"
#include "server/scripts/entity/guard/guard_combat_settings.h"

#include <string_view>

// The Aresden guard (HB-0401): the critical-and-spell combat style (critical_and_spell_combat.h) on creature type 56.

namespace hb::server::scripts
{

	class entity_guard_aresden final : public critical_and_spell_script<entity_guard_aresden, guard_combat_settings>
	{
	public:
		static constexpr std::string_view script_name = "guard_aresden";
		static constexpr creature_ref creature = {.id = 56, .internal_name = "guard_aresden"};

		using critical_and_spell_script::critical_and_spell_script;
	};

} // namespace hb::server::scripts
