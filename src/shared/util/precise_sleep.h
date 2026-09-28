#pragma once

#include <chrono>

namespace hb::shared::util
{

	// Sleeps the calling thread until `deadline`, waking within about a millisecond of it.
	//
	// std::this_thread::sleep_until goes through the OS scheduler's timer quantum - 15.625 ms by
	// default on Windows - so a 2 ms network poll or a 50 ms sim tick built on it actually wakes
	// anywhere from 0 to a full quantum late. This exists so tick and poll loops wake on the
	// interval they name. It never spins a core, and never leaves global state changed once the
	// process is done sleeping.
	//
	// All platform-specific mechanism lives in the .cpp (same isolation as shared/net/tcp_socket);
	// this header pulls in no platform headers. Non-Windows builds fall back to
	// std::this_thread::sleep_until.
	void precise_sleep_until(std::chrono::steady_clock::time_point deadline);

} // namespace hb::shared::util
