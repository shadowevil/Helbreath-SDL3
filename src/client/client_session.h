#pragma once

#include "shared/net/protocol.h"

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace hb::client
{

	// What the client knows about the signed-in account between screens: the
	// credentials it re-authenticates requests with (the original login server was
	// stateless the same way) and the latest character list the server returned.
	// Owned by the game, shared with every screen through screen_context.
	struct client_session
	{
		std::string account;
		std::string password;
		std::vector<hb::shared::net::character_summary> characters;

		// Server clock + latency, sampled in-world by the world server time probe (the Settings System tab
		// reads these). The server clock is stored as its unix time at the last sync plus the local steady
		// time then, so the client extrapolates a live ticking value. server_ping_ms is the last round-trip.
		bool has_server_time = false;
		std::uint64_t server_unix_seconds = 0;
		std::chrono::steady_clock::time_point server_synced_at{};
		bool has_server_ping = false;
		double server_ping_ms = 0.0;
	};

} // namespace hb::client