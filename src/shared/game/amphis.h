#pragma once

#include "shared/game/creature.h"

#include <cstdint>

namespace hb::shared::game
{

	// The Amphis (snake) entity. Its OWN shared class, compiled into both the client and the server, so
	// its action set and mechanics can never drift between them and any change is made explicitly here.
	//
	// Action set: Amphis uses the default creature model unchanged - ALL 5 canonical actions are DEFINED
	// (stand, walk, attack, hit, dying), each carrying art in amphis.pak.
	//
	// This is the per-entity pattern. An entity that DEFINES FEWER actions (e.g. a static NPC with only
	// stand), defines MORE than the 5 canonical ones, or needs custom timing/behaviour overrides the
	// creature hooks (action_count / action_timing_at / can_start / ...) in its own class and documents
	// its action set in this comment - the class is the single source of truth for that entity's
	// mechanics. (The 1999 "Amp" monster, type 22, is the ART source only; gameplay properties are
	// authored fresh, not ported.)
	class amphis final : public creature
	{
	public:
		explicit amphis(std::uint16_t display_id)
			: creature(display_id)
		{
		}
	};

} // namespace hb::shared::game
