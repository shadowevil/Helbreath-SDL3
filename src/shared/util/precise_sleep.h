#pragma once

#include <chrono>

namespace hb::shared::util
{

	// Sleeps the calling thread until `deadline`, waking within about a millisecond (sleep_until can wake a whole
	// 15.6 ms quantum late on Windows); never spins, never leaves global state changed. Platform code stays in the .cpp.
	void precise_sleep_until(std::chrono::steady_clock::time_point deadline);

} // namespace hb::shared::util
