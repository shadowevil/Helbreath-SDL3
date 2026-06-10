#pragma once

#include "events.h"
#include "renderer.h"

namespace hb::client
{

// Base interface for the game layer. The application layer drives it: events are routed
// in, update() runs at the fixed simulation step (possibly several times per frame),
// render() runs once per frame with the accumulator's interpolation alpha (0..1, how far
// between the previous and current simulation states the frame falls).
class game
{
public:
	virtual ~game() = default;

	virtual void handle_event(const event& incoming) = 0;
	virtual void update(double step_seconds) = 0;
	virtual void render(renderer& target, double interpolation_alpha) = 0;
};

} // namespace hb::client
