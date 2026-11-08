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
		// HB-0886: this login's connection ledger row from the login reply, returned on enter_game_request; 0 once
		// signed out
		std::uint64_t ledger_id = 0;

		// HB-0573 v2: server build window minus ours, learned from a clock_skew refusal; 0 until then. Every
		// build token this session signs carries it.
		std::int32_t build_window_offset = 0;
		void learn_build_window(std::uint32_t server_window)
		{
			build_window_offset = static_cast<std::int32_t>(server_window - hb::shared::net::current_build_window());
		}

		// Server clock + latency from the in-world time probe (the Settings System tab): unix time at the last
		// sync plus the local steady time then, so the clock extrapolates live; ping is the last round-trip.
		bool has_server_time = false;
		std::uint64_t server_unix_seconds = 0;
		std::chrono::steady_clock::time_point server_synced_at{};
		bool has_server_ping = false;
		double server_ping_ms = 0.0;
	};

} // namespace hb::client
