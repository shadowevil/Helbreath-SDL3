#pragma once

#include "events.h"

#include <cstdint>
#include <string>
#include <vector>

struct SDL_Window;
union SDL_Event;

namespace hb::client
{

	struct graphics_settings;

	// RAII over the SDL3 window and video subsystem, translating SDL events into hb::client events. Never
	// freely resizable: the size is the configured resolution, and Alt+Enter toggles fullscreen.
	class window
	{
	public:
		window(const std::string& title, const graphics_settings& settings);
		~window();

		window(const window&) = delete;
		window& operator=(const window&) = delete;

		// Drains the platform event queue, appending translated events. Alt+Enter and minimize/restore are
		// consumed here and never reach the game.
		void poll_events(std::vector<event>& out_events);

		// Applies the live display settings (fullscreen, or resize + recenter); the app loop then re-applies
		// presentation and fonts.
		void apply_display(const graphics_settings& settings);

		// Current keyboard modifier state (polled, not event-driven) - for "held" inputs like run-on-shift.
		[[nodiscard]] input_modifiers current_modifiers() const;

		// Tracked because leaving fullscreen onto a same-size window leaves the output size unchanged.
		[[nodiscard]] bool is_fullscreen() const { return m_fullscreen; }

		// A minimized window's drawable is 0x0, which crashed the NVIDIA driver (2026-09-10), so the app loop
		// skips rendering and resize work while this is set.
		[[nodiscard]] bool is_minimized() const { return m_minimized; }

		[[nodiscard]] SDL_Window* get_native_handle() const
		{
			return m_window;
		}

	private:
		void toggle_fullscreen();
		// Sets the monitor's display mode for EXCLUSIVE fullscreen only; every other mode uses the desktop's.
		void apply_display_mode(const graphics_settings& settings, bool want_fullscreen);
		// Restores a window created minimized, before the renderer can claim its 0x0 drawable.
		void restore_if_minimized_at_startup();

		// SDL -> hb::client event translation, one handler per SDL event kind.
		[[nodiscard]] static key_code translate_key(std::uint32_t native);
		[[nodiscard]] static mouse_button translate_button(std::uint8_t native);
		[[nodiscard]] static event mouse_motion_event(const SDL_Event& native);
		[[nodiscard]] static event mouse_button_event(const SDL_Event& native);
		[[nodiscard]] static event text_input_event(const SDL_Event& native);
		[[nodiscard]] static event mouse_wheel_event(const SDL_Event& native);
		[[nodiscard]] static event key_event(const SDL_Event& native, event_type type);
		void on_key_down(const SDL_Event& native, std::vector<event>& out_events);

		SDL_Window* m_window = nullptr;
		bool m_fullscreen = false;
		bool m_minimized = false;
	};

} // namespace hb::client
