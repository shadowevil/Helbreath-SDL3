#pragma once

#include <numbers>

namespace hb::client
{

	// one full turn in radians: the range of every client phase, bearing and sweep
	inline constexpr double two_pi = 2.0 * std::numbers::pi_v<double>;

} // namespace hb::client
