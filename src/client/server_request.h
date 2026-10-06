#pragma once

#include "shared/net/connection.h"
#include "shared/net/message.h"

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace hb::client
{

	// One in-flight login-server request: connect, buffered send, per-frame pump and the shared silence
	// timeout (shared/net/timing.h) in one place, so every networked screen judges liveness the same way.
	class server_request
	{
	public:
		enum class status : std::uint8_t
		{
			idle,       // nothing in flight
			connecting, // background handshake still settling
			awaiting,   // established; waiting on the server's answer
			failed,     // refused, dropped, or silent past the timeout (connection closed)
		};

		// Connects in the background and queues the request; the connection buffers it
		// until the handshake settles. false = the connect could not even start.
		bool begin(const hb::shared::net::message& request);

		// Pumps one step. Received messages are delivered before liveness is judged, so a response
		// arriving on the same tick as a failure or the timeout still wins.
		status update(double step_seconds, std::vector<hb::shared::net::message>& out_messages);

		// Closes and forgets the connection (response handled, or request abandoned).
		void finish();

		[[nodiscard]] bool active() const
		{
			return m_connection.has_value();
		}

	private:
		// Loopback during development; a client config file arrives with the cache/login slice.
		static constexpr std::string_view login_server_host = "127.0.0.1";
#ifdef DEF_CLAUDE_TESTING
		static constexpr double milliseconds_per_second = 1000.0; // request_failed's elapsed_ms
#endif

		std::optional<hb::shared::net::connection> m_connection;
		double m_elapsed = 0.0;
	};

} // namespace hb::client
