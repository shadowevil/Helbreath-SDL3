#pragma once

#include "renderer.h"
#include "screen.h"

#include <memory>
#include <utility>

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
