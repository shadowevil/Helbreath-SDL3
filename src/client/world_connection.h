#pragma once

#include "shared/net/connection.h"
#include "shared/net/message.h"

#include "shared/util/claude_testing.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace hb::client
{

	// A persistent connection to the world (game) server. Unlike server_request - the one-shot
	// login-server helper with an idle timeout that auto-closes - this stays open for the whole
	// in-world session: connect once, then pump every frame. Leaving the world (destroying the
	// owning screen) is what closes it.
	class world_connection
	{
	public:
		// Begins a NON-BLOCKING connect so the frame loop never hitches; outbound messages
		// buffer until the handshake settles. Returns false only if the connect cannot start.
		[[nodiscard]] bool begin(const std::string& host, std::uint16_t port);

		void queue(const hb::shared::net::message& outgoing);

		// Drains received frames into out and flushes the outbound buffer. Returns false once
		// the connection has dropped.
		[[nodiscard]] bool pump(std::vector<hb::shared::net::message>& out);

		[[nodiscard]] bool is_open() const;
		[[nodiscard]] bool is_established() const;
		void close();

	private:
		std::optional<hb::shared::net::connection> m_connection;
#ifdef DEF_CLAUDE_TESTING
		// pump() runs every frame, so the agent journal's connection_lost event is recorded once per
		// connection rather than once per frame for the rest of the session
		bool m_drop_recorded = false;
#endif
	};

} // namespace hb::client
