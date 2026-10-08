#pragma once

#include "server/scripts/behavior/behavior_faction_enforcer.h"
#include "server/scripts/script_binding.h"
#include "server/scripts/script_registry.h"
#include "server/scripts/script_types.h"

#include "shared/util/claude_testing.h"

#include <cstdint>

// THE BEHAVIOR SCRIPTS (HB-0395, plan creature_scripting sect. 3): one or many creature types each.
// The id enum and the register list, written plainly - no self-registration. Ripping a script out is deleting its
// files, its id and its line here; an id is never reused. Every new value goes to the wiki in the same wave.

namespace hb::server::scripts
{

	enum class behavior_script_id : std::uint16_t
	{
		none = 0,
		faction_enforcer = 1, // HB-0401: hunts the nearest enemy, player or creature
#ifdef DEF_CLAUDE_TESTING
		// The self-test's probe scripts (probe_scripts.h), registered by the self-tests alone.
		probe_first = probe_script_id_first,
		probe_second,
		probe_third,
#endif
	};
	template <>
	inline constexpr bool is_script_id<behavior_script_id> = true;
	template <>
	inline constexpr script_type script_id_kind<behavior_script_id> = script_type::behavior;

	// Every shipped behavior script, one line each:
	// registry.add<behavior_caster>(behavior_script_id::<name>);
	inline void register_behavior_scripts(script_registry& registry)
	{
		registry.add<behavior_faction_enforcer>(behavior_script_id::faction_enforcer);
	}

} // namespace hb::server::scripts
