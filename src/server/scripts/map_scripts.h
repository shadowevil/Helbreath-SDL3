#pragma once

#include "server/scripts/script_binding.h"
#include "server/scripts/script_registry.h"
#include "server/scripts/script_types.h"

#include "shared/util/claude_testing.h"

#include <cstdint>

// THE MAP SCRIPTS (HB-0395, plan creature_scripting sect. 3): one map each.
// The id enum and the register list, written plainly - no self-registration. Ripping a script out is deleting its
// files, its id and its line here; an id is never reused. Every new value goes to the wiki in the same wave.

namespace hb::server::scripts
{

	enum class map_script_id : std::uint16_t
	{
		none = 0,
#ifdef DEF_CLAUDE_TESTING
		// The self-test's probe scripts (probe_scripts.h), registered by the self-tests alone.
		probe_first = probe_script_id_first,
#endif
	};
	template <>
	inline constexpr bool is_script_id<map_script_id> = true;
	template <>
	inline constexpr script_type script_id_kind<map_script_id> = script_type::map;

	// Every shipped map script, one line each:
	// registry.add<map_training_grounds>(map_script_id::<name>);
	inline void register_map_scripts([[maybe_unused]] script_registry& registry)
	{
	}

} // namespace hb::server::scripts
