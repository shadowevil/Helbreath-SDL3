#include "window.h"

#include "graphics_settings.h"

#include "shared/util/log.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <format>
#include <stdexcept>
#include <utility>

namespace hb::client
{
	window::window(const std::string& title, const graphics_settings& settings)
		: m_fullscreen(settings.mode != window_mode::windowed)
	{
		if (!SDL_Init(SDL_INIT_VIDEO))
		{
			throw std::runtime_error(std::format("SDL_Init failed: {}", SDL_GetError()));
		}

		// Not resizable (the size is the resolution setting). HIGH_PIXEL_DENSITY draws at native pixels on a
		// scaled desktop: output px != window points, while mouse input stays in points.
		const SDL_WindowFlags flags =
			SDL_WINDOW_HIGH_PIXEL_DENSITY | (m_fullscreen ? SDL_WINDOW_FULLSCREEN : 0);
		m_window = SDL_CreateWindow(title.c_str(), settings.output_width, settings.output_height, flags);
		if (m_window == nullptr)
		{
			SDL_Quit();
			throw std::runtime_error(std::format("SDL_CreateWindow failed: {}", SDL_GetError()));
		}

		restore_if_minimized_at_startup();
		m_minimized = (SDL_GetWindowFlags(m_window) & SDL_WINDOW_MINIMIZED) != 0;

		// the game draws its own cursor sprite (original behavior)
		SDL_HideCursor();

		// textboxes consume text_input events; always-on is harmless for now
		SDL_StartTextInput(m_window);
	}

	window::~window()
	{
		SDL_DestroyWindow(m_window);
		SDL_Quit();
	}

	void window::restore_if_minimized_at_startup()
	{
		// the 0x0 crash is inside SDL_CreateRenderer (2026-09-11), so no per-frame guard can catch it
		if ((SDL_GetWindowFlags(m_window) & SDL_WINDOW_MINIMIZED) == 0)
		{
			return;
		}
		SDL_RestoreWindow(m_window);
		SDL_SyncWindow(m_window); // block until the restore actually lands - never let the renderer see 0x0
		if ((SDL_GetWindowFlags(m_window) & SDL_WINDOW_MINIMIZED) != 0)
		{
			log::warning("window still reports minimized after a forced restore at startup - the "
			             "renderer may still see a 0x0 drawable");
		}
	}

	void window::toggle_fullscreen()
	{
		m_fullscreen = !m_fullscreen;
		if (!SDL_SetWindowFullscreen(m_window, m_fullscreen))
		{
			log::warning("fullscreen toggle failed: {}", SDL_GetError());
			m_fullscreen = !m_fullscreen;
		}
	}

