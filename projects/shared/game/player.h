#pragma once

#include "shared/game/entity.h"

namespace hb::shared::game
{

// A player character. Thin for now by design - the entity base carries the
// general logic, and player-specific rules (stats, stance handling, equipment
// effects on timing) arrive with the in-game systems. Both client and server
// instantiate this same class for the same character.
class player final : public entity
{
public:
	player() = default;

	// peace <-> combat stance flip, preserving the current movement state
	void toggle_stance()
	{
		switch (action())
		{
		case entity_action::stand_peace:
			start_action(entity_action::stand_combat);
			break;
		case entity_action::stand_combat:
			start_action(entity_action::stand_peace);
			break;
		case entity_action::walk_peace:
			start_action(entity_action::walk_combat);
			break;
		case entity_action::walk_combat:
			start_action(entity_action::walk_peace);
			break;
		default:
			break;
		}
	}
};

} // namespace hb::shared::game