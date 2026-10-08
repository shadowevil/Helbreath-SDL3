#pragma once

#include "server/scripts/entity/guard/entity_guard_aresden.h"
#include "server/scripts/entity/guard/entity_guard_elvine.h"
#include "server/scripts/entity/guard/entity_guard_neutral.h"
#include "server/scripts/script_binding.h"
#include "server/scripts/script_registry.h"
#include "server/scripts/script_types.h"

#include "shared/util/claude_testing.h"

#include <cstdint>

// THE ENTITY SCRIPTS (HB-0395, plan creature_scripting sect. 3): one creature type each.
// The id enum and the register list, written plainly - no self-registration. Ripping a script out is deleting its
// files, its id and its line here; an id is never reused. Every new value goes to the wiki in the same wave.

namespace hb::server::scripts
{

	enum class entity_script_id : std::uint16_t
	{
		none = 0,
		guard_aresden = 1, // HB-0401: always critical within its reach, Lightning beyond
		guard_elvine = 2,
		guard_neutral = 3,
#ifdef DEF_CLAUDE_TESTING
		// The self-test's probe scripts (probe_scripts.h), registered by the self-tests alone.
		probe_first = probe_script_id_first,
		probe_second,
		probe_third,
#endif
	};
	template <>
	inline constexpr bool is_script_id<entity_script_id> = true;
	template <>
	inline constexpr script_type script_id_kind<entity_script_id> = script_type::entity;

	// Every shipped entity script, one line each:
	// registry.add<entity_abaddon>(entity_script_id::<name>);
	inline void register_entity_scripts(script_registry& registry)
	{
		registry.add<entity_guard_aresden>(entity_script_id::guard_aresden);
		registry.add<entity_guard_elvine>(entity_script_id::guard_elvine);
		registry.add<entity_guard_neutral>(entity_script_id::guard_neutral);
	}

} // namespace hb::server::scripts