	void window::apply_display(const graphics_settings& settings)
	{
		// fullscreen first, then the windowed size; the app loop follows the output-size change
		const bool want_fullscreen = settings.mode != window_mode::windowed;
		// the mode goes first, so the monitor comes up in it rather than the desktop's and then switching
		apply_display_mode(settings, want_fullscreen);
		if (want_fullscreen != m_fullscreen)
		{
			m_fullscreen = want_fullscreen;
			if (!SDL_SetWindowFullscreen(m_window, m_fullscreen))
			{
				log::warning("window mode change failed: {}", SDL_GetError());
				m_fullscreen = !m_fullscreen;
			}
		}
		if (!m_fullscreen)
		{
			SDL_SetWindowSize(m_window, settings.output_width, settings.output_height);
			SDL_SetWindowPosition(m_window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
		}
	}

	void window::apply_display_mode(const graphics_settings& settings, bool want_fullscreen)
	{
		// a null mode is SDL's desktop mode: the game owns the monitor only in exclusive fullscreen
		if (!want_fullscreen || settings.mode != window_mode::exclusive_fullscreen)
		{
			SDL_SetWindowFullscreenMode(m_window, nullptr);
			return;
		}
		// the chosen size and rate; 0 (Unlimited) means whatever the monitor already runs at
		SDL_DisplayMode wanted{};
		const SDL_DisplayID display = SDL_GetDisplayForWindow(m_window);
		const float rate = static_cast<float>(std::max(0, settings.refresh_rate));
		if (!SDL_GetClosestFullscreenDisplayMode(display, settings.output_width, settings.output_height, rate,
		                                         true, &wanted))
		{
			log::warning("no exclusive {}x{} mode on this display ({}); using the desktop mode",
			             settings.output_width, settings.output_height, SDL_GetError());
			SDL_SetWindowFullscreenMode(m_window, nullptr);
			return;
		}
		if (!SDL_SetWindowFullscreenMode(m_window, &wanted))
		{
			log::warning("exclusive display mode failed: {}", SDL_GetError());
		}
	}

	input_modifiers window::current_modifiers() const
	{
		const SDL_Keymod mod = SDL_GetModState();
		input_modifiers modifiers;
		modifiers.shift = (mod & SDL_KMOD_SHIFT) != 0;
		modifiers.ctrl = (mod & SDL_KMOD_CTRL) != 0;
		modifiers.alt = (mod & SDL_KMOD_ALT) != 0;
		return modifiers;
	}

	key_code window::translate_key(std::uint32_t native)
	{
		// SDL key -> the game's key vocabulary; one row per key, both keypad and main-row variants listed
		static constexpr auto native_keys = std::to_array<std::pair<SDL_Keycode, key_code>>({
			{SDLK_UP, key_code::up},
			{SDLK_DOWN, key_code::down},
			{SDLK_LEFT, key_code::left},
			{SDLK_RIGHT, key_code::right},
			{SDLK_RETURN, key_code::enter},
			{SDLK_KP_ENTER, key_code::enter},
			{SDLK_ESCAPE, key_code::escape},
			{SDLK_BACKSPACE, key_code::backspace},
			{SDLK_DELETE, key_code::del},
			{SDLK_HOME, key_code::home},
			{SDLK_END, key_code::end},
			{SDLK_TAB, key_code::tab},
			{SDLK_A, key_code::a},
			{SDLK_B, key_code::b},
			{SDLK_C, key_code::c},
			{SDLK_D, key_code::d},
			{SDLK_E, key_code::e},
			{SDLK_F, key_code::f},
			{SDLK_G, key_code::g},
			{SDLK_H, key_code::h},
			{SDLK_I, key_code::i},
			{SDLK_J, key_code::j},
			{SDLK_K, key_code::k},
			{SDLK_L, key_code::l},
			{SDLK_M, key_code::m},
			{SDLK_N, key_code::n},
			{SDLK_O, key_code::o},
			{SDLK_P, key_code::p},
			{SDLK_Q, key_code::q},
			{SDLK_R, key_code::r},
			{SDLK_S, key_code::s},
			{SDLK_T, key_code::t},
			{SDLK_U, key_code::u},
			{SDLK_V, key_code::v},
			{SDLK_W, key_code::w},
			{SDLK_X, key_code::x},
			{SDLK_Y, key_code::y},
			{SDLK_Z, key_code::z},
			{SDLK_0, key_code::digit_0},
			{SDLK_1, key_code::digit_1},
			{SDLK_2, key_code::digit_2},
			{SDLK_3, key_code::digit_3},
			{SDLK_4, key_code::digit_4},
			{SDLK_5, key_code::digit_5},
			{SDLK_6, key_code::digit_6},
			{SDLK_7, key_code::digit_7},
			{SDLK_8, key_code::digit_8},
			{SDLK_9, key_code::digit_9},
			{SDLK_F1, key_code::f1},
			{SDLK_F2, key_code::f2},
			{SDLK_F3, key_code::f3},
			{SDLK_F4, key_code::f4},
			{SDLK_F5, key_code::f5},
			{SDLK_F6, key_code::f6},
			{SDLK_F7, key_code::f7},
			{SDLK_F8, key_code::f8},
			{SDLK_F9, key_code::f9},
			{SDLK_F10, key_code::f10},
			{SDLK_F11, key_code::f11},
			{SDLK_F12, key_code::f12},
			{SDLK_SPACE, key_code::space},
			{SDLK_INSERT, key_code::insert},
			{SDLK_PAGEUP, key_code::page_up},
			{SDLK_PAGEDOWN, key_code::page_down},
			{SDLK_PLUS, key_code::plus},
			{SDLK_EQUALS, key_code::plus},
			{SDLK_KP_PLUS, key_code::plus},
			{SDLK_MINUS, key_code::minus},
			{SDLK_KP_MINUS, key_code::minus},
			{SDLK_LSHIFT, key_code::shift},
			{SDLK_RSHIFT, key_code::shift},
			{SDLK_LCTRL, key_code::ctrl},
			{SDLK_RCTRL, key_code::ctrl},
			{SDLK_LALT, key_code::alt},
			{SDLK_RALT, key_code::alt},
		});
		for (const auto& [sdl_key, code] : native_keys)
		{
			if (sdl_key == native)
			{
				return code;
			}
		}
		return key_code::other;
	}

	mouse_button window::translate_button(std::uint8_t native)
	{
		switch (native)
		{
		case SDL_BUTTON_LEFT:
			return mouse_button::left;
		case SDL_BUTTON_RIGHT:
			return mouse_button::right;
		case SDL_BUTTON_MIDDLE:
			return mouse_button::middle;
		default:
			return mouse_button::other;
		}
	}

	event window::mouse_motion_event(const SDL_Event& native)
	{
		event moved{event_type::mouse_move};
		moved.x = static_cast<int>(native.motion.x);
		moved.y = static_cast<int>(native.motion.y);
		return moved;
	}

	event window::mouse_button_event(const SDL_Event& native)
	{
		event clicked{native.type == SDL_EVENT_MOUSE_BUTTON_DOWN ? event_type::mouse_button_down
		                                                         : event_type::mouse_button_up};
		clicked.x = static_cast<int>(native.button.x);
		clicked.y = static_cast<int>(native.button.y);
		clicked.button = translate_button(native.button.button);
		return clicked;
	}

	event window::text_input_event(const SDL_Event& native)
	{
		event typed{event_type::text_input};
		typed.text = native.text.text;
		return typed;
	}

	event window::mouse_wheel_event(const SDL_Event& native)
	{
		event wheeled{event_type::mouse_wheel};
		wheeled.wheel = native.wheel.y > 0.0f ? 1 : (native.wheel.y < 0.0f ? -1 : 0);
		wheeled.x = static_cast<int>(native.wheel.mouse_x);
		wheeled.y = static_cast<int>(native.wheel.mouse_y);
		return wheeled;
	}

	event window::key_event(const SDL_Event& native, event_type type)
	{
		event keyed{type};
		// the UNSHIFTED key, so Shift+1 is still 1 and Shift+'=' is still the '+' key (SDL3 reports the shifted
		// symbol in native.key.key on a US layout)
		keyed.key = translate_key(SDL_GetKeyFromScancode(native.key.scancode, SDL_KMOD_NONE, false));
		// the digit row by POSITION: on AZERTY and similar layouts the digits are the shifted symbols, and the
		// spell-slot keys must still be 1-4 there (letters keep following the layout)
		if (native.key.scancode >= SDL_SCANCODE_1 && native.key.scancode <= SDL_SCANCODE_0)
		{
			static constexpr std::array<key_code, 10> digit_row{
				key_code::digit_1, key_code::digit_2, key_code::digit_3, key_code::digit_4, key_code::digit_5,
				key_code::digit_6, key_code::digit_7, key_code::digit_8, key_code::digit_9, key_code::digit_0};
			keyed.key = digit_row[static_cast<std::size_t>(native.key.scancode - SDL_SCANCODE_1)];
		}
		keyed.shift = (native.key.mod & SDL_KMOD_SHIFT) != 0;
		keyed.ctrl = (native.key.mod & SDL_KMOD_CTRL) != 0;
		keyed.alt = (native.key.mod & SDL_KMOD_ALT) != 0;
		keyed.repeat = native.key.repeat; // SDL's own auto-repeat flag, not a timing guess
		return keyed;
	}

	void window::on_key_down(const SDL_Event& native, std::vector<event>& out_events)
	{
		// Alt+Enter toggles fullscreen and is consumed here (never reaches the game as Enter)
		if (native.key.key == SDLK_RETURN && (native.key.mod & SDL_KMOD_ALT) != 0)
		{
			toggle_fullscreen();
			return;
		}
		out_events.push_back(key_event(native, event_type::key_down));
	}

	void window::poll_events(std::vector<event>& out_events)
	{
		SDL_Event sdl_event{};
		while (SDL_PollEvent(&sdl_event))
		{
			switch (sdl_event.type)
			{
			case SDL_EVENT_QUIT:
				out_events.push_back(event{event_type::quit});
				break;
			case SDL_EVENT_MOUSE_MOTION:
				out_events.push_back(mouse_motion_event(sdl_event));
				break;
			case SDL_EVENT_MOUSE_BUTTON_DOWN:
			case SDL_EVENT_MOUSE_BUTTON_UP:
				out_events.push_back(mouse_button_event(sdl_event));
				break;
			case SDL_EVENT_KEY_DOWN:
				on_key_down(sdl_event, out_events);
				break;
			case SDL_EVENT_KEY_UP:
				out_events.push_back(key_event(sdl_event, event_type::key_up));
				break;
			case SDL_EVENT_WINDOW_FOCUS_LOST:
				out_events.push_back(event{event_type::focus_lost});
				break;
			case SDL_EVENT_TEXT_INPUT:
				out_events.push_back(text_input_event(sdl_event));
				break;
			case SDL_EVENT_MOUSE_WHEEL:
				out_events.push_back(mouse_wheel_event(sdl_event));
				break;
			// minimize/restore carry no game input: they only gate rendering (see is_minimized)
			case SDL_EVENT_WINDOW_MINIMIZED:
				m_minimized = true;
				break;
			case SDL_EVENT_WINDOW_RESTORED:
				m_minimized = false;
				break;
			default:
				break;
			}
		}
	}

} // namespace hb::client
