#pragma once

#include <cstdint>

namespace hb::shared::game
{

	// The day-night clock's PARAMETERIZATION, shared by the server that paces it and the client that
	// renders it. These four numbers define what the world_clock packet MEANS, so they live here rather
	// than in either side's own code: they used to be declared twice (sky_service.cpp's clock_day_start
	// /clock_day_end/clock_span and light_source.h's light_cycle_day_start/light_cycle_day_end), agreeing
	// only by coincidence of authorship. The client now advances the clock LOCALLY between the server's
	// pushes, pacing each phase against these boundaries - so a boundary that moved on one side only
	// would make the client drift against the server instead of merely looking different.
	//
	// The world time t runs [0, 1) and wraps at MIDNIGHT, so both ends of the range are the same sunless
	// dark and a looping cycle is seamless. Day owns the middle half (sunrise 0.25, noon 0.5, sunset
	// 0.75), night the outer quarters; internally the night segment is walked as 0.75 -> 1.25 and then
	// wrapped. t does NOT advance at a constant rate: the two phases are given separate REAL durations
	// (world_clock carries both), so t crosses day_phase_span over the day seconds and night_phase_span
	// over the night seconds.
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
