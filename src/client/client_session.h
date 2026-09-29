#pragma once

#include "shared/net/protocol.h"

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace hb::client
{

	// The signed-in account between screens: the credentials each request re-authenticates with (the
	// login server is stateless) and the latest character list. Shared through screen_context.
	struct client_session
	{
		std::string account;
		std::string password;
		std::vector<hb::shared::net::character_summary> characters;

		// Server clock + latency from the in-world time probe (the Settings System tab): unix time at the last
		// sync plus the local steady time then, so the clock extrapolates live; ping is the last round-trip.
		bool has_server_time = false;
		std::uint64_t server_unix_seconds = 0;
		std::chrono::steady_clock::time_point server_synced_at{};
		bool has_server_ping = false;
		double server_ping_ms = 0.0;
	};

} // namespace hb::client
