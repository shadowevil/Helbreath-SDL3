#pragma once

#include "game.h"

namespace hb::client
{

// The Helbreath game. Will host the screen state machine (login, character select,
// on-game, ...) that replaces the original's DEF_GAMEMODE_* dispatch.
class helbreath_game final : public game
{
public:
	void handle_event(const event& incoming) override;
	void update(double step_seconds) override;
	void render(renderer& target, double interpolation_alpha) override;
};

} // namespace hb::client
