#pragma once

#include <cstdint>

namespace hb::shared::game
{

	// The day-night clock's parameterization, shared because it defines what world_clock MEANS: t runs [0, 1) and
	// wraps at midnight, day owns the middle half, and each phase has its own real duration.
	inline constexpr double day_phase_start = 0.25; // t at sunrise: night -> day
	inline constexpr double day_phase_end = 0.75;   // t at sunset: day -> night
	// How much of t each phase crosses. Day is one contiguous run; night is the two outer quarters, which
	// the wrap joins into a single run of the same total length.
	inline constexpr double day_phase_span = day_phase_end - day_phase_start;
	inline constexpr double night_phase_span = 1.0 - day_phase_span;

	// The wire resolution of t: world_clock::time_scaled is t * this, rounded down into a u16.
	inline constexpr double clock_time_scale_max = 65535.0;

	// Whether a world time is inside the daylight phase (the outer quarters are night).
	[[nodiscard]] constexpr bool is_day_phase(double time01)
	{
		return time01 >= day_phase_start && time01 < day_phase_end;
	}

} // namespace hb::shared::game
