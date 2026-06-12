#pragma once

#include "events.h"
#include "renderer.h"

#include <filesystem>
#include <string_view>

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

	// One-time setup after the renderer exists: bootstrap assets (loading screen,
	// cursor, fonts) load here, synchronously, before the first frame.
	// debug_start_screen (agent/test tooling) boots directly into a named screen;
	// empty = the normal splash boot.
	[[nodiscard]] virtual bool initialize(renderer& target, const std::filesystem::path& asset_root,
	                                      std::string_view debug_start_screen) = 0;

	virtual void handle_event(const event& incoming) = 0;
	virtual void update(double step_seconds) = 0;
	virtual void render(renderer& target, double interpolation_alpha) = 0;

	// Polled by the application each frame; true ends the run loop cleanly.
	[[nodiscard]] virtual bool wants_quit() const
	{
		return false;
	}
};

} // namespace hb::client
