#pragma once

#include "shared/net/connection.h"
#include "shared/net/protocol.h"

#include <cstdint>
#include <optional>
#include <string>

namespace hb::server::login
{

// The login server's link to the world server's internal channel.
//
// Synchronous by design: enter-game is a rare, once-per-session operation against a
// co-located world server, so a short blocking round-trip (bounded by
// interserver_request_timeout_seconds) is acceptable and keeps the login tick simple. If
// worlds ever move off-box this is the seam to make asynchronous. The link lazily
// (re)connects; a dropped link reconnects on the next request.
class world_link
{
public:
	world_link(std::string host, std::uint16_t port);

	// Sends a preload and waits for the matching response (correlated by ticket). Returns
	// nullopt on a connect failure or timeout, so the caller can report the world
	// unavailable to the client.
	[[nodiscard]] std::optional<hb::shared::net::preload_response>
	request_preload(const hb::shared::net::preload_request& request);

	// Best-effort release of a reservation the client will never claim (fire-and-forget;
	// the world's TTL sweep is the backstop).
	void cancel(const std::string& ticket);

private:
	[[nodiscard]] bool ensure_connected();

	std::string m_host;
	std::uint16_t m_port;
	std::optional<hb::shared::net::connection> m_connection;
};

} // namespace hb::server::login
