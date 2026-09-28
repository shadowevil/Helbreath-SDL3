#pragma once

#include "events.h"

#include <string>
#include <vector>

struct SDL_Window;

namespace hb::client
{

	struct graphics_settings;

	// Thin RAII wrapper over the SDL3 window. SDL is already the platform abstraction;
	// this class only owns lifetime and translates SDL events into hb::client events.
	// Owns SDL video subsystem init/quit - one window per application. The window is never
	// freely resizable: its size is the configured resolution, and Alt+Enter toggles
	// borderless fullscreen (user directive - resolution changes only via the settings).
	class window
	{
	public:
		window(const std::string& title, const graphics_settings& settings);
		~window();

		window(const window&) = delete;
		window& operator=(const window&) = delete;

		// Drains the platform event queue, appending translated events. Alt+Enter is consumed here
		// (toggles fullscreen) and never reaches the game. Minimize/restore are also consumed here (they
		// update is_minimized()) and never reach the game either.
		void poll_events(std::vector<event>& out_events);

		// Applies the live display settings: toggles borderless fullscreen and/or resizes + recenters the
		// windowed window to the configured resolution. The app loop then re-applies presentation + fonts.
		void apply_display(const graphics_settings& settings);

		// Current keyboard modifier state (polled, not event-driven) - for "held" inputs like run-on-shift.
		[[nodiscard]] input_modifiers current_modifiers() const;

		// Whether the window is in borderless fullscreen. The renderer's presentation depends on it, and the
		// OUTPUT SIZE alone cannot detect a change: leaving fullscreen onto a windowed size that happens to
		// match leaves the size identical while the presentation must still be rebuilt.
		[[nodiscard]] bool is_fullscreen() const { return m_fullscreen; }

		// Whether the window is minimized (iconified). A minimized window's drawable area collapses to 0x0;
		// recreating the GPU swapchain (or presenting to it) against that size crashed inside the NVIDIA
		// Vulkan/OpenGL driver (nvoglv64.dll, integer divide-by-zero, measured 2026-09-10 launching with
		// `-WindowStyle Minimized`). The app loop uses this - alongside the output size, which is the more
		// direct signal but lags one event behind on some backends - to skip rendering and resize work while
		// there is nothing to draw to.
		[[nodiscard]] bool is_minimized() const { return m_minimized; }

		[[nodiscard]] SDL_Window* get_native_handle() const
		{
			return m_window;
		}

	private:
		void toggle_fullscreen();
		// Sets (or clears) the monitor's display mode. Only EXCLUSIVE fullscreen sets one - the game
		// owns the panel there and nowhere else; every other mode passes null, SDL's desktop mode.
		void apply_display_mode(const graphics_settings& settings, bool want_fullscreen);

		SDL_Window* m_window = nullptr;
		bool m_fullscreen = false;
		bool m_minimized = false;
	};

} // namespace hb::client
