#pragma once

#include "server/scripts/script_binding.h"
#include "server/scripts/script_registry.h"
#include "server/scripts/script_types.h"

#include "shared/util/claude_testing.h"

#include <cstdint>

// THE GLOBAL EVENT SCRIPTS (HB-0395, plan creature_scripting sect. 3): no entity, one instance for the world.
// The id enum and the register list, written plainly - no self-registration. Ripping a script out is deleting its
// files, its id and its line here; an id is never reused. Every new value goes to the wiki in the same wave.

namespace hb::server::scripts
{

	enum class global_event_script_id : std::uint16_t
	{
		none = 0,
#ifdef DEF_CLAUDE_TESTING
		// The self-test's probe scripts (probe_scripts.h), registered by the self-tests alone.
		probe_first = probe_script_id_first,
		probe_second,
#endif
	};
	template <>
	inline constexpr bool is_script_id<global_event_script_id> = true;
	template <>
	inline constexpr script_type script_id_kind<global_event_script_id> = script_type::global_event;

	// Every shipped global_event script, one line each:
	// registry.add<global_double_experience>(global_event_script_id::<name>);
	inline void register_global_event_scripts([[maybe_unused]] script_registry& registry)
	{
	}

} // namespace hb::server::scripts
