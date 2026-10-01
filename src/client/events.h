#pragma once

#include <cstdint>
#include <string>

namespace hb::client
{

	// The application's event vocabulary: the window layer translates SDL into it, and the agent bridge
	// injects the same type, so synthetic input is indistinguishable from real input.
	enum class event_type : std::uint8_t
	{
		quit,
		mouse_move,
		mouse_button_down,
		mouse_button_up,
		key_down,
		text_input,
		mouse_wheel,
	};

	enum class mouse_button : std::uint8_t
	{
		left,
		right,
		middle,
		other,
	};

	enum class key_code : std::uint8_t
	{
		up,
		down,
		left,
		right,
		enter,
		escape,
		backspace,
		del,
		home,
		end,
		tab,
		a,
		c,
		g,
		h,
		m,     // minimap toggle (with Ctrl)
		o,     // shadow-mode toggle (off / crisp / crisp-soft / soft)
		p,
		r,
		s,
		u,
		v,
		w,
		x,
		z,     // camera zoom toggle (near <-> far)
		plus,  // '+' / '=' / keypad + (minimap zoom in)
		minus, // '-' / keypad - (minimap zoom out)
		other,
	};

	// Modifier keys held RIGHT NOW, polled once per frame - "hold shift to run" needs them with no key event.
	struct input_modifiers
	{
		bool shift = false;
		bool ctrl = false;
		bool alt = false;
	};

	struct event
	{
		event_type type = event_type::quit;
		// mouse position in native 640x480 coordinates (valid for mouse events)
		int x = 0;
		int y = 0;
		mouse_button button = mouse_button::other;
		key_code key = key_code::other;
		bool shift = false;
		bool ctrl = false;
		// key_down only: an AUTO-REPEAT of a held key (SDL's own flag), which a held-key rule such as the chat
		// line's channel clear ignores.
		bool repeat = false;
		// UTF-8 text for text_input events (textboxes filter to printable ASCII)
		std::string text;
		// mouse_wheel: vertical notches, positive = scroll up / zoom in
		int wheel = 0;
	};

	// True for the four pointer event types (move / button down / button up / wheel) - used wherever a handler
	// guards "only act on mouse events".
	[[nodiscard]] inline bool is_mouse_event(const event& incoming)
	{
		switch (incoming.type)
		{
		case event_type::mouse_move:
		case event_type::mouse_button_down:
		case event_type::mouse_button_up:
		case event_type::mouse_wheel:
			return true;
		default:
			return false;
		}
	}

} // namespace hb::client
