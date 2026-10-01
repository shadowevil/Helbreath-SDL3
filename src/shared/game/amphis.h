#pragma once

#include "shared/game/creature.h"

#include <cstdint>

namespace hb::shared::game
{

	// The Amphis (snake): its own shared class, so client and server share its mechanics. It keeps the default
	// creature model (all 5 actions); an entity needing more or fewer overrides the creature hooks here.
	class amphis final : public creature
	{
	public:
		explicit amphis(std::uint16_t display_id)
			: creature(display_id)
		{
		}
	};

} // namespace hb::shared::game
