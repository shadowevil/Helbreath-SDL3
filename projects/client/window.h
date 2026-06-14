#pragma once

#include "events.h"

#include <string>
#include <vector>

struct SDL_Window;

namespace hb::client
{

// Thin RAII wrapper over the SDL3 window. SDL is already the platform abstraction;
// this class only owns lifetime and translates SDL events into hb::client events.
// Owns SDL video subsystem init/quit - one window per application.
class window
{
public:
	window(const std::string& title, int width, int height);
	~window();

	window(const window&) = delete;
	window& operator=(const window&) = delete;

	// Drains the platform event queue, appending translated events.
	void poll_events(std::vector<event>& out_events);

	// Current keyboard modifier state (polled, not event-driven) - for "held" inputs like run-on-shift.
	[[nodiscard]] input_modifiers current_modifiers() const;

	[[nodiscard]] SDL_Window* get_native_handle() const
	{
		return m_window;
	}

private:
	SDL_Window* m_window = nullptr;
};

} // namespace hb::client
