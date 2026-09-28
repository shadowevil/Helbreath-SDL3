#pragma once

#include "shared/net/connection.h"
#include "shared/net/message.h"

#include <optional>
#include <vector>

namespace hb::client
{

	// One in-flight request to the login server. Owns the connection lifecycle every
	// networked screen shares: the background connect, the buffered send, the per-frame
	// pump and flush, and the shared silence timeout (shared/net/timing.h) - evaluated
	// in one place so ordering and timeout semantics cannot drift between screens.
	// Screens keep only their typed response handling and overlay strings.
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

		// Pumps the connection one step. Received messages land in out_messages and are
		// always delivered before liveness is judged - a response that arrives on the
		// same tick as a failure or the timeout still wins.
		status update(double step_seconds, std::vector<hb::shared::net::message>& out_messages);

		// Closes and forgets the connection (response handled, or request abandoned).
		void finish();

		[[nodiscard]] bool active() const
		{
			return m_connection.has_value();
		}

	private:
		std::optional<hb::shared::net::connection> m_connection;
		double m_elapsed = 0.0;
	};

} // namespace hb::client
