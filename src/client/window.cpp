#include "window.h"

#include "graphics_settings.h"

#include "shared/util/log.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <format>
#include <stdexcept>

namespace hb::client
{
	namespace
	{

		key_code translate_key(SDL_Keycode native)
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
			case SDLK_EQUALS:
			case SDLK_KP_PLUS:
				return key_code::plus;
			case SDLK_MINUS:
			case SDLK_KP_MINUS:
				return key_code::minus;
			default:
				return key_code::other;
			}
		}

		mouse_button translate_button(std::uint8_t native)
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

	} // namespace

	window::window(const std::string& title, const graphics_settings& settings)
		: m_fullscreen(settings.mode != window_mode::windowed)
	{
		if (!SDL_Init(SDL_INIT_VIDEO))
		{
			throw std::runtime_error(std::format("SDL_Init failed: {}", SDL_GetError()));
		}

		// Fixed-size window at the configured resolution. No SDL_WINDOW_RESIZABLE: the size changes
		// only through the resolution setting (user directive). Borderless fullscreen fills the desktop.
		// HIGH_PIXEL_DENSITY: render at the display's true pixel density so a high-DPI / scaled desktop draws
		// crisp at native pixels instead of the OS upscaling a low-res frame (blurry text + pixel art in
		// windowed mode). The window's on-screen POINT size is unchanged; only the drawable/output PIXEL count
		// grows (output px != window points), which the presentation, font baking and the agent bridge handle
		// via the output size (see sdl_renderer::output_to_logical). Real mouse input stays in window points.
		const SDL_WindowFlags flags =
			SDL_WINDOW_HIGH_PIXEL_DENSITY | (m_fullscreen ? SDL_WINDOW_FULLSCREEN : 0);
		m_window = SDL_CreateWindow(title.c_str(), settings.output_width, settings.output_height, flags);
		if (m_window == nullptr)
		{
			SDL_Quit();
			throw std::runtime_error(std::format("SDL_CreateWindow failed: {}", SDL_GetError()));
		}

		// A launch that requests a minimized window (e.g. `Start-Process -WindowStyle Minimized`) can leave
		// the window already flagged minimized straight out of SDL_CreateWindow, before any event is ever
		// pumped. The renderer is constructed right after this one (application.cpp) and claims this window
		// for its GPU swapchain - and doing that against a 0x0 (minimized) drawable crashed inside the NVIDIA
		// Vulkan driver (nvoglv64.dll, integer divide-by-zero: measured 2026-09-10, and reproduced again
		// 2026-09-11 with the later per-frame minimize guards already in place, because this crash is INSIDE
		// SDL_CreateRenderer itself, before the app ever gets a chance to check a size). So force it out of
		// that state here, before the renderer exists to see it - a real player never launches minimized, and
		// an agent that wants the window hidden can minimize it right after launch instead, which the
		// per-frame path (window::poll_events below, application.cpp's main loop) handles safely.
		if ((SDL_GetWindowFlags(m_window) & SDL_WINDOW_MINIMIZED) != 0)
		{
			SDL_RestoreWindow(m_window);
			SDL_SyncWindow(m_window); // block until the restore actually lands - never let the renderer see 0x0
			if ((SDL_GetWindowFlags(m_window) & SDL_WINDOW_MINIMIZED) != 0)
			{
				log::warning("window still reports minimized after a forced restore at startup - the "
				             "renderer may still see a 0x0 drawable");
			}
		}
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
		// switch borderless-fullscreen on/off first, then size the windowed case. The application loop notices
		// the resulting output-size change and re-applies presentation + re-bakes fonts.
		const bool want_fullscreen = settings.mode != window_mode::windowed;
		// the display MODE must be set before entering fullscreen, so SDL brings the monitor up in the mode
		// we asked for rather than the desktop's and then switching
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
		// The game owns the monitor in EXACTLY ONE case: exclusive fullscreen. A null mode is SDL's
		// borderless-desktop fullscreen, which inherits whatever the desktop is running - that is what
		// windowed and borderless get, and it is why the OS keeps control of the panel there.
		if (!want_fullscreen || settings.mode != window_mode::exclusive_fullscreen)
		{
			SDL_SetWindowFullscreenMode(m_window, nullptr);
			return;
		}
		// exclusive: ask for the chosen size, and the chosen rate when the player picked one (0 = Unlimited,
		// which here means "whatever the monitor already runs at" - there is no rate to request)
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

	void window::poll_events(std::vector<event>& out_events)
	{
		SDL_Event sdl_event;
		while (SDL_PollEvent(&sdl_event))
		{
			switch (sdl_event.type)
			{
			case SDL_EVENT_QUIT:
				out_events.push_back(event{event_type::quit});
				break;
			case SDL_EVENT_MOUSE_MOTION:
			{
				event moved{event_type::mouse_move};
				moved.x = static_cast<int>(sdl_event.motion.x);
				moved.y = static_cast<int>(sdl_event.motion.y);
				out_events.push_back(moved);
				break;
			}
			case SDL_EVENT_MOUSE_BUTTON_DOWN:
			case SDL_EVENT_MOUSE_BUTTON_UP:
			{
				event clicked{sdl_event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ? event_type::mouse_button_down
				                                                            : event_type::mouse_button_up};
				clicked.x = static_cast<int>(sdl_event.button.x);
				clicked.y = static_cast<int>(sdl_event.button.y);
				clicked.button = translate_button(sdl_event.button.button);
				out_events.push_back(clicked);
				break;
			}
			case SDL_EVENT_KEY_DOWN:
			{
				// Alt+Enter toggles fullscreen and is consumed here (never reaches the game as Enter)
				if (sdl_event.key.key == SDLK_RETURN && (sdl_event.key.mod & SDL_KMOD_ALT) != 0)
				{
					toggle_fullscreen();
					break;
				}
				event pressed{event_type::key_down};
				pressed.key = translate_key(sdl_event.key.key);
				pressed.shift = (sdl_event.key.mod & SDL_KMOD_SHIFT) != 0;
				pressed.ctrl = (sdl_event.key.mod & SDL_KMOD_CTRL) != 0;
				// SDL's own held-key flag, carried through rather than re-derived: a handler that must
				// distinguish a deliberate press from auto-repeat has the real answer, not a timing guess.
				pressed.repeat = sdl_event.key.repeat;
				out_events.push_back(pressed);
				break;
			}
			case SDL_EVENT_TEXT_INPUT:
			{
				event typed{event_type::text_input};
				typed.text = sdl_event.text.text;
				out_events.push_back(typed);
				break;
			}
			case SDL_EVENT_MOUSE_WHEEL:
			{
				event wheeled{event_type::mouse_wheel};
				wheeled.wheel = sdl_event.wheel.y > 0.0f ? 1 : (sdl_event.wheel.y < 0.0f ? -1 : 0);
				wheeled.x = static_cast<int>(sdl_event.wheel.mouse_x);
				wheeled.y = static_cast<int>(sdl_event.wheel.mouse_y);
				out_events.push_back(wheeled);
				break;
			}
			// The drawable area collapses to 0x0 while minimized on this backend - track it so the app loop
			// can skip rendering and resize work rather than submit a 0x0 surface to the GPU (see is_minimized).
			// Neither event carries game input, so nothing is pushed to out_events.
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
