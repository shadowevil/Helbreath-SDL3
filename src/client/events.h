#pragma once

#include <cstdint>
#include <string>

namespace hb::client
{

	// Application-level event vocabulary. The window layer translates SDL events into these;
	// nothing above the window layer ever sees an SDL type. The agent test harness injects
	// events of this same type, so synthetic input is indistinguishable from real input.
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

	// Current keyboard modifier state, polled once per frame (the original game polled too). Unlike the
	// per-event shift/ctrl flags below, this reflects keys held RIGHT NOW even with no event this frame -
	// needed for "hold shift to run", where pressing/releasing shift produces no actionable key event.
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
		// key_down only: this press came from the keyboard's AUTO-REPEAT while the key was held, not from
		// a fresh press. SDL reports it directly (SDL_KeyboardEvent::repeat), so nothing here has to guess
		// at it by timing. A handler that treats a held key as a decision - the chat line's channel clear,
		// which must never be reached by holding backspace - tests this and ignores the repeats.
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
