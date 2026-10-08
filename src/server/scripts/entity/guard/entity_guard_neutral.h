#pragma once

#include "server/scripts/entity/critical_and_spell/critical_and_spell_combat.h"
#include "server/scripts/entity/guard/guard_combat_settings.h"

#include <string_view>

// The Neutral guard (HB-0401): the critical-and-spell combat style (critical_and_spell_combat.h) on creature type 58.

namespace hb::server::scripts
{

	class entity_guard_neutral final : public critical_and_spell_script<entity_guard_neutral, guard_combat_settings>
	{
	public:
		static constexpr std::string_view script_name = "guard_neutral";
		static constexpr creature_ref creature = {.id = 58, .internal_name = "guard_neutral"};

		using critical_and_spell_script::critical_and_spell_script;
	};

} // namespace hb::server::scripts
