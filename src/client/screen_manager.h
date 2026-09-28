#pragma once

#include "renderer.h"
#include "screen.h"

#include "shared/util/claude_testing.h"

#include <memory>
#include <utility>
#ifdef DEF_CLAUDE_TESTING
#include <string>
#include <string_view>
#include <typeinfo>
#include <vector>
#endif

namespace hb::client
{

	// Owns the active screen and runs transitions: fade out the current screen, swap,
	// fade in the next (the standard screen-fade rule). Screens with zero fade durations
	// transition instantly on their side.
	//
	// Usage from anywhere holding the manager (screens reach it via their context):
	//   manager.set_screen<login_screen>(optional, ctor, params);
	// Only ONE transition may be in flight: further requests are rejected (and logged)
	// until the current transition completes. set_screen_forced<T>() overrides a pending
	// transition - reserved for specific scenarios (forced disconnect, fatal errors).
	class screen_manager
	{
	public:
		// Must be called once before any set_screen; screens are constructed with this
		// context as their first constructor argument.
		void set_context(screen_context& context)
		{
			m_context = &context;
		}

		template <typename screen_type, typename... arguments>
		bool set_screen(arguments&&... args)
		{
			return apply_screen(make_screen<screen_type>(std::forward<arguments>(args)...), false);
		}

		template <typename screen_type, typename... arguments>
		bool set_screen_forced(arguments&&... args)
		{
			return apply_screen(make_screen<screen_type>(std::forward<arguments>(args)...), true);
		}

		void handle_event(const event& incoming);
		void update(double step_seconds);
		void poll_network(); // forwards a per-frame network pump to the active screen (decoupled from update)
		void render(renderer& target);

		[[nodiscard]] bool is_transitioning() const
		{
			return m_phase != fade_phase::none || m_pending != nullptr;
		}

		[[nodiscard]] bool cursor_visible() const
		{
			return m_current != nullptr && m_current->shows_cursor();
		}

		// The cursor sprite frame the active screen wants drawn (relationship-aware in-world; 0 elsewhere).
		[[nodiscard]] int cursor_frame() const
		{
			return m_current != nullptr ? m_current->cursor_frame() : 0;
		}

		// Whether that frame is centre-anchored on the mouse (the grab hand) rather than top-left (the pointer).
		[[nodiscard]] bool cursor_centered() const
		{
			return m_current != nullptr && m_current->cursor_centered();
		}

#ifdef DEF_CLAUDE_TESTING
		// Agent bridge: a short identifier for the active screen, so the external test harness can see which
		// screen is up ("login_screen", "in_game_screen", ...). Derived from the concrete type (no per-screen
		// bookkeeping); "none" when no screen is current. Debug/testing builds only.
		[[nodiscard]] std::string current_screen_id() const
		{
			if (m_current == nullptr)
			{
				return "none";
			}
			// MSVC's typeid name is like "class hb::client::login_screen"; keep the leaf after the last "::"
			std::string_view name = typeid(*m_current).name();
			const std::size_t separator = name.rfind("::");
			if (separator != std::string_view::npos)
			{
				name = name.substr(separator + 2);
			}
			return std::string(name);
		}

		// Agent bridge: forward a coordinate probe (see screen::agent_probe) to the active screen.
		[[nodiscard]] std::string current_screen_probe(int logical_x, int logical_y)
		{
			return m_current != nullptr ? m_current->agent_probe(logical_x, logical_y) : std::string("{}");
		}

		// Agent bridge: the character the active screen is playing (see screen::agent_local_identity).
		// Empty when there is no screen, or the screen is not playing one.
		[[nodiscard]] screen::agent_identity current_screen_identity() const
		{
			return m_current != nullptr ? m_current->agent_local_identity() : screen::agent_identity{};
		}

		// Agent bridge: forward a testing kill request (see screen::agent_debug_kill) to the active screen.
		// False when there is no screen, or the screen cannot ask a server to kill the player.
		[[nodiscard]] bool current_screen_debug_kill()
		{
			return m_current != nullptr && m_current->agent_debug_kill();
		}

		// Agent bridge: paint a status's authored body treatment on the active screen's local player (see
		// screen::agent_preview_status). False when there is no screen, or it cannot preview.
		[[nodiscard]] bool current_screen_preview_status(std::string_view internal_name)
		{
			return m_current != nullptr && m_current->agent_preview_status(internal_name);
		}

		// Agent bridge: the active screen's interactive widgets (see screen::agent_widgets). Empty when
		// there is no screen, or the screen reports none.
		[[nodiscard]] std::vector<agent_widget> current_screen_widgets()
		{
			return m_current != nullptr ? m_current->agent_widgets() : std::vector<agent_widget>{};
		}
#endif

	private:
		enum class fade_phase : std::uint8_t
		{
			none,
			out,
			in,
		};

		template <typename screen_type, typename... arguments>
		std::unique_ptr<screen> make_screen(arguments&&... args)
		{
			return std::make_unique<screen_type>(*m_context, std::forward<arguments>(args)...);
		}

		bool apply_screen(std::unique_ptr<screen> next, bool force);
		void begin_fade_in();

		screen_context* m_context = nullptr;
		std::unique_ptr<screen> m_current;
		std::unique_ptr<screen> m_pending;
		fade_phase m_phase = fade_phase::none;
		double m_phase_elapsed = 0.0;
		double m_phase_duration = 0.0;
	};

} // namespace hb::client
