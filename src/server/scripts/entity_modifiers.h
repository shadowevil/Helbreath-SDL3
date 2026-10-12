#pragma once

#include "server/scripts/entity_modifier/entity_modifier_armored.h"
#include "server/scripts/entity_modifier/entity_modifier_berserk.h"
#include "server/scripts/entity_modifier/entity_modifier_explosive.h"
#include "server/scripts/entity_modifier/entity_modifier_poisonous.h"
#include "server/scripts/entity_modifier/entity_modifier_venomous.h"
#include "server/scripts/entity_modifier/entity_modifier_warded.h"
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
		berserk = 1,   // HB-0406: its melee blows hit harder
		warded = 2,    // takes a share off spell and field damage
		armored = 3,   // takes a share off swing and arrow damage
		poisonous = 4, // whoever strikes it in melee is poisoned
		venomous = 5,  // its own melee blows poison the victim
		explosive = 6, // Fire Strike on its death tile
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
	// registry.add<entity_modifier_explosive>(entity_modifier_id::<name>);
	inline void register_entity_modifiers(script_registry& registry)
	{
		registry.add<entity_modifier_berserk>(entity_modifier_id::berserk);
		registry.add<entity_modifier_warded>(entity_modifier_id::warded);
		registry.add<entity_modifier_armored>(entity_modifier_id::armored);
		registry.add<entity_modifier_poisonous>(entity_modifier_id::poisonous);
		registry.add<entity_modifier_venomous>(entity_modifier_id::venomous);
		registry.add<entity_modifier_explosive>(entity_modifier_id::explosive);
	}

} // namespace hb::server::scripts
