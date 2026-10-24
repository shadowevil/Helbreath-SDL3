#pragma once

#include <cstdint>

namespace hb::client
{

	// The daytime SUN's colour: warm is the golden look; neutral is a white, crisp light. Lamps, moon and night never change.
	enum class light_tone : std::uint8_t
	{
		warm,    // yellow sun, orange dawn and dusk - the default
		neutral, // white sun, a faint peach at dawn and dusk
	};

} // namespace hb::client
