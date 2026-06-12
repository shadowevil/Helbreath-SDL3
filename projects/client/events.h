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
};

enum class mouse_button : std::uint8_t
{
	left,
	right,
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
	s,
	u,
	v,
	w,
	x,
	other,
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
	// UTF-8 text for text_input events (textboxes filter to printable ASCII)
	std::string text;
};

} // namespace hb::client
