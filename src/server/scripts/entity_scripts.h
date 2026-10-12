#pragma once

#include "server/scripts/entity/cyclops/entity_cyclops.h"
#include "server/scripts/entity/guard/entity_guard_aresden.h"
#include "server/scripts/entity/guard/entity_guard_elvine.h"
#include "server/scripts/entity/guard/entity_guard_neutral.h"
#include "server/scripts/entity/hellhound/entity_hellhound.h"
#include "server/scripts/entity/beholder/entity_beholder.h"
#include "server/scripts/entity/centaurus/entity_centaurus.h"
#include "server/scripts/entity/demon/entity_demon.h"
#include "server/scripts/entity/dragon/entity_dragon.h"
#include "server/scripts/entity/ettin/entity_ettin.h"
#include "server/scripts/entity/fire_wyvern/entity_fire_wyvern.h"
#include "server/scripts/entity/frost/entity_frost.h"
#include "server/scripts/entity/gargoyle/entity_gargoyle.h"
#include "server/scripts/entity/giant_frog/entity_giant_frog.h"
#include "server/scripts/entity/giant_lizard/entity_giant_lizard.h"
#include "server/scripts/entity/hellclaw/entity_hellclaw.h"
#include "server/scripts/entity/liche/entity_liche.h"
#include "server/scripts/entity/master_mage_orc/entity_master_mage_orc.h"
#include "server/scripts/entity/minotaur/entity_minotaur.h"
#include "server/scripts/entity/nizie/entity_nizie.h"
#include "server/scripts/entity/ogre/entity_ogre.h"
#include "server/scripts/entity/orc_mage/entity_orc_mage.h"
#include "server/scripts/entity/skeleton/entity_skeleton.h"
#include "server/scripts/entity/stalker/entity_stalker.h"
#include "server/scripts/entity/tentocle/entity_tentocle.h"
#include "server/scripts/entity/tigerworm/entity_tigerworm.h"
#include "server/scripts/entity/unicorn/entity_unicorn.h"
#include "server/scripts/entity/wyvern/entity_wyvern.h"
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
		guard_aresden = 1, // HB-0401: a critical within its reach, Lightning at 50%
		guard_elvine = 2,
		guard_neutral = 3,
		cyclops = 4,   // HB-0410: a critical within 3 tiles, Lightning out to 6 at 50%
		hellhound = 5, // HB-0410: a critical within 2 tiles, Lightning out to 6
		skeleton = 6, // HB-0413: creature 11
		orc_mage = 7, // HB-0413: creature 12
		giant_frog = 8, // HB-0413: creature 16
		beholder = 9, // HB-0413: creature 21
		tentocle = 10, // HB-0413: creature 26
		ogre = 11, // HB-0413: creature 23
		stalker = 12, // HB-0413: creature 30
		ettin = 13, // HB-0413: creature 36
		gargoyle = 14, // HB-0413: creature 39
		centaurus = 15, // HB-0413: creature 40
		minotaur = 16, // HB-0413: creature 43
		frost = 17, // HB-0413: creature 33
		liche = 18, // HB-0413: creature 29
		unicorn = 19, // HB-0413: creature 38
		master_mage_orc = 20, // HB-0413: creature 42
		demon = 21, // HB-0413: creature 37
		nizie = 22, // HB-0413: creature 44
		dragon = 23, // HB-0413: creature 35
		giant_lizard = 24, // HB-0413: creature 41
		hellclaw = 25, // HB-0413: creature 45
		tigerworm = 26, // HB-0413: creature 46
		wyvern = 27, // HB-0413: creature 47
		fire_wyvern = 28, // HB-0413: creature 100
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
		registry.add<entity_cyclops>(entity_script_id::cyclops);
		registry.add<entity_hellhound>(entity_script_id::hellhound);
		registry.add<entity_skeleton>(entity_script_id::skeleton);
		registry.add<entity_orc_mage>(entity_script_id::orc_mage);
		registry.add<entity_giant_frog>(entity_script_id::giant_frog);
		registry.add<entity_beholder>(entity_script_id::beholder);
		registry.add<entity_tentocle>(entity_script_id::tentocle);
		registry.add<entity_ogre>(entity_script_id::ogre);
		registry.add<entity_stalker>(entity_script_id::stalker);
		registry.add<entity_ettin>(entity_script_id::ettin);
		registry.add<entity_gargoyle>(entity_script_id::gargoyle);
		registry.add<entity_centaurus>(entity_script_id::centaurus);
		registry.add<entity_minotaur>(entity_script_id::minotaur);
		registry.add<entity_frost>(entity_script_id::frost);
		registry.add<entity_liche>(entity_script_id::liche);
		registry.add<entity_unicorn>(entity_script_id::unicorn);
		registry.add<entity_master_mage_orc>(entity_script_id::master_mage_orc);
		registry.add<entity_demon>(entity_script_id::demon);
		registry.add<entity_nizie>(entity_script_id::nizie);
		registry.add<entity_dragon>(entity_script_id::dragon);
		registry.add<entity_giant_lizard>(entity_script_id::giant_lizard);
		registry.add<entity_hellclaw>(entity_script_id::hellclaw);
		registry.add<entity_tigerworm>(entity_script_id::tigerworm);
		registry.add<entity_wyvern>(entity_script_id::wyvern);
		registry.add<entity_fire_wyvern>(entity_script_id::fire_wyvern);
	}

} // namespace hb::server::scripts
