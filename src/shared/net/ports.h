#pragma once

#include <cstdint>

namespace hb::shared::net
{

	// Remake-chosen default ports (deployment config, not wire format); game servers grow upward from the base as
	// worlds are added. Stay clear of 18000-19000: the ticket viewers live there and the master site scans it.
	inline constexpr std::uint16_t login_server_port = 12100;
	inline constexpr std::uint16_t game_server_port = 12201;

	// the internal login <-> world channel, kept off the client-facing port so client traffic can never reach it
	inline constexpr std::uint16_t world_interserver_port = 12301;

} // namespace hb::shared::net
