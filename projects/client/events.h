#pragma once

#include <cstdint>

namespace hb::client
{

// Application-level event vocabulary. The window layer translates SDL events into these;
// nothing above the window layer ever sees an SDL type. The agent test harness injects
// events of this same type, so synthetic input is indistinguishable from real input.
enum class event_type : std::uint8_t
{
	quit,
};

struct event
{
	event_type type = event_type::quit;
};

} // namespace hb::client
