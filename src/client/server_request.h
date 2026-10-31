#pragma once

#include "shared/net/connection.h"
#include "shared/net/message.h"

#include "client_session.h"

#include <cstdint>
#include <functional>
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

		// HB-0573 v2: builds the request for a given build-window offset (token = make_build_token(id, offset)).
		using request_builder = std::function<hb::shared::net::message(std::int32_t window_offset)>;

		// begin() for a build-gated request: signs it with the session's offset and remembers how, so
		// retry_after_skew can re-sign. `session` must outlive the request.
		bool begin_signed(request_builder build, client_session& session);

		enum class skew_retry : std::uint8_t
		{
			retried,        // resent on a fresh connection; keep waiting
			skew_again,     // already retried (or not a signed request); show the build-mismatch text
			connect_failed, // the new connection could not start; show the connection error
		};

		// On a clock_skew reply: learns the server's window, reconnects and resends ONCE per begin_signed.
		skew_retry retry_after_skew(std::uint32_t server_window);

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
		// Baked in, never configured (user rule, 2026-10-31); a LAN test build edits this line and reverts it.
		static constexpr std::string_view login_server_host = "127.0.0.1";
#ifdef DEF_CLAUDE_TESTING
		static constexpr double milliseconds_per_second = 1000.0; // request_failed's elapsed_ms
#endif

		std::optional<hb::shared::net::connection> m_connection;
		double m_elapsed = 0.0;
		request_builder m_builder;
		client_session* m_session = nullptr;
		bool m_skew_retried = false;
	};

} // namespace hb::client
