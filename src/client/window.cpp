#include "window.h"

#include "graphics_settings.h"

#include "shared/util/log.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <format>
#include <stdexcept>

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
		switch (native)
		{
		case SDLK_UP:
			return key_code::up;
		case SDLK_DOWN:
			return key_code::down;
		case SDLK_LEFT:
			return key_code::left;
		case SDLK_RIGHT:
			return key_code::right;
		case SDLK_RETURN:
			return key_code::enter;
		case SDLK_KP_ENTER:
			return key_code::enter;
		case SDLK_ESCAPE:
			return key_code::escape;
		case SDLK_BACKSPACE:
			return key_code::backspace;
		case SDLK_DELETE:
			return key_code::del;
		case SDLK_HOME:
			return key_code::home;
		case SDLK_END:
			return key_code::end;
		case SDLK_TAB:
			return key_code::tab;
		case SDLK_A:
			return key_code::a;
		case SDLK_C:
			return key_code::c;
		case SDLK_G:
			return key_code::g;
		case SDLK_H:
			return key_code::h;
		case SDLK_M:
			return key_code::m;
		case SDLK_O:
			return key_code::o;
		case SDLK_P:
			return key_code::p;
		case SDLK_R:
			return key_code::r;
		case SDLK_S:
			return key_code::s;
		case SDLK_U:
			return key_code::u;
		case SDLK_V:
			return key_code::v;
		case SDLK_W:
			return key_code::w;
		case SDLK_X:
			return key_code::x;
		case SDLK_Z:
			return key_code::z;
		case SDLK_PLUS:
			return key_code::plus;
		case SDLK_EQUALS:
			return key_code::plus;
		case SDLK_KP_PLUS:
			return key_code::plus;
		case SDLK_MINUS:
			return key_code::minus;
		case SDLK_KP_MINUS:
			return key_code::minus;
		default:
			return key_code::other;
		}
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

	void window::on_key_down(const SDL_Event& native, std::vector<event>& out_events)
	{
		// Alt+Enter toggles fullscreen and is consumed here (never reaches the game as Enter)
		if (native.key.key == SDLK_RETURN && (native.key.mod & SDL_KMOD_ALT) != 0)
		{
			toggle_fullscreen();
			return;
		}
		event pressed{event_type::key_down};
		pressed.key = translate_key(native.key.key);
		pressed.shift = (native.key.mod & SDL_KMOD_SHIFT) != 0;
		pressed.ctrl = (native.key.mod & SDL_KMOD_CTRL) != 0;
		pressed.repeat = native.key.repeat; // SDL's own auto-repeat flag, not a timing guess
		out_events.push_back(pressed);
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
