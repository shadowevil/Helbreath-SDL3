#pragma once

#include <numbers>

namespace hb::client
{

	// one full turn in radians: the range of every client phase, bearing and sweep
	inline constexpr double two_pi = 2.0 * std::numbers::pi_v<double>;

	// degree <-> radian conversions and the two turn sizes the cone and bearing maths quote in degrees
	inline constexpr double full_circle_degrees = 360.0;
	inline constexpr double half_circle_degrees = 180.0; // pi radians
	inline constexpr double radians_per_degree = std::numbers::pi_v<double> / half_circle_degrees;
	inline constexpr double degrees_per_radian = half_circle_degrees / std::numbers::pi_v<double>;

} // namespace hb::client
