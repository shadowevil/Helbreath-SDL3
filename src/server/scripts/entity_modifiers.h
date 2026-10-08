#pragma once

#include "server/scripts/script_binding.h"
#include "server/scripts/script_registry.h"
#include "server/scripts/script_types.h"

#include "shared/util/claude_testing.h"

#include <cstdint>

// THE ENTITY MODIFIERS (HB-0395, plan creature_scripting sect. 3): picked per spawn by weight.
// The id enum and the register list, written plainly - no self-registration. Ripping a script out is deleting its
// files, its id and its line here; an id is never reused. Every new value goes to the wiki in the same wave.

namespace hb::server::scripts
{

	enum class entity_modifier_id : std::uint16_t
	{
		none = 0,
#ifdef DEF_CLAUDE_TESTING
		// The self-test's probe scripts (probe_scripts.h), registered by the self-tests alone.
		probe_first = probe_script_id_first,
		probe_second,
		probe_third,
		probe_fourth,
		probe_tunable,
#endif
	};
	template <>
	inline constexpr bool is_script_id<entity_modifier_id> = true;
	template <>
	inline constexpr script_type script_id_kind<entity_modifier_id> = script_type::entity_modifier;

	// Every shipped entity_modifier script, one line each:
	// registry.add<modifier_explosive>(entity_modifier_id::<name>);
	inline void register_entity_modifiers([[maybe_unused]] script_registry& registry)
	{
	}

} // namespace hb::server::scripts
