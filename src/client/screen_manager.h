#pragma once

#include "renderer.h"
#include "screen.h"

#include "shared/util/claude_testing.h"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <typeinfo>
#include <utility>
#include <vector>

namespace hb::client
{

	// Owns the active screen and runs transitions: fade out, swap, fade in (the standard screen fade).
	// Only ONE transition may be in flight; set_screen_forced overrides it (forced disconnect, fatal errors).
	class screen_manager
	{
	public:
		// Called once before any set_screen; every screen is constructed with this context first.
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
		// the per-frame network pump, decoupled from update; a successor waiting out the fade is pumped too
		void poll_network();
		void close_network(); // at exit: the current AND the pending screen close their sockets
		void render(renderer& target);

		[[nodiscard]] bool is_transitioning() const
		{
			return m_phase != fade_phase::none || m_pending != nullptr;
		}

		[[nodiscard]] bool cursor_visible() const
		{
			return m_current != nullptr && m_current->shows_cursor();
		}

		// The cursor frame the active screen wants drawn (relationship-aware in-world; the pointer elsewhere).
		[[nodiscard]] int cursor_frame() const
		{
			return m_current != nullptr ? m_current->cursor_frame() : pointer_cursor_frame;
		}

		// Whether that frame is centre-anchored on the mouse (the grab hand) rather than top-left (the pointer).
		[[nodiscard]] bool cursor_centered() const
		{
			return m_current != nullptr && m_current->cursor_centered();
		}

#ifdef DEF_CLAUDE_TESTING
		// Agent bridge: the active screen's type name ("login_screen", ...), or "none". Debug/testing only.
		[[nodiscard]] std::string current_screen_id() const
		{
			if (m_current == nullptr)
			{
				return std::string(no_screen_id);
			}
			// MSVC's typeid name is like "class hb::client::login_screen"; keep the leaf after the last "::"
			std::string_view name = typeid(*m_current).name();
			const std::size_t separator = name.rfind(scope_separator);
			if (separator != std::string_view::npos)
			{
				name = name.substr(separator + scope_separator.size());
			}
			return std::string(name);
		}

		// Agent bridge: called after every present; journals `first_frame_presented` once per screen change (the
		// first present with the new screen current), on ui.screen.
		void note_frame_presented();

		// Agent bridge: the active screen's coordinate probe (see screen::agent_probe).
		[[nodiscard]] std::string current_screen_probe(int logical_x, int logical_y)
		{
			return m_current != nullptr ? m_current->agent_probe(logical_x, logical_y)
			                            : std::string(empty_json_object);
		}

		// Agent bridge: the active screen's extra get_state keys (see screen::agent_state).
		[[nodiscard]] std::string current_screen_state()
		{
			return m_current != nullptr ? m_current->agent_state() : std::string(empty_json_object);
		}

		// Agent bridge: what a click at a logical point reaches first (see screen::agent_front_at).
		[[nodiscard]] agent_front current_screen_front_at(int logical_x, int logical_y)
		{
			return m_current != nullptr ? m_current->agent_front_at(logical_x, logical_y) : agent_front{};
		}

		// Agent bridge: the character the active screen plays (see screen::agent_local_identity); empty if none.
		[[nodiscard]] screen::agent_identity current_screen_identity() const
		{
			return m_current != nullptr ? m_current->agent_local_identity() : screen::agent_identity{};
		}

		// Agent bridge: tell the active screen whether an agent is connected (see screen::agent_attached).
		void current_screen_agent_attached(bool attached, bool god)
		{
			if (m_current != nullptr)
			{
				m_current->agent_attached(attached, god);
			}
		}

		[[nodiscard]] bool current_screen_agent_flags_in_sync(std::uint8_t wanted) const
		{
			return m_current != nullptr && m_current->agent_flags_in_sync(wanted);
		}

		// Agent bridge: ask the active screen for a testing kill (see screen::agent_debug_kill).
		[[nodiscard]] bool current_screen_debug_kill()
		{
			return m_current != nullptr && m_current->agent_debug_kill();
		}

		// Agent bridge: ask the active screen for a testing status (see screen::agent_debug_status).
		[[nodiscard]] bool current_screen_debug_status(std::string_view status, std::uint32_t duration_ms,
		                                               std::uint32_t target_object_id, std::string& detail)
		{
			if (m_current == nullptr)
			{
				detail = "no active screen";
				return false;
			}
			return m_current->agent_debug_status(status, duration_ms, target_object_id, detail);
		}

		// Agent bridge: preview a status's body treatment on the local player (see screen::agent_preview_status).
		[[nodiscard]] bool current_screen_preview_status(std::string_view internal_name)
		{
			return m_current != nullptr && m_current->agent_preview_status(internal_name);
		}

		// Agent bridge: tell the active screen the object pivots moved (see screen::agent_pivots_reloaded).
		void current_screen_pivots_reloaded()
		{
			if (m_current != nullptr)
			{
				m_current->agent_pivots_reloaded();
			}
		}

		// Agent bridge: the active screen's interactive widgets (see screen::agent_widgets).
		[[nodiscard]] std::vector<agent_widget> current_screen_widgets()
		{
			return m_current != nullptr ? m_current->agent_widgets() : std::vector<agent_widget>{};
		}

		// Agent bridge: a world command for the active screen (see screen::agent_world).
		[[nodiscard]] bool current_screen_world(const agent_world_request& request, std::string& reply_json,
		                                        std::string& error)
		{
			if (m_current == nullptr)
			{
				error = "no active screen";
				return false;
			}
			return m_current->agent_world(request, reply_json, error);
		}
#endif

	private:
		enum class fade_phase : std::uint8_t
		{
			none,
			out,
			in,
		};

		static constexpr double full_alpha = 255.0;
#ifdef DEF_CLAUDE_TESTING
		static constexpr std::string_view no_screen_id = "none";
		static constexpr std::string_view scope_separator = "::";
		static constexpr std::string_view empty_json_object = "{}";
#endif

		template <typename screen_type, typename... arguments>
		std::unique_ptr<screen> make_screen(arguments&&... args)
		{
			return std::make_unique<screen_type>(*m_context, std::forward<arguments>(args)...);
		}

		bool apply_screen(std::unique_ptr<screen> next, bool force);
		void begin_fade_in();
#ifdef DEF_CLAUDE_TESTING
		// journals the screen the agent bridge now reports
		void record_screen_change(std::string_view previous_screen);
		bool m_present_pending = false; // a screen change whose first present has not happened yet
#endif

		screen_context* m_context = nullptr;
		std::unique_ptr<screen> m_current;
		std::unique_ptr<screen> m_pending;
		fade_phase m_phase = fade_phase::none;
		double m_phase_elapsed = 0.0;
		double m_phase_duration = 0.0;
	};

} // namespace hb::client
